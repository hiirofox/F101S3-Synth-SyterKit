#include "baremmap.h"

_Static_assert(BARE_MMAP_PAGE_SIZE > 0 && (BARE_MMAP_PAGE_SIZE & (BARE_MMAP_PAGE_SIZE - 1)) == 0, "page size must be a power of two");
_Static_assert(BAREMMAP_MAX_SLOTS > 1, "at least two cache slots required");

typedef struct {
    size_t tag;
    uint64_t ready, want, stamp;
    unsigned last_fault;
} slot_t;
typedef struct {
    size_t slot, first, count, total, copied, segment, published;
    mmap_dma_id_t id;
    int valid;
} job_t;
typedef struct {
    size_t page;
    int ready;
} page_frame_t;
typedef struct {
    baremmap_config_t cfg;
    mmap_paddr_t physical;
    size_t slots, window_bytes, source_start, data_len, pages;
    int mounted, failed;
    uint64_t clock;
    union {
        slot_t slot[BAREMMAP_MAX_SLOTS];
        page_frame_t frame[BAREMMAP_MAX_SLOTS];
    };
    job_t urgent, background;
    size_t frame_count, next_frame, stream_next, issued_end;
    unsigned stream_confidence;
    baremmap_stats_t stats;
} core_t;
static core_t core;

static size_t min_size(size_t a, size_t b) { return a < b ? a : b; }
static size_t page_count(size_t bytes) { return bytes / MMAP_PAGE_SIZE + (bytes % MMAP_PAGE_SIZE != 0); }
static uint64_t low_bits(size_t n) { return n == 64 ? UINT64_MAX : (UINT64_C(1) << n) - 1; }
static uint64_t bit_range(size_t first, size_t count) { return low_bits(count) << first; }
static size_t first_bit(uint64_t bits) {
    size_t n = 0;
    while (!(bits & 1)) { bits >>= 1; ++n; }
    return n;
}
static size_t run_length(uint64_t bits, size_t first) {
    size_t n = 0;
    bits >>= first;
    while (bits & 1) { ++n; bits >>= 1; }
    return n;
}
static size_t group_pages(size_t tag) { return min_size(core.cfg.window_pages, core.pages - tag * core.cfg.window_pages); }
static mmap_vaddr_t virtual_page(size_t slot, size_t page) {
    return core.cfg.virtual_base + (core.slot[slot].tag * core.cfg.window_pages + page) * MMAP_PAGE_SIZE;
}
static mmap_paddr_t physical_page(size_t slot, size_t page) {
    return core.physical + slot * core.window_bytes + page * MMAP_PAGE_SIZE;
}
static int protected_slot(size_t slot) {
    return (core.urgent.valid && core.urgent.slot == slot) || (core.background.valid && core.background.slot == slot);
}
static void evict(size_t slot) {
    uint64_t mask = core.slot[slot].ready;
    while (mask) {
        size_t first = first_bit(mask), n = run_length(mask, first);
        driver_mmu_unmap(physical_page(slot, first), virtual_page(slot, first), n * MMAP_PAGE_SIZE);
        core.stats.evicted_pages += n;
        mask &= ~bit_range(first, n);
    }
    core.slot[slot].ready = core.slot[slot].want = 0;
}
static size_t find_or_allocate(size_t tag) {
    size_t victim = SIZE_MAX;
    for (size_t i = 0; i < core.slots; ++i) {
        if (core.slot[i].tag == tag) return i;
        if (!protected_slot(i) && (victim == SIZE_MAX || core.slot[i].stamp < core.slot[victim].stamp)) victim = i;
    }
    evict(victim);
    core.slot[victim].tag = tag;
    core.slot[victim].last_fault = 64;
    return victim;
}
static int covers(const job_t *j, size_t slot, size_t page) {
    return j->valid && j->slot == slot && page >= j->first && page - j->first < j->count;
}
static void make_job(job_t *j, size_t slot, size_t first, size_t count) {
    size_t start = (core.slot[slot].tag * core.cfg.window_pages + first) * MMAP_PAGE_SIZE;
    *j = (job_t){0};
    j->slot = slot;
    j->first = first;
    j->count = count;
    j->total = min_size(count * MMAP_PAGE_SIZE, core.data_len - start);
    j->valid = 1;
    core.slot[slot].want &= ~bit_range(first, count);
}
mmap_extent_t offset2paddr(size_t offset) { return driver_offset2paddr(offset); }
static void submit(job_t *j) {
    size_t offset = core.source_start + (core.slot[j->slot].tag * core.cfg.window_pages + j->first) * MMAP_PAGE_SIZE + j->copied;
    mmap_extent_t e = offset2paddr(offset);
    j->segment = min_size(e.contiguous_len, j->total - j->copied);
    j->id = driver_dma_start(e.paddr, physical_page(j->slot, j->first) + j->copied, j->segment);
}
static size_t finished_pages(const job_t *job) {
    return job->copied == job->total ? job->count : job->copied / MMAP_PAGE_SIZE;
}
static void advance_job(job_t *job, size_t bytes) {
    job->copied += bytes;
    job->id = 0;
    if (job->copied == job->total) job->valid = 0;
}
static void publish_window(job_t *job) {
    size_t complete = finished_pages(job);
    size_t added = complete - job->published;
    if (!added) return;
    size_t first = job->first + job->published;
    driver_mmu_map(physical_page(job->slot, first), virtual_page(job->slot, first),
                   added * MMAP_PAGE_SIZE);
    core.slot[job->slot].ready |= bit_range(first, added);
    if (job == &core.urgent) core.stats.demand_pages += added;
    else core.stats.prefetch_pages += added;
    job->published = complete;
}
static void dispatch(void) {
    job_t *j = &core.background;
    size_t next = SIZE_MAX;
    if (core.failed) return;
    if (core.urgent.valid) {
        if (!core.urgent.id) submit(&core.urgent);
        return;
    }
    if (j->valid) {
        if (!j->id) submit(j);
        return;
    }
    if (core.cfg.policy == BAREMMAP_DEMAND) return;
    for (size_t i = 0; i < core.slots; ++i) {
        if (core.slot[i].want && (next == SIZE_MAX || core.slot[i].stamp > core.slot[next].stamp)) next = i;
    }
    if (next != SIZE_MAX) {
        uint64_t mask = core.slot[next].want;
        size_t first = first_bit(mask);
        make_job(j, next, first, run_length(mask, first));
        submit(j);
    }
}

