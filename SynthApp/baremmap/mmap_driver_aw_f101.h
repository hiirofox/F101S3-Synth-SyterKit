
#ifndef MMAP_DRIVER_AW_F101_H
#define MMAP_DRIVER_AW_F101_H

#include <stddef.h>
#include <stdint.h>
#include <drivers/mmc/sdcard.h>
#include <lib/fatfs/ff.h>

#ifndef BARE_MMAP_PAGE_SIZE
#define BARE_MMAP_PAGE_SIZE 4096
#endif

#define MMAP_PAGE_SIZE ((size_t)BARE_MMAP_PAGE_SIZE)

typedef uintptr_t mmap_paddr_t;
typedef uintptr_t mmap_vaddr_t;
typedef uint64_t mmap_dma_id_t;

typedef enum {
    MMAP_DMA_OK = 0,
    MMAP_DMA_ERROR = 1
} mmap_dma_status_t;

typedef struct {
    mmap_paddr_t paddr;
    size_t contiguous_len;
} mmap_extent_t;

typedef struct {
    uintptr_t base;
    size_t size;
} aw_f101_range_t;

typedef struct {
    size_t offset, len;
    uint64_t lba;
} aw_f101_extent_t;

typedef struct {
    aw_f101_range_t physical_pool;
    aw_f101_range_t page_table_pool;
    aw_f101_range_t virtual_window;
    const aw_f101_range_t* identity;
    size_t identity_count;
    uint32_t max_dma_bytes;
    uint32_t timeout_us;
    DWORD* clmt;
    size_t clmt_words;
    aw_f101_extent_t* extents;
    size_t extent_capacity;
} aw_f101_config_t;

#ifdef __cplusplus
extern "C" {
#endif

    void driver_lock(void);
    void driver_unlock(void);
    mmap_paddr_t driver_pmemalloc(size_t size);
    void driver_mmu_map(mmap_paddr_t paddr, mmap_vaddr_t vaddr, size_t len);
    void driver_mmu_unmap(mmap_paddr_t paddr, mmap_vaddr_t vaddr, size_t len);
    mmap_dma_id_t driver_dma_start(mmap_paddr_t src, mmap_paddr_t dst, size_t len);
    /* With the driver lock held, stop the request without a dma_done callback.
     * Return verified bytes from the request's start, through a destination
     * page boundary or the end of a fully finished request; 0 means no prefix.
     * The destination is no longer owned by DMA on return. */
    size_t driver_dma_kill(mmap_dma_id_t id);
    mmap_extent_t driver_offset2paddr(size_t offset);

    int aw_f101_prepare(const aw_f101_config_t* cfg, FIL* file, sdmmc_pdata_t* card);
    size_t aw_f101_extent_count(void);
    int aw_f101_enable(void);

#ifdef __cplusplus
}
#endif

#endif
