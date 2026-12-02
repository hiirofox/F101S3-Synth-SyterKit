#define BAREMMAP_NO_SHORT_NAMES
#include "BaremmapTest.h"
#include "SynthAppFatFs.h"
#include "baremmap/baremmap.h"

#include <cache.h>
#include <c907/csr.h>
#include <dt-compatible/mmc-dt.h>
#include <drivers/clk/clk.h>
#include <lib/fatfs/diskio.h>
#include <log.h>
#include <string.h>
#include <timer.h>
#include <uart.h>

#define MMAP_VIRTUAL_BASE 0x80000000u

enum {
    FILE_LIMIT = 16,
    VIRTUAL_BYTES = 1536u * 1024u * 1024u,
    CACHE_BYTES = 1024u * 1024u,
    WINDOW_PAGES = 8,
    DMA_BYTES = WINDOW_PAGES * BARE_MMAP_PAGE_SIZE,
    TABLE_PAGES = 1 + CACHE_BYTES / BARE_MMAP_PAGE_SIZE,
    EXTENT_LIMIT = 2048,
    COPY_BYTES = 16u * 1024u,
    VERIFY_HEAD_BYTES = CACHE_BYTES + 4u * DMA_BYTES,
    VERIFY_PROBES = 32,
    VERIFY_PROBE_BYTES = 1024,
    VERIFY_RANGES = 2 + 2 * VERIFY_PROBES,
    SEQUENCE_LIMIT = 96u * 1024u * 1024u,
    MAX_VOICES = 64,
    BURST_BYTES = 512,
    BURST_BATCHES_32 = 9216,
    BURST_BATCHES_64 = 4608,
    BURST_TRACE_ENTRIES = BURST_BATCHES_32 * 32,
    AUDIO_RATE_HZ = 44100,
    AUDIO_BATCH_US = ((BURST_BYTES / 2u) * 1000000u + AUDIO_RATE_HZ - 1) / AUDIO_RATE_HZ
};

static FATFS filesystem;
static sunxi_sdhci_t host;
static sdmmc_pdata_t card;
static FIL file;
static TCHAR names[FILE_LIMIT][FF_LFN_BUF + 1];
static size_t file_count;
static int mounted, mapping_claimed;
static unsigned char copy_buffer[COPY_BYTES] __attribute__((aligned(64)));
static unsigned char physical_pool[CACHE_BYTES] __attribute__((aligned(BARE_MMAP_PAGE_SIZE)));
static unsigned char page_tables[TABLE_PAGES * BARE_MMAP_PAGE_SIZE] __attribute__((aligned(BARE_MMAP_PAGE_SIZE)));
static sunxi_sdhci_desc_t descriptors[256] __attribute__((aligned(64)));
static DWORD clmt[2 * EXTENT_LIMIT + 2];
static aw_f101_extent_t extents[EXTENT_LIMIT];
static unsigned char reference_data[VERIFY_HEAD_BYTES + (VERIFY_RANGES - 1) * VERIFY_PROBE_BYTES]
    __attribute__((aligned(64)));
static struct {
    size_t file_offset, buffer_offset, bytes;
} reference_ranges[VERIFY_RANGES];
static size_t reference_range_count, reference_bytes;
_Static_assert(BURST_TRACE_ENTRIES >= BURST_BATCHES_64 * MAX_VOICES, "64-voice trace must fit");
static uint32_t burst_positions[BURST_TRACE_ENTRIES];
static unsigned char burst_buffer[MAX_VOICES * BURST_BYTES] __attribute__((aligned(64)));
static uint8_t accessed_pages[VIRTUAL_BYTES / BARE_MMAP_PAGE_SIZE / 8];

extern void aw_f101_trap_entry(void) __attribute__((visibility("hidden")));

/* The SDK SD polling path performs whole-cache maintenance after every CMD.
 * Scope uncached access to that path; the mmap workloads use the usual cache. */
static void sd_cache_suspend(void)
{
    flush_dcache_all();
    /* The out-of-line cache switch spills to the stack before clearing MHCR. */
    csr_clear(mhcr, MHCR_DE);
    data_sync_barrier();
}

static void sd_cache_resume(void)
{
    data_sync_barrier();
    invalidate_dcache_all();
    csr_set(mhcr, MHCR_DE);
}

