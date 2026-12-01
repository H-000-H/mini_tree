/**
 * @file memory.h
 * @author H-000-H
 * @brief Memory pool and global heap API (malloc/free model)
 * @details
 *  All allocations return 8-byte-aligned user pointers preceded by an in-band
 *  block header (freelist) or drawn from headerless size-class pages (slab).
 *  Three mutually exclusive compile-time modes:
 *   1. Default: first-fit freelist with splitting and adjacent coalescing.
 *   2. CONFIG_OPEN_SLAB: requests <= MINI_OS_SLAB_MAX_BYTES use size-class
 *      pages carved once from the pool head at init, falling back to the
 *      freelist when a class is exhausted.
 *   3. CONFIG_MINI_OS_SLAB_STATIC: global malloc/free serves small requests
 *      from a dedicated static slab array first, leaving 100% of linker heap
 *      RAM to the freelist and falling back to the heap when exhausted.
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef MEMORY_H
#define MEMORY_H
#if defined(__cplusplus)
extern "C"
{
#endif
#include <list.h>
#include <redef.h>

#if defined(CONFIG_OPEN_SLAB) && defined(CONFIG_MINI_OS_SLAB_STATIC)
#error "CONFIG_OPEN_SLAB and CONFIG_MINI_OS_SLAB_STATIC are mutually exclusive"
#endif
#if defined(CONFIG_OPEN_SLAB) || defined(CONFIG_MINI_OS_SLAB_STATIC)
#include "mem_heap.h"
#endif

#ifdef CONFIG_MINI_OS_MEMORY_NAME_LEN
#define MINI_OS_MEMORY_NAME_LEN CONFIG_MINI_OS_MEMORY_NAME_LEN
#else
#define MINI_OS_MEMORY_NAME_LEN 16
#endif

#ifdef CONFIG_MINI_OS_MEMORY_MAX_SEGS
#define MINI_OS_MEMORY_MAX_SEGS CONFIG_MINI_OS_MEMORY_MAX_SEGS
#else
#define MINI_OS_MEMORY_MAX_SEGS 4
#endif
// clang-format off
typedef struct mini_os_buffer_freelist_config mini_os_buffer_freelist_config_t;
/**
 * @brief In-band freelist block header preceding each 8-byte-aligned payload.
 * @note `size` and `magic` remain valid in both states; `node` is linked only
 *       while `magic == MINI_OS_MEMORY_MAGIC_FREE`.
 */
struct mini_os_buffer_freelist_config
{
    mini_os_uint32_t size;      /**< Payload capacity in bytes */
    mini_os_list_t   node;      /**< Freelist link (valid only when free) */
    mini_os_uint32_t magic;     /**< MINI_OS_MEMORY_MAGIC_ALLOC or _FREE */
};

/** @brief Registered pool memory segment (sorted by `len` ascending). */
struct mini_os_memory_seg
{
    mini_os_uint8_t* base;
    mini_os_size_t   len;
};

/** @brief Memory pool descriptor. */
struct mini_os_memory
{
    char             name[MINI_OS_MEMORY_NAME_LEN];             /**< NUL-terminated debug name */
    mini_os_uint8_t* pool_base;                                 /**< Initial segment base */
    mini_os_size_t   pool_size;                                 /**< Initial segment size in bytes */
    mini_os_size_t   total_size;                                /**< Sum of all segment sizes */
    mini_os_size_t   free_size;                                 /**< Free bytes on freelist (incl. free headers) */
    mini_os_list_t            free_list;                        /**< Freelist sentinel */
    struct mini_os_memory_seg segs[MINI_OS_MEMORY_MAX_SEGS];    /**< Registered segments */
    mini_os_uint32_t          seg_count;                        /**< Active segment count */
    mini_os_atomic_uint32_t   used_count;                       /**< Currently allocated blocks */
    mini_os_atomic_uint32_t   peak;                             /**< Peak allocated blocks */
#ifdef CONFIG_OPEN_SLAB
    mini_os_uint8_t* slab_base;                                 /**< Slab zone carved once at init */
    mini_os_size_t        slab_size;                            /**< Slab zone bytes (pages * MINI_OS_SLAB_PAGE_SIZE) */
    mini_os_single_list_t slab_free[MINI_OS_SLAB_CLASS_COUNT];  /**< Per-class free slot sentinels */
    mini_os_uint32_t      slab_page_count;                      /**< Carved slab page count */
#endif
};
typedef struct mini_os_memory mini_os_memory_t;

