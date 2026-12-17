#ifndef ARENA_H
#define ARENA_H

#if defined(__linux__) && !defined(_DEFAULT_SOURCE)
    #define _DEFAULT_SOURCE
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifndef ARENADEF
    #define ARENADEF extern
#endif

typedef struct {
    uint8_t *start;
    size_t mark;
    size_t committed;
    size_t cap;
} Arena;

ARENADEF void *arena_alloc(Arena *a, size_t size);

ARENADEF void *arena_alloc_aligned(Arena *a, size_t size, size_t alignment);

ARENADEF void *arena_private_realloc(Arena *private_arena, size_t size);

ARENADEF bool arena_init(Arena *a__out, size_t reserve_size, size_t initial_commit_size);

ARENADEF bool arena_deinit(Arena *a);

ARENADEF bool arena_precommit(Arena *a, size_t expected_alloc_size);

ARENADEF bool arena_decommit(Arena *a);

ARENADEF bool arena_decommit_to(Arena *a, size_t committed_size);

ARENADEF void arena_clear(Arena *a);

ARENADEF void arena_clear_and_zero(Arena *a);

typedef struct {
    Arena *a;
    size_t mark;
} Arena_Snapshot;

ARENADEF Arena_Snapshot arena_save(Arena *a);

ARENADEF void arena_restore(Arena_Snapshot as);

ARENADEF void arena_restore_and_zero(Arena_Snapshot as);

#define arena_push(arena_p, type) (type *)arena_alloc((arena_p), sizeof(type))

#define arena_push_aligned(arena_p, type, align) (type *)arena_alloc_aligned((arena_p), sizeof(type), (align))

#define arena_push_array(arena_p, type, len) (type *)arena_alloc((arena_p), sizeof(type) * (len))

#define arena_push_array_aligned(arena_p, type, len, align) (type *)arena_alloc_aligned((arena_p), sizeof(type) * (len), (align))

#endif // #ifndef ARENA_H

#ifdef ARENA_IMPLEMENTATION

#ifndef ARENA_MEMSET
    #include <string.h>
    #define ARENA_MEMSET(ptr, val, len) memset(ptr, val, len)
#endif

#ifndef ARENA_ASSERT
    #include <assert.h>
    #define ARENA_ASSERT(exp) assert(exp)
#endif

#define ARENA__IS_POWER_OF_2(num) ((num) > 0 && (((num) & ((num) - 1)) == 0))

#ifndef ARENA_DEFAULT_ALIGNMENT
    #if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
        #define ARENA_DEFAULT_ALIGNMENT _Alignof(max_align_t)
    #else
        #define ARENA_DEFAULT_ALIGNMENT (2 * sizeof(void *))
    #endif
#endif

// needs to be a power of 2 multiple of system page size
#ifndef ARENA_GRANULARITY
    #define ARENA_GRANULARITY (65536ul)
#endif

#if !ARENA__IS_POWER_OF_2(ARENA_GRANULARITY)
    #error "ARENA_GRANULARITY must be a power of 2"
#endif

// needs to be a power of 2 multiple of granularity
#ifndef ARENA_DEFAULT_RESERVE_SIZE
    #define ARENA_DEFAULT_RESERVE_SIZE (268435456ul)
#endif

#if !ARENA__IS_POWER_OF_2(ARENA_DEFAULT_RESERVE_SIZE) || ARENA_DEFAULT_RESERVE_SIZE < ARENA_GRANULARITY
    #error "ARENA_DEFAULT_RESERVE_SIZE must be a power of 2 and be larger than ARENA_GRANULARITY"
#endif

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN 
    #define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

static void *arena__reserve_pages(size_t size) {
    return VirtualAlloc(NULL, size, MEM_RESERVE, PAGE_NOACCESS);
}

static bool arena__commit_pages(void *page_aligned_addr, size_t size) {
    return (VirtualAlloc(page_aligned_addr, size, MEM_COMMIT, PAGE_READWRITE) != NULL);
}

static bool arena__decommit_pages(void *page_aligned_addr, size_t size) {
    return (VirtualFree(page_aligned_addr, size, MEM_DECOMMIT) != 0);
}

static bool arena__free_pages(void *reserved_addr, size_t size) {
    (void)size;
    return (VirtualFree(reserved_addr, 0, MEM_RELEASE) != 0);
}

#elif defined(__linux__) || defined(__APPLE__) && defined(__MACH__) // #if defined(_WIN32)

#include <sys/mman.h>

static void *arena__reserve_pages(size_t size) {
    void *result = mmap(NULL, size, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);

    if (result == MAP_FAILED) result =  NULL;
    return result;
}

static bool arena__commit_pages(void *page_aligned_addr, size_t size) {
    return (mprotect(page_aligned_addr, size, PROT_READ | PROT_WRITE) == 0);
}

static bool arena__decommit_pages(void *page_aligned_addr, size_t size) {
    if (mprotect(page_aligned_addr, size, PROT_NONE) != 0) {
        return false;
    } else {
#if defined(__APPLE__) && defined(__MACH__)
        return (madvise(page_aligned_addr, size, MADV_FREE) == 0);
#else
        return (madvise(page_aligned_addr, size, MADV_DONTNEED) == 0);
#endif
    }
}

static bool arena__free_pages(void *reserved_addr, size_t size) {
    return (munmap(reserved_addr, size) == 0);
}

#else // #elif defined(__linux__) || defined(__APPLE__) && defined(__MACH__)
    #error "supported platform not detected"
#endif

static size_t arena__align_forward_pow2(size_t val, size_t align) {
    return (val + align - 1) & ~(align - 1);
}