/* The adaptive cache allocates physical frames per page. A voice touching only
 * a few pages no longer occupies an entire read-ahead window. The ring keeps
 * consecutive allocations contiguous so sequential reads can still use DMA runs. */
static size_t resident_frame(size_t page) {
    if (page >= core.issued_end)
        return SIZE_MAX;
    for (size_t frame = 0; frame < core.frame_count; ++frame) {
        if (core.frame[frame].page == page && core.frame[frame].ready)
            return frame;
    }
    return SIZE_MAX;
}

static mmap_vaddr_t adaptive_virtual(size_t page) {
    return core.cfg.virtual_base + page * MMAP_PAGE_SIZE;
}

static mmap_paddr_t adaptive_physical(size_t frame) {
    return core.physical + frame * MMAP_PAGE_SIZE;
}

static void adaptive_submit(job_t *job, size_t bytes) {
    size_t offset = core.source_start + job->first * MMAP_PAGE_SIZE + job->copied;
    mmap_extent_t extent = driver_offset2paddr(offset);
    job->segment = min_size(extent.contiguous_len, bytes);
    job->id = driver_dma_start(extent.paddr, adaptive_physical(job->slot) + job->copied, job->segment);
}

static void adaptive_publish(job_t *job) {
    size_t complete = finished_pages(job);
    size_t first = job->published;
    if (first == complete) return;
    size_t added = complete - first;
    driver_mmu_map(adaptive_physical(job->slot + first), adaptive_virtual(job->first + first),
                   added * MMAP_PAGE_SIZE);
    for (size_t i = first; i < complete; ++i)
        core.frame[job->slot + i].ready = 1;
    if (job == &core.urgent && first == 0) {
        ++core.stats.demand_pages;
        --added;
    }
    core.stats.prefetch_pages += added;
    job->published = complete;
}