static int probe_card(void)
{
    uintptr_t previous_vector = csr_swap(mtvec, (uintptr_t)aw_f101_trap_entry);
    int result = sdmmc_init(&card, &host);
    csr_write(mtvec, previous_vector);
    return result;
}

static int fat_ok(FRESULT result, const char *step)
{
    if (result == FR_OK)
        return 1;
    printf("FAIL %s FatFs=%u\n", step, (unsigned)result);
    return 0;
}

static int init_card(void)
{
    if (mounted)
        return 1;
    uart_printf("SD: initialize clocks\n");
    sunxi_clk_init();
    uart_printf("SD: resolve mmc0\n");
    if (sunxi_sdhci_dt_read_alias(&host, "mmc0") != 0) {
        printf("FAIL mmc0 device tree\n");
        return 0;
    }
    /* The DT's default descriptors lie beyond this board's 16 MiB PSRAM. */
    host.dma_des_addr = (uintptr_t)descriptors;
    host.dma_des_size = sizeof(descriptors);
    uart_printf("SD: initialize controller\n");
    if (sunxi_sdhci_init(&host) != 0) {
        printf("FAIL SD controller init\n");
        return 0;
    }
    uart_printf("SD: probe card\n");
    if (probe_card() != 0 || disk_set_device(0, &card) != RES_OK) {
        printf("FAIL SD card setup\n");
        return 0;
    }
    uart_printf("SD: mount read-only volume\n");
    if (!fat_ok(synth_f_mount(&filesystem, "0:", 1), "mount SD"))
        return 0;
    mounted = 1;
    printf("SD ready: %u Hz, %u-bit, FAT type %u\n",
           (unsigned)host.mmc.clock, host.mmc.bus_width == SMHC_WIDTH_4BIT ? 4u : 1u,
           (unsigned)filesystem.fs_type);
    return 1;
}

static unsigned char lower_ascii(unsigned char ch)
{
    return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch;
}

static int is_sf2(const char *name)
{
    size_t len = strlen(name);
    return len > 4 && name[len - 4] == '.' && lower_ascii(name[len - 3]) == 's' &&
           lower_ascii(name[len - 2]) == 'f' && name[len - 1] == '2';
}

static int scan_root(void)
{
    if (!init_card())
        return 0;
    DIR dir;
    static FILINFO info;
    if (!fat_ok(synth_f_opendir(&dir, "0:/"), "open SD root"))
        return 0;

    file_count = 0;
    int valid = 1;
    for (;;) {
        if (!fat_ok(synth_f_readdir(&dir, &info), "read SD root")) {
            valid = 0;
            break;
        }
        if (!info.fname[0])
            break;
        if ((info.fattrib & AM_DIR) || !is_sf2(info.fname))
            continue;
        if (file_count == FILE_LIMIT) {
            printf("FAIL too many SF2 files in SD root\n");
            valid = 0;
            break;
        }
        strcpy(names[file_count++], info.fname);
        printf("SF2 %u %s (%llu bytes)\n", (unsigned)file_count, info.fname,
               (unsigned long long)info.fsize);
    }
    if (!fat_ok(synth_f_closedir(&dir), "close SD root"))
        valid = 0;
    if (!file_count) {
        printf("FAIL no SF2 files in SD root\n");
        valid = 0;
    }
    return valid;
}

void SdcardTest(void)
{
    if (mapping_claimed) {
        printf("Reboot before another SD test (rb2fel then xfel reset)\n");
        return;
    }
    uart_printf("SD: suspend data cache for SDK polling\n");
    sd_cache_suspend();
    int ok = scan_root();
    sd_cache_resume();
    if (ok)
        printf("PASS testsd: %u SF2 files\n", (unsigned)file_count);
}

static unsigned file_index(const char *args, const char **suffix)
{
    while (*args == ' ')
        ++args;
    unsigned index = 0;
    while (*args >= '0' && *args <= '9' && index <= FILE_LIMIT)
        index = 10 * index + (unsigned)(*args++ - '0');
    while (*args == ' ')
        ++args;
    if (suffix)
        *suffix = args;
    return (!suffix && *args) || index > FILE_LIMIT ? 0 : index;
}