/** @brief Memory pool initialization parameters. */
typedef struct mini_os_memory_config
{
    const char* name;                                           /**< Optional debug name (may be MINI_OS_NULL) */
    void*       static_mem;                                     /**< Exclusive 8-byte-aligned backing buffer */
    mini_os_size_t static_len;                                  /**< Backing buffer size in bytes */
} mini_os_memory_config_t;
// clang-format on

/**
 * @brief Initialize a memory pool over caller-supplied backing storage.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL (bad args or buffer too small),
 *         MINI_OS_ERR_NOSPC, or MINI_OS_ERR_NOMEM (CONFIG_OPEN_SLAB: < 1 slab page fits).
 */
mini_os_err_t mini_os_memory_init(mini_os_memory_t* pool, const mini_os_memory_config_t* config);

/**
 * @brief Reset pool descriptor and release backing storage ownership to caller.
 * @note Invalidates all outstanding allocations from @p pool.
 */
mini_os_err_t mini_os_memory_deinit(mini_os_memory_t* pool);

/**
 * @brief Allocate an 8-byte-aligned block of at least @p size bytes.
 * @return Payload pointer, or MINI_OS_NULL on invalid args or exhaustion.
 * @note With CONFIG_OPEN_SLAB, sizes <= MINI_OS_SLAB_MAX_BYTES try the matching
 *       slab class first and fall back to the freelist when exhausted.
 */
void* mini_os_memory_alloc(mini_os_memory_t* pool, mini_os_size_t size);

/**
 * @brief Free a block allocated from @p pool and coalesce adjacent free blocks.
 * @return MINI_OS_OK, or MINI_OS_ERR_INVAL on NULL/foreign/misaligned/double-freed @p ptr.
 */
mini_os_err_t mini_os_memory_free(mini_os_memory_t* pool, void* ptr);

/** @brief ISR-safe alias of mini_os_memory_alloc() (pool lock masks IRQs). */
void* mini_os_memory_alloc_isr(mini_os_memory_t* pool, mini_os_size_t size);

/** @brief ISR-safe alias of mini_os_memory_free() (pool lock masks IRQs). */
mini_os_err_t mini_os_memory_free_isr(mini_os_memory_t* pool, void* ptr);

/**
 * @brief Append a non-overlapping memory segment to @p pool at runtime.
 * @return MINI_OS_OK, MINI_OS_ERR_INVAL (bad args or too small), or MINI_OS_ERR_NOSPC.
 */
mini_os_err_t mini_os_memory_expand(mini_os_memory_t* pool, void* mem, mini_os_size_t len);

/** @brief Return total bytes across all segments of @p pool (0 if NULL). */
mini_os_size_t mini_os_memory_size(const mini_os_memory_t* pool);

/**
 * @brief Return O(1) free bytes on @p pool's freelist (0 if NULL/uninitialized).
 * @note Excludes pages carved for CONFIG_OPEN_SLAB.
 */
mini_os_size_t mini_os_memory_free_space(const mini_os_memory_t* pool);

/** @brief Return current allocated block count of @p pool (0 if NULL). */
mini_os_uint32_t mini_os_memory_used(const mini_os_memory_t* pool);

/** @brief Return peak allocated block count of @p pool (0 if NULL). */
mini_os_uint32_t mini_os_memory_peak(const mini_os_memory_t* pool);

/** @brief Reset @p pool peak count to current allocated count. */
mini_os_err_t mini_os_memory_reset_peak(mini_os_memory_t* pool);

/**
 * @brief Allocate @p size bytes (8-byte aligned) from the linker-backed global heap.
 * @return Payload pointer, or MINI_OS_NULL if `size == 0`, uninitialized, or OOM.
 * @note Initialized via pre-main constructor; safe from ISR once initialized.
 *       Small requests use CONFIG_OPEN_SLAB or CONFIG_MINI_OS_SLAB_STATIC first,
 *       falling back to the heap freelist when the target class is exhausted.
 */
void* mini_os_malloc(mini_os_size_t size);

/**
 * @brief Free a pointer returned by mini_os_malloc() or mini_os_calloc().
 * @return MINI_OS_OK, MINI_OS_ERR_DEFER (heap not ready), or MINI_OS_ERR_INVAL.
 */
mini_os_err_t mini_os_free(void* ptr);

/**
 * @brief Allocate zero-initialized memory for `count * size` bytes.
 * @return 8-byte-aligned pointer, or MINI_OS_NULL on zero arg, overflow, or OOM.
 */
void* mini_os_calloc(mini_os_size_t count, mini_os_size_t size);

/** @brief Return O(1) free freelist bytes in the global heap (0 if not ready). */
mini_os_size_t mini_os_heap_free_space(void);

#if defined(__cplusplus)
}
#endif
#endif /* MEMORY_H */