static void adaptive_dispatch(void) {
    job_t *urgent = &core.urgent;
    job_t *tail = &core.background;
    if (core.failed || urgent->id || tail->id) return;
    if (urgent->valid) {
        adaptive_submit(urgent, urgent->total - urgent->copied);
        return;
    }
    if (!tail->valid) return;

    /* A demanded page may already be mapped out of order inside this tail. */
    size_t page = tail->copied / MMAP_PAGE_SIZE;
    while (page < tail->count && core.frame[tail->slot + page].ready)
        ++page;
    if (page > tail->published) {
        tail->published = page;
        tail->copied = page == tail->count ? tail->total : page * MMAP_PAGE_SIZE;
    }
    if (tail->copied == tail->total) {
        tail->valid = 0;
        return;
    }
    size_t end = page + 1;
    while (end < tail->count && !core.frame[tail->slot + end].ready)
        ++end;
    size_t limit = end == tail->count ? tail->total : end * MMAP_PAGE_SIZE;
    adaptive_submit(tail, limit - tail->copied);
}

static size_t adaptive_read_pages(size_t page) {
    if (page != core.stream_next)
        core.stream_confidence = 0;
    else if (core.stream_confidence < 2)
        ++core.stream_confidence;

    size_t limit = 1;
    if (core.stream_confidence >= 2)
        limit = core.cfg.window_pages;
    else if (page && resident_frame(page - 1) != SIZE_MAX)
        limit = min_size(core.cfg.window_pages, 2);
    limit = min_size(limit, core.pages - page);
    size_t count = 1;
    while (count < limit && resident_frame(page + count) == SIZE_MAX)
        ++count;
    core.stream_next = page + count;
    return count;
}

static size_t adaptive_reserve(size_t page, size_t count) {
    job_t *tail = &core.background;
    size_t frame = core.next_frame;
    if (count > core.frame_count - frame)
        frame = 0;
    /* With an existing tail, new allocations are single-page demand jobs.
     * Keep the uncompleted reservation available for resume. */
    if (tail->valid && frame >= tail->slot && frame - tail->slot < tail->count) {
        frame = tail->slot + tail->count;
        if (frame == core.frame_count) frame = 0;
    }
    for (size_t i = 0; i < count;) {
        const page_frame_t *entry = &core.frame[frame + i];
        size_t run = 1;
        if (entry->ready) {
            while (i + run < count && entry[run].ready && entry[run].page == entry->page + run)
                ++run;
            driver_mmu_unmap(adaptive_physical(frame + i), adaptive_virtual(entry->page),
                             run * MMAP_PAGE_SIZE);
            core.stats.evicted_pages += run;
        }
        i += run;
    }
    for (size_t i = 0; i < count; ++i)
        core.frame[frame + i] = (page_frame_t){page + i, 0};
    core.next_frame = frame + count == core.frame_count ? 0 : frame + count;
    if (page + count > core.issued_end)
        core.issued_end = page + count;
    return frame;
}

static job_t adaptive_job(size_t frame, size_t page, size_t count) {
    return (job_t){
        .slot = frame,
        .first = page,
        .count = count,
        .total = min_size(count * MMAP_PAGE_SIZE, core.data_len - page * MMAP_PAGE_SIZE),
        .valid = 1
    };
}

static void adaptive_wait(size_t frame) {
    while (!core.frame[frame].ready && !core.failed) {
        driver_unlock();
        driver_lock();
    }
}