static int open_test_file(unsigned index, const char *command)
{
    if (!index) {
        printf("Usage: %s INDEX (testsd lists files)\n", command);
        return 0;
    }
    if (mapping_claimed) {
        printf("Reboot to select another mmap file (rb2fel then xfel reset)\n");
        return 0;
    }
    uart_printf("SD: suspend data cache for SDK polling\n");
    sd_cache_suspend();
    if (!scan_root())
        goto fail;
    if (index > file_count) {
        printf("FAIL SF2 index %u has no file\n", index);
        goto fail;
    }
    TCHAR path[sizeof(names[0]) + 3];
    memcpy(path, "0:/", 3);
    strcpy(path + 3, names[index - 1]);
    if (!fat_ok(synth_f_open(&file, path, FA_READ), "open SF2 read-only"))
        goto fail;

    const FSIZE_t len = f_size(&file);
    if (len < 12 || len > VIRTUAL_BYTES) {
        printf("FAIL unsupported SF2 size %llu\n", (unsigned long long)len);
        synth_f_close(&file);
        goto fail;
    }
    printf("BEGIN %s %u %s (%u bytes)\n", command, index, names[index - 1], (unsigned)len);
    return 1;
fail:
    sd_cache_resume();
    return 0;
}

static int read_exact(void *data, UINT bytes)
{
    UINT got = 0;
    if (!fat_ok(synth_f_read(&file, data, bytes, &got), "read SF2"))
        return 0;
    if (got != bytes) {
        printf("FAIL SF2 short read: %u of %u bytes\n", got, bytes);
        return 0;
    }
    return 1;
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static size_t sf2_riff_end(void)
{
    unsigned char header[12];
    if (!read_exact(header, sizeof(header)))
        return 0;
    const uint32_t len = le32(header + 4);
    if (memcmp(header, "RIFF", 4) || memcmp(header + 8, "sfbk", 4) ||
        len < 4 || len > f_size(&file) - 8) {
        printf("FAIL invalid RIFF/sfbk header\n");
        return 0;
    }
    return len + 8;
}

static int find_chunk(size_t start, size_t end, const char id[4], const char *list_type,
                      size_t *data, size_t *size)
{
    while (end - start >= 8) {
        unsigned char header[8], type[4];
        if (!fat_ok(synth_f_lseek(&file, start), "seek SF2 chunk") || !read_exact(header, sizeof(header)))
            return 0;
        size_t len = le32(header + 4);
        start += sizeof(header);
        if (len > end - start || len + (len & 1u) > end - start)
            return 0;
        if (memcmp(header, id, 4) == 0) {
            if (!list_type || (len >= sizeof(type) && read_exact(type, sizeof(type)) &&
                               memcmp(type, list_type, sizeof(type)) == 0)) {
                *data = start;
                *size = len;
                return 1;
            }
        }
        start += len + (len & 1u);
    }
    return 0;
}

static size_t min_bytes(size_t left, size_t limit)
{
    return left < limit ? left : limit;
}

static int capture_range(size_t offset, size_t bytes)
{
    if (!fat_ok(synth_f_lseek(&file, offset), "seek SF2 reference"))
        return 0;
    for (size_t done = 0; done < bytes;) {
        size_t unaligned = (offset + done) % FF_MIN_SS;
        size_t take = min_bytes(bytes - done, unaligned ? FF_MIN_SS - unaligned : COPY_BYTES);
        /* FatFs can direct a sector read at the caller's buffer. Keep it
         * word-aligned even after consuming a partial sector at EOF probes. */
        if (!read_exact(copy_buffer, take)) {
            printf("FAIL reference at file offset %u, requested %u bytes\n",
                   (unsigned)(offset + done), (unsigned)take);
            return 0;
        }
        memcpy(reference_data + reference_bytes + done, copy_buffer, take);
        done += take;
    }
    reference_ranges[reference_range_count].file_offset = offset;
    reference_ranges[reference_range_count].buffer_offset = reference_bytes;
    reference_ranges[reference_range_count++].bytes = bytes;
    reference_bytes += bytes;
    return 1;
}

static int capture_boundary(size_t boundary, size_t file_bytes)
{
    size_t start = boundary - min_bytes(boundary, VERIFY_PROBE_BYTES / 2);
    return capture_range(start, min_bytes(file_bytes - start, VERIFY_PROBE_BYTES));
}

static int build_reference(size_t file_bytes)
{
    reference_range_count = reference_bytes = 0;
    size_t head = min_bytes(file_bytes, VERIFY_HEAD_BYTES);
    if (!capture_range(0, head))
        return 0;
    if (head != file_bytes) {
        for (unsigned i = 1; i <= VERIFY_PROBES; ++i) {
            size_t boundary = head + (uint64_t)(file_bytes - head) * i / (VERIFY_PROBES + 1);
            boundary &= ~(MMAP_PAGE_SIZE - 1);
            if (!capture_boundary(boundary, file_bytes))
                return 0;
        }
        size_t seams = aw_f101_extent_count() - 1;
        size_t count = min_bytes(seams, VERIFY_PROBES);
        for (size_t i = 0; i < count; ++i) {
            size_t index = 1 + i * seams / count;
            if (!capture_boundary(extents[index].offset, file_bytes))
                return 0;
        }
        if (!capture_range(file_bytes - VERIFY_PROBE_BYTES, VERIFY_PROBE_BYTES))
            return 0;
    }
    printf("FatFs reference ready: %u bytes in %u ranges (%s)\n",
           (unsigned)reference_bytes, (unsigned)reference_range_count,
           head == file_bytes ? "whole file" : "linear head, page and extent probes, EOF");
    return 1;
}

static int prepare_file(void)
{
    static const aw_f101_range_t identity[] = {
        {0x00000000u, 4u * 1024u * 1024u},      /* Boot ROM and SRAM */
        {0x02000000u, 40u * 1024u * 1024u},     /* CCU, UART and SMHC0 */
        {0x10000000u, 4u * 1024u * 1024u},      /* PLIC */
        {0x40000000u, 16u * 1024u * 1024u}      /* This board's PSRAM */
    };
    const aw_f101_config_t driver_cfg = {
        .physical_pool = {(uintptr_t)physical_pool, sizeof(physical_pool)},
        .page_table_pool = {(uintptr_t)page_tables, sizeof(page_tables)},
        .virtual_window = {MMAP_VIRTUAL_BASE, VIRTUAL_BYTES},
        .identity = identity,
        .identity_count = sizeof(identity) / sizeof(identity[0]),
        .max_dma_bytes = DMA_BYTES,
        .timeout_us = 250000,
        .clmt = clmt,
        .clmt_words = sizeof(clmt) / sizeof(clmt[0]),
        .extents = extents,
        .extent_capacity = sizeof(extents) / sizeof(extents[0])
    };
    if (!aw_f101_prepare(&driver_cfg, &file, &card)) {
        printf("FAIL aw_f101_prepare (CLMT words=%u)\n", (unsigned)clmt[0]);
        return 0;
    }
    mapping_claimed = 1;
    return 1;
}

static int finish_sd_access(void)
{
    FRESULT closed = synth_f_close(&file);
    sd_cache_resume();
    return fat_ok(closed, "close SF2");
}

static const unsigned char *map_file(size_t len)
{
    const baremmap_config_t cfg = {
        .virtual_base = MMAP_VIRTUAL_BASE,
        .virtual_size = VIRTUAL_BYTES,
        .cache_bytes = sizeof(physical_pool),
        .window_pages = WINDOW_PAGES,
        .policy = BAREMMAP_ADAPTIVE
    };
    if (!finish_sd_access() || !baremmap_init(&cfg))
        return NULL;
    mmap_vaddr_t base = baremmap_mmap(0, len);
    if (!base || !aw_f101_enable()) {
        printf("FAIL mmap setup\n");
        return NULL;
    }
    printf("MMAP ready: %u extents, %u KiB cache, adaptive, %u pages/window\n",
           (unsigned)aw_f101_extent_count(), CACHE_BYTES / 1024, WINDOW_PAGES);
    return (const unsigned char *)base;
}

static int print_stats(const char *phase, baremmap_stats_t before)
{
    baremmap_stats_t after = baremmap_stats();
    printf("%s: faults=%llu demand=%llu prefetch=%llu waits=%llu evicted=%llu dma_errors=%llu\n",
           phase, (unsigned long long)(after.faults - before.faults),
           (unsigned long long)(after.demand_pages - before.demand_pages),
           (unsigned long long)(after.prefetch_pages - before.prefetch_pages),
           (unsigned long long)(after.prefetch_waits - before.prefetch_waits),
           (unsigned long long)(after.evicted_pages - before.evicted_pages),
           (unsigned long long)(after.dma_errors - before.dma_errors));
    return after.dma_errors == 0 && after.faults != 0;
}

void BareMmapTest(const char *args)
{
    if (!open_test_file(file_index(args, NULL), "testmmap"))
        return;
    size_t len = f_size(&file);
    if (!sf2_riff_end() || !prepare_file() || !build_reference(len)) {
        finish_sd_access();
        return;
    }
    const unsigned char *mapped = map_file(len);
    if (!mapped)
        return;

    for (size_t i = 0; i < reference_range_count; ++i) {
        size_t offset = reference_ranges[i].file_offset;
        size_t bytes = reference_ranges[i].bytes;
        const unsigned char *expected = reference_data + reference_ranges[i].buffer_offset;
        for (size_t done = 0; done < bytes;) {
            size_t take = min_bytes(bytes - done, COPY_BYTES);
            memcpy(copy_buffer, mapped + offset + done, take);
            if (memcmp(copy_buffer, expected + done, take) != 0) {
                size_t mismatch = 0;
                while (copy_buffer[mismatch] == expected[done + mismatch])
                    ++mismatch;
                printf("FAIL testmmap offset=%u: mmap=%02x FatFs=%02x\n",
                       (unsigned)(offset + done + mismatch), copy_buffer[mismatch],
                       expected[done + mismatch]);
                return;
            }
            done += take;
        }
    }
    if (print_stats("correctness", (baremmap_stats_t){0}))
        printf("PASS testmmap: %u bytes at %u ranges match FatFs byte-for-byte (file=%u bytes)\n",
               (unsigned)reference_bytes, (unsigned)reference_range_count, (unsigned)len);
    else
        printf("FAIL testmmap page-fault or DMA counters\n");
}

typedef struct {
    uint64_t bytes, time_us, max_us, elapsed_us;
    size_t used_pages;
    unsigned batches, max_count, late_count;
    int accounting_error;
    uint32_t signature;
} measurement_t;

/* SF2 bench v1. The F101 observer uses an Sv32 RSW bit in this test's
 * leaf PTEs. Mapping a new residence replaces the entry and clears it.
 * Observe immediately after each page slice, before another load can evict
 * it. Hardware ignores RSW; the production mapping API is unchanged. */
static void mark_residence(measurement_t *m, uintptr_t address)
{
    enum { VALID = 1u, READABLE = 2u, BENCH_USED = 1u << 8 };
    volatile uint32_t *root = (volatile uint32_t *)page_tables;
    uint32_t branch = root[address >> 22];
    if (!(branch & VALID) || (branch & (READABLE | 8u))) {
        m->accounting_error = 1;
        return;
    }
    volatile uint32_t *table = (volatile uint32_t *)((uintptr_t)(branch >> 10) << 12);
    volatile uint32_t *entry = &table[(address >> 12) & 1023];
    uint32_t pte = *entry;
    if ((pte & (VALID | READABLE)) != (VALID | READABLE)) {
        m->accounting_error = 1;
        return;
    }
    if (!(pte & BENCH_USED)) {
        *entry = pte | BENCH_USED;
        ++m->used_pages;
    }
}

static void bench_read(measurement_t *m, unsigned char *dst, const unsigned char *src, size_t bytes)
{
    while (bytes) {
        size_t take = min_bytes(bytes, MMAP_PAGE_SIZE - (uintptr_t)src % MMAP_PAGE_SIZE);
        memcpy(dst, src, take);
        mark_residence(m, (uintptr_t)src);
        src += take;
        dst += take;
        bytes -= take;
    }
}

static void record(measurement_t *m, const unsigned char *buffer, size_t bytes, uint64_t elapsed,
                   unsigned deadline_us)
{
    m->bytes += bytes;
    m->time_us += elapsed;
    ++m->batches;
    if (elapsed > m->max_us) {
        m->max_us = elapsed;
        m->max_count = 0;
    }
    if (elapsed == m->max_us)
        ++m->max_count;
    if (deadline_us && elapsed > deadline_us)
        ++m->late_count;
    /* Include the copy in the result without timing the checksum. */
    m->signature = m->signature * 31u + buffer[0] + buffer[bytes / 2] + buffer[bytes - 1];
}

static int report_perf(const char *name, const measurement_t *m, size_t unique,
                       unsigned deadline_us)
{
    baremmap_stats_t stats = baremmap_stats();
    uint64_t rate = m->time_us ? (m->bytes * 1000000u / m->time_us) / 1024u : 0;
    uint64_t tenths = m->time_us * 10 / m->batches;
    uint64_t published = stats.demand_pages + stats.prefetch_pages;
    /* The phase starts cold, so each distinct accessed page needs one load.
     * All additional published pages are excess traffic (prefetch or reload). */
    uint64_t unused = published >= m->used_pages ? published - m->used_pages : 0;
    uint64_t useful_rate = m->elapsed_us
        ? (uint64_t)m->used_pages * MMAP_PAGE_SIZE * 1000000u / m->elapsed_us / 1024u : 0;
    printf("PERF %s bytes=%llu batches=%u mean_us=%u.%u max_us=%llu max_count=%u bandwidth_KiBps=%llu signature=%08x\n",
           name, (unsigned long long)m->bytes, m->batches, (unsigned)(tenths / 10),
           (unsigned)(tenths % 10), (unsigned long long)m->max_us, m->max_count,
           (unsigned long long)rate, (unsigned)m->signature);
    if (deadline_us)
        printf("DEADLINE limit_us=%u late=%u/%u\n", deadline_us, m->late_count, m->batches);
    printf("BENCH v1 wall_us=%llu used_pages=%u unused_pages=%llu useful_KiBps=%llu\n",
           (unsigned long long)m->elapsed_us, (unsigned)m->used_pages,
           (unsigned long long)unused, (unsigned long long)useful_rate);
    printf("BLOCKS size=%u unique=%u published=%llu extra=%llu faults=%llu demand=%llu prefetch=%llu waits=%llu evicted=%llu dma_errors=%llu\n",
           (unsigned)MMAP_PAGE_SIZE, (unsigned)unique, (unsigned long long)published,
           (unsigned long long)(published >= unique ? published - unique : 0),
           (unsigned long long)stats.faults,
           (unsigned long long)stats.demand_pages, (unsigned long long)stats.prefetch_pages,
           (unsigned long long)stats.prefetch_waits, (unsigned long long)stats.evicted_pages,
           (unsigned long long)stats.dma_errors);
    return !m->accounting_error && stats.dma_errors == 0 && m->used_pages >= unique &&
           published >= m->used_pages && m->time_us != 0;
}

static uint32_t random_step(uint32_t value)
{
    value ^= value << 13;
    value ^= value >> 17;
    return value ^ (value << 5);
}

static size_t mark_pages(size_t first, size_t last)
{
    size_t added = 0;
    for (size_t page = first; page <= last; ++page) {
        uint8_t mask = (uint8_t)(1u << (page & 7));
        if (!(accessed_pages[page / 8] & mask)) {
            accessed_pages[page / 8] |= mask;
            ++added;
        }
    }
    return added;
}

static size_t build_burst_trace(unsigned voices, size_t sample_offset, size_t sample_bytes,
                                size_t batches)
{
    size_t unique = 0;
    memset(accessed_pages, 0, sizeof(accessed_pages));
    for (unsigned voice = 0; voice < voices; ++voice) {
        uint32_t random = 0x8192a5f1u ^ (0x9e3779b9u * (voice + 1u));
        if (!random)
            random = 1;
        size_t position = 0;
        size_t next_note = 0;
        for (size_t batch = 0; batch < batches; ++batch) {
            if (batch % 128 == 0 || batch == next_note || position > sample_bytes - BURST_BYTES) {
                random = random_step(random);
                position = 2u * (random % ((sample_bytes - BURST_BYTES) / 2u + 1u));
                random = random_step(random);
                next_note = batch + 16u + random % 81u;
            }
            burst_positions[batch * voices + voice] = (uint32_t)position;
            size_t start = sample_offset + position;
            unique += mark_pages(start / MMAP_PAGE_SIZE, (start + BURST_BYTES - 1) / MMAP_PAGE_SIZE);
            position += BURST_BYTES;
        }
    }
    return unique;
}

static int run_sequence(const unsigned char *samples, size_t smpl, size_t sample_bytes)
{
    measurement_t seq = {0};
    size_t sequence_bytes = min_bytes(sample_bytes, SEQUENCE_LIMIT);
    uint64_t phase_start = time_us();
    for (size_t off = 0; off < sequence_bytes;) {
        size_t bytes = min_bytes(sequence_bytes - off, sizeof(copy_buffer));
        uint64_t start = time_us();
        bench_read(&seq, copy_buffer, samples + off, bytes);
        record(&seq, copy_buffer, bytes, time_us() - start, 0);
        off += bytes;
    }
    seq.elapsed_us = time_us() - phase_start;
    size_t unique = (smpl + sequence_bytes - 1) / MMAP_PAGE_SIZE - smpl / MMAP_PAGE_SIZE + 1;
    return report_perf("seq", &seq, unique, 0);
}

static int run_burst(const unsigned char *samples, size_t smpl, size_t sample_bytes,
                     unsigned voices, unsigned batches)
{
    measurement_t burst = {0};
    printf("TRACE preparing %u voices, %u batches\n", voices, batches);
    size_t unique = build_burst_trace(voices, smpl, sample_bytes, batches);
    printf("TRACE ready: %u distinct pages\n", (unsigned)unique);
    uint64_t phase_start = time_us();
    for (size_t batch = 0; batch < batches; ++batch) {
        const uint32_t *offsets = &burst_positions[batch * voices];
        uint64_t start = time_us();
        for (unsigned voice = 0; voice < voices; ++voice)
            bench_read(&burst, burst_buffer + voice * BURST_BYTES, samples + offsets[voice],
                       BURST_BYTES);
        uint64_t elapsed = time_us() - start;
        record(&burst, burst_buffer, voices * BURST_BYTES, elapsed, AUDIO_BATCH_US);
        if ((batch + 1) % 64 == 0 && tstc() && uart_getchar() == 0x03) {
            printf("Cancelled after %u batches\n", burst.batches);
            return 0;
        }
    }
    burst.elapsed_us = time_us() - phase_start;
    return report_perf(voices == 64 ? "burst64" : "burst32", &burst, unique, AUDIO_BATCH_US);
}

static unsigned parse_batches(const char *args, unsigned batch_limit)
{
    while (*args == ' ')
        ++args;
    if (!*args)
        return batch_limit;
    unsigned batches = 0;
    while (*args >= '0' && *args <= '9' && batches <= batch_limit)
        batches = 10u * batches + (unsigned)(*args++ - '0');
    while (*args == ' ')
        ++args;
    return *args || batches > batch_limit ? 0 : batches;
}

void BareMmapPerf(const char *args)
{
    const char *mode;
    unsigned index = file_index(args, &mode);
    unsigned voices = 32;
    unsigned batches = BURST_BATCHES_32;
    if (strcmp(mode, "seq") == 0)
        voices = 0;
    else if (*mode) {
        if (strncmp(mode, "32", 2) == 0)
            voices = 32;
        else if (strncmp(mode, "64", 2) == 0)
            voices = 64;
        else
            index = 0;
        if (index) {
            unsigned defaults = voices == 64 ? BURST_BATCHES_64 : BURST_BATCHES_32;
            batches = mode[2] == ' ' || !mode[2] ? parse_batches(mode + 2, defaults) : 0;
        }
    }
    if (!index || !batches) {
        printf("Usage: mmapperf INDEX [seq|32|64 [BATCHES]] (defaults: 32=9216, 64=4608)\n");
        return;
    }
    if (!open_test_file(index, "mmapperf"))
        return;
    size_t len = f_size(&file), list = 0, list_len = 0, smpl = 0, sample_bytes = 0;
    size_t riff_end = sf2_riff_end();
    if (!riff_end || !find_chunk(12, riff_end, "LIST", "sdta", &list, &list_len) ||
        !find_chunk(list + 4, list + list_len, "smpl", NULL, &smpl, &sample_bytes) ||
        sample_bytes < BURST_BYTES || (sample_bytes & 1u)) {
        printf("FAIL missing or invalid SF2 sdta/smpl data\n");
        finish_sd_access();
        return;
    }
    printf("SF2 smpl: offset=%u bytes=%u\n", (unsigned)smpl, (unsigned)sample_bytes);
    if (!prepare_file()) {
        finish_sd_access();
        return;
    }
    const unsigned char *mapped = map_file(len);
    if (!mapped)
        return;
    const unsigned char *samples = mapped + smpl;

    if (voices ? run_burst(samples, smpl, sample_bytes, voices, batches) : run_sequence(samples, smpl, sample_bytes))
        printf("PASS mmapperf\n");
    else
        printf("FAIL mmapperf read or DMA counters\n");
}