static bool arena__init_zii(Arena *a, size_t requested_alloc_size) {
    size_t reserve_size = requested_alloc_size * 4;
    if (ARENA_DEFAULT_RESERVE_SIZE > reserve_size) reserve_size = ARENA_DEFAULT_RESERVE_SIZE;
    return arena_init(a, reserve_size, requested_alloc_size);
}

static void *arena__alloc_aligned_no_assert(Arena *a, size_t size, size_t alignment) {
    size_t mark = arena__align_forward_pow2(a->mark, alignment);
    if (size > a->cap - mark) {
        if (!a->start) {
            if (!arena__init_zii(a, size)) return NULL;
        } else {
            return NULL;
        }
    }

    if (size > a->committed - mark) {
        size_t commit_size = arena__align_forward_pow2((mark + size) - a->committed, ARENA_GRANULARITY);
        if (!arena__commit_pages(a->start + a->committed, commit_size)) {
            return NULL;
        } else {
            a->committed += commit_size;
        }
    }

    void *addr = a->start + mark;
    a->mark = mark + size;
    return addr;
}

ARENADEF void *arena_alloc(Arena *a, size_t size) {
    return arena__alloc_aligned_no_assert(a, size, ARENA_DEFAULT_ALIGNMENT);
}

ARENADEF void *arena_alloc_aligned(Arena *a, size_t size, size_t alignment) {
    ARENA_ASSERT(ARENA__IS_POWER_OF_2(alignment));
    ARENA_ASSERT(alignment <= ARENA_GRANULARITY);
    return arena__alloc_aligned_no_assert(a, size, alignment);
}

ARENADEF void *arena_private_realloc(Arena *private_arena, size_t size) {
    if (size > private_arena->cap) {
        if (!private_arena->start) {
            if (!arena__init_zii(private_arena, size)) return NULL;
        } else {
            return NULL;
        }
    }

    if (size > private_arena->committed) {
        size_t commit_size = arena__align_forward_pow2(size - private_arena->committed, ARENA_GRANULARITY);
        if (!arena__commit_pages(private_arena->start + private_arena->committed, commit_size)) {
            return NULL;
        } else {
            private_arena->committed += commit_size;
        }
    }

    private_arena->mark = size;
    return private_arena->start;
}

ARENADEF bool arena_init(Arena *a__out, size_t reserve_size, size_t initial_commit_size) {
    uint8_t *pages;
    size_t aligned_reserve_size = arena__align_forward_pow2(reserve_size, ARENA_GRANULARITY);
    size_t aligned_commit_size = arena__align_forward_pow2(initial_commit_size, ARENA_GRANULARITY);
    if (aligned_reserve_size < aligned_commit_size) aligned_reserve_size = aligned_commit_size;

    pages = arena__reserve_pages(aligned_reserve_size);
    if (!pages) return false;
    if (aligned_commit_size > 0) {
        if (!arena__commit_pages(pages, aligned_commit_size)) {
            arena__free_pages(pages, aligned_reserve_size);
            return false;
        }
    }

    a__out->start = pages;
    a__out->mark = 0;
    a__out->committed = aligned_commit_size;
    a__out->cap = aligned_reserve_size;
    return true;
}

ARENADEF bool arena_deinit(Arena *a) {
    if (a->start) {
        if (!arena__free_pages(a->start, a->cap)) return false;
    }
    ARENA_MEMSET(a, 0, sizeof(Arena));
    return true;
}

ARENADEF bool arena_precommit(Arena *a, size_t expected_alloc_size) {
    size_t mark = a->mark;
    if (!arena_alloc(a, expected_alloc_size)) return false;
    a->mark = mark;
    return true;
}

ARENADEF bool arena_decommit(Arena *a) {
    if (!a->start || a->committed == 0) return true;
    if (!arena__decommit_pages(a->start, a->committed)) return false;
    a->mark = 0;
    a->committed = 0;
    return true;
}

ARENADEF bool arena_decommit_to(Arena *a, size_t committed_size) {
    if (!a->start) return true;
    committed_size = arena__align_forward_pow2(committed_size, ARENA_GRANULARITY);
    if (a->committed <= committed_size) return true;
    if (a->mark > committed_size) return false;
    if (!arena__decommit_pages(a->start + committed_size, a->committed - committed_size)) return false;
    a->committed = committed_size;
    return true;
}

ARENADEF void arena_clear(Arena *a) {
    a->mark = 0;
}

ARENADEF void arena_clear_and_zero(Arena *a) {
    if (a->start) ARENA_MEMSET(a->start, 0, a->mark);
    a->mark = 0;
}

ARENADEF Arena_Snapshot arena_save(Arena *a) {
    Arena_Snapshot as;
    as.a = a;
    as.mark = a->mark;
    return as;
}

ARENADEF void arena_restore(Arena_Snapshot as) {
    ARENA_ASSERT(as.mark <= as.a->mark);
    as.a->mark = as.mark;
}

ARENADEF void arena_restore_and_zero(Arena_Snapshot as) {
    ARENA_ASSERT(as.mark <= as.a->mark);
    if (as.a->start) ARENA_MEMSET(as.a->start + as.mark, 0, as.a->mark - as.mark);
    as.a->mark = as.mark;
}

#endif // #ifdef ARENA_IMPLEMENTATION

/*
Permission to use, copy, modify, and/or distribute this software for
any purpose with or without fee is hereby granted.

THE SOFTWARE IS PROVIDED “AS IS” AND THE AUTHOR DISCLAIMS ALL
WARRANTIES WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES
OF MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE
FOR ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY
DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN
AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT
OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
*/