static void adaptive_fault(size_t page) {
    job_t *urgent = &core.urgent;
    job_t *tail = &core.background;
    if (resident_frame(page) != SIZE_MAX) return;

    int in_tail = tail->valid && page >= tail->first && page - tail->first < tail->count;
    if (in_tail && tail->id && page - tail->first == tail->copied / MMAP_PAGE_SIZE &&
        tail->segment <= 2 * MMAP_PAGE_SIZE &&
        (tail->copied + tail->segment == tail->total ||
         tail->copied % MMAP_PAGE_SIZE + tail->segment >= MMAP_PAGE_SIZE)) {
        ++core.stats.prefetch_waits;
        adaptive_wait(tail->slot + page - tail->first);
        return;
    }
    if (tail->id) {
        advance_job(tail, driver_dma_kill(tail->id));
        adaptive_publish(tail);
        if (resident_frame(page) != SIZE_MAX) {
            adaptive_dispatch();
            return;
        }
    }
    if (in_tail && tail->valid) {
        size_t local = page - tail->first;
        *urgent = adaptive_job(tail->slot + local, page, 1);
        if (local == tail->copied / MMAP_PAGE_SIZE)
            urgent->copied = tail->copied % MMAP_PAGE_SIZE;
    } else {
        size_t count = 1;
        if (tail->valid) {
            core.stream_next = page + 1;
            core.stream_confidence = 0;
        } else {
            count = adaptive_read_pages(page);
        }
        size_t frame = adaptive_reserve(page, count);
        /* A local pair can share one hardware transaction. Longer speculative
         * runs keep their own preemptible tail, behind the first demand page. */
        size_t foreground = 1;
        if (count == 2 && core.pages - page > 1 &&
            core.data_len - page * MMAP_PAGE_SIZE >= 2 * MMAP_PAGE_SIZE) {
            size_t offset = core.source_start + page * MMAP_PAGE_SIZE;
            if (driver_offset2paddr(offset).contiguous_len >= 2 * MMAP_PAGE_SIZE)
                foreground = 2;
        }
        *urgent = adaptive_job(frame, page, foreground);
        if (count > foreground)
            *tail = adaptive_job(frame + 1, page + 1, count - 1);
    }
    size_t frame = urgent->slot;
    adaptive_dispatch();
    adaptive_wait(frame);
}

static void adaptive_done(mmap_dma_id_t id, mmap_dma_status_t status) {
    job_t *job;
    if (core.urgent.valid && core.urgent.id == id) job = &core.urgent;
    else if (core.background.valid && core.background.id == id) job = &core.background;
    else return;
    if (status != MMAP_DMA_OK) {
        job->id = 0;
        job->valid = 0;
        core.failed = 1;
        ++core.stats.dma_errors;
        return;
    }

    advance_job(job, job->segment);
    adaptive_publish(job);
    adaptive_dispatch();
}

int baremmap_init(const baremmap_config_t *cfg) {
    size_t windows;
    if (!cfg || !cfg->virtual_base || cfg->virtual_base % MMAP_PAGE_SIZE || !cfg->virtual_size || cfg->virtual_size - 1 > UINTPTR_MAX - cfg->virtual_base || !cfg->window_pages || cfg->window_pages > 64 || cfg->window_pages > SIZE_MAX / MMAP_PAGE_SIZE || cfg->policy < BAREMMAP_DEMAND || cfg->policy > BAREMMAP_ADAPTIVE) return 0;
    windows = cfg->cache_bytes / (cfg->window_pages * MMAP_PAGE_SIZE);
    if (windows < 2 || windows > BAREMMAP_MAX_SLOTS) return 0;
    core.cfg = *cfg;
    core.slots = windows;
    core.window_bytes = cfg->window_pages * MMAP_PAGE_SIZE;
    core.physical = driver_pmemalloc(windows * core.window_bytes);
    core.mounted = core.failed = 0;
    core.clock = 0;
    core.urgent = core.background = (job_t){0};
    core.frame_count = 0;
    core.next_frame = 0;
    core.stream_next = SIZE_MAX;
    core.issued_end = 0;
    core.stream_confidence = 0;
    core.stats = (baremmap_stats_t){0};
    core.stats.cache_bytes = windows * core.window_bytes;
    core.stats.metadata_bytes = sizeof(core);
    if (cfg->policy == BAREMMAP_ADAPTIVE && windows <= BAREMMAP_MAX_SLOTS / cfg->window_pages) {
        core.frame_count = windows * cfg->window_pages;
        for (size_t i = 0; i < core.frame_count; ++i)
            core.frame[i].ready = 0;
    } else {
        for (size_t i = 0; i < windows; ++i)
            core.slot[i] = (slot_t){SIZE_MAX, 0, 0, 0, 64};
    }
    return 1;
}
mmap_vaddr_t mmap(size_t offset, size_t len) {
    size_t prefix = offset % MMAP_PAGE_SIZE;
    if (!core.slots || core.mounted || !len || len > SIZE_MAX - offset || len > SIZE_MAX - prefix || page_count(prefix + len) > core.cfg.virtual_size / MMAP_PAGE_SIZE) return 0;
    core.source_start = offset - prefix;
    core.data_len = prefix + len;
    core.pages = page_count(core.data_len);
    core.mounted = 1;
    return core.cfg.virtual_base + prefix;
}
void page_fault(mmap_vaddr_t vaddr) {
    size_t page, tag, local, slot;
    uint64_t bit;
    if (!core.mounted || vaddr < core.cfg.virtual_base || vaddr - core.cfg.virtual_base >= core.data_len) return;
    page = (vaddr - core.cfg.virtual_base) / MMAP_PAGE_SIZE;
    tag = page / core.cfg.window_pages;
    local = page % core.cfg.window_pages;
    bit = UINT64_C(1) << local;
    driver_lock();
    if (core.failed) { driver_unlock(); return; }
    ++core.stats.faults;
    if (core.frame_count) {
        adaptive_fault(page);
        driver_unlock();
        return;
    }
    slot = find_or_allocate(tag);
    slot_t *s = &core.slot[slot];
    s->stamp = ++core.clock;
    if (core.cfg.policy == BAREMMAP_FORWARD || (core.cfg.policy == BAREMMAP_ADAPTIVE && s->last_fault < 64 && local == (size_t)s->last_fault + 1)) {
        uint64_t mask = low_bits(group_pages(tag)) & ~low_bits(local + 1) & ~s->ready;
        if (core.background.valid && core.background.slot == slot) mask &= ~bit_range(core.background.first, core.background.count);
        s->want |= mask;
    }
    s->last_fault = (unsigned)local;
    if (!(s->ready & bit)) {
        if (covers(&core.background, slot, local)) ++core.stats.prefetch_waits;
        else {
            if (core.background.valid && core.background.id) {
                advance_job(&core.background, driver_dma_kill(core.background.id));
                publish_window(&core.background);
            }
            make_job(&core.urgent, slot, local, 1);
        }
    }
    dispatch();
    while (!(s->ready & bit) && !core.failed) {
        driver_unlock();
        driver_lock();
    }
    driver_unlock();
}
void dma_done(mmap_dma_id_t id, mmap_dma_status_t status) {
    job_t *j;
    driver_lock();
    if (core.frame_count) {
        adaptive_done(id, status);
        driver_unlock();
        return;
    }
    if (core.urgent.valid && core.urgent.id == id) j = &core.urgent;
    else if (core.background.valid && core.background.id == id) j = &core.background;
    else { driver_unlock(); return; }
    if (status != MMAP_DMA_OK) {
        j->id = 0;
        j->valid = 0;
        core.failed = 1;
        ++core.stats.dma_errors;
        driver_unlock();
        return;
    }
    advance_job(j, j->segment);
    publish_window(j);
    dispatch();
    driver_unlock();
}
baremmap_stats_t baremmap_stats(void) {
    baremmap_stats_t result;
    driver_lock();
    result = core.stats;
    driver_unlock();
    return result;
}
