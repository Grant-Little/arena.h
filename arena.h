#ifndef ARENA_H
#define ARENA_H

#if defined(__linux__) && !defined(_DEFAULT_SOURCE)
    #define _DEFAULT_SOURCE
#endif

#include <stddef.h>

typedef struct {
    unsigned char *start;
    size_t next_bump;
    size_t next_commit;
    size_t cap;
} Arena;

void *arena_alloc(Arena *a, size_t size);

void *arena_alloc_aligned(Arena *a, size_t size, size_t alignment);

void *arena_private_realloc(Arena *private_arena, size_t size);

int arena_init(Arena *a__out, size_t reserve_size, size_t initial_commit_size);

int arena_deinit(Arena *a);

int arena_decommit(Arena *a);

void arena_clear(Arena *a);

void arena_clear_and_zero(Arena *a);

#endif /* #ifndef ARENA_H */

#ifdef ARENA_IMPLEMENTATION

#include <string.h>

/*
 * ARENA_ASSERT is only used to verify that
 * alignment is a power of 2 (1, 2, 4, 8, 16)
 */
#ifndef ARENA_ASSERT
    #include <assert.h>
    #define ARENA_ASSERT(exp) assert(exp)
#endif

#define ARENA__IS_POWER_OF_2(num) ((num) > 0 && (((num) & ((num) - 1)) == 0))

/*
 * if you're compiling with support for c11,
 * then we use max_align_t for default alignment
 * otherwise our default alignment is twice the size of a pointer
 */
#ifndef ARENA_DEFAULT_ALIGNMENT
    #if __STDC_VERSION__ >= 201112L
        #define ARENA_DEFAULT_ALIGNMENT _Alignof(max_align_t)
    #else
        #define ARENA_DEFAULT_ALIGNMENT (2 * sizeof(void *))
    #endif
#endif

/* default page size for amd64 */
#ifndef ARENA_PAGE_SIZE
    #define ARENA_PAGE_SIZE 4096ul
#endif

#if !ARENA__IS_POWER_OF_2(ARENA_PAGE_SIZE)
    #error "ARENA_PAGE_SIZE must be a power of 2"
#endif

/*
 * should be a power of 2 multiple of page size
 * default value is 65536 (64k)
 */
#ifndef ARENA_COMMIT_GRANULARITY
    #define ARENA_COMMIT_GRANULARITY (ARENA_PAGE_SIZE * 16)
#endif

#if !ARENA__IS_POWER_OF_2(ARENA_COMMIT_GRANULARITY)
    #error "ARENA_COMMIT_GRANULARITY must be a power of 2"
#endif

/*
 * should be a power of 2 multiple of commit granularity
 * default value is 268435456 (256m)
 */
#ifndef ARENA_DEFAULT_RESERVE_SIZE
    #define ARENA_DEFAULT_RESERVE_SIZE (ARENA_COMMIT_GRANULARITY * 4096)
#endif

#if !ARENA__IS_POWER_OF_2(ARENA_DEFAULT_RESERVE_SIZE)
    #error "ARENA_DEFAULT_RESERVE_SIZE must be a power of 2"
#endif

#if defined(_WIN32)

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static void *arena__reserve_pages(size_t size) {
    return VirtualAlloc(NULL, size, MEM_RESERVE, PAGE_NOACCESS);
}

static int arena__commit_pages(void *page_aligned_addr, size_t size) {
    return (VirtualAlloc(page_aligned_addr, size, MEM_COMMIT, PAGE_READWRITE) != NULL);
}

static int arena__decommit_pages(void *page_aligned_addr, size_t size) {
    return (VirtualFree(page_aligned_addr, size, MEM_DECOMMIT) != 0);
}

static int arena__free_pages(void *reserved_addr, size_t size) {
    (void)size;
    return (VirtualFree(reserved_addr, 0, MEM_RELEASE) != 0);
}

#elif defined(__linux__) /* #if defined(_WIN32) */

#include <sys/mman.h>

static void *arena__reserve_pages(size_t size) {
    void *result = mmap(NULL, size , PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);

    if (result == MAP_FAILED) {
        return NULL;
    } else {
        return result;
    }
}

static int arena__commit_pages(void *page_aligned_addr, size_t size) {
    return (mprotect(page_aligned_addr, size, PROT_READ | PROT_WRITE) == 0);
}

static int arena__decommit_pages(void *page_aligned_addr, size_t size) {
    if (mprotect(page_aligned_addr, size, PROT_NONE) != 0) {
        return 0;
    } else {
        return (madvise(page_aligned_addr, size, MADV_DONTNEED) == 0);
    }
}

static int arena__free_pages(void *reserved_addr, size_t size) {
    return (munmap(reserved_addr, size) == 0);
}

#endif /* #elif defined(__linux__) */

static size_t arena__align_forward_pow2(size_t val, size_t align) {
    return (val + align - 1) & ~(align - 1);
}

static int arena__init_zii(Arena *a, size_t requested_alloc_size) {
    size_t reserve_size = requested_alloc_size * 4;
    if (ARENA_DEFAULT_RESERVE_SIZE > reserve_size) reserve_size = ARENA_DEFAULT_RESERVE_SIZE;
    if (!arena_init(a, reserve_size, requested_alloc_size)) {
        return 0;
    } else {
        return 1;
    }
}

static void *arena__alloc_aligned_no_assert(Arena *a, size_t size, size_t alignment) {
    size_t next_bump = arena__align_forward_pow2(a->next_bump, alignment);
    if (next_bump + size > a->cap) {
        if (!a->start) {
            if (!arena__init_zii(a, size)) {
                return NULL;
            }
        } else {
            return NULL;
        }
    }

    if (next_bump + size > a->next_commit) {
        size_t commit_size = arena__align_forward_pow2((next_bump + size) - a->next_commit, ARENA_COMMIT_GRANULARITY);
        if (!arena__commit_pages(a->start + a->next_commit, commit_size)) {
            return NULL;
        } else {
            a->next_commit += commit_size;
        }
    }

    {
        void *addr = a->start + next_bump;
        a->next_bump = next_bump + size;
        return addr;
    }
}

void *arena_alloc(Arena *a, size_t size) {
    return arena__alloc_aligned_no_assert(a, size, ARENA_DEFAULT_ALIGNMENT);
}

void *arena_alloc_aligned(Arena *a, size_t size, size_t alignment) {
    ARENA_ASSERT(ARENA__IS_POWER_OF_2(alignment));
    return arena__alloc_aligned_no_assert(a, size, alignment);
}

void *arena_private_realloc(Arena *private_arena, size_t size) {
    if (size > private_arena->cap) {
        if (!private_arena->start) {
            if (!arena__init_zii(private_arena, size)) {
                return NULL;
            }
        } else {
            return NULL;
        }
    }

    if (size > private_arena->next_commit) {
        size_t commit_size = arena__align_forward_pow2(size - private_arena->next_commit, ARENA_COMMIT_GRANULARITY);
        if (!arena__commit_pages(private_arena->start + private_arena->next_commit, commit_size)) {
            return NULL;
        } else {
            private_arena->next_commit += commit_size;
        }
    }

    private_arena->next_bump = size;
    return private_arena->start;
}

int arena_init(Arena *a__out, size_t reserve_size, size_t initial_commit_size) {
    size_t aligned_reserve_size = arena__align_forward_pow2(reserve_size, ARENA_COMMIT_GRANULARITY);
    size_t aligned_commit_size = arena__align_forward_pow2(initial_commit_size, ARENA_COMMIT_GRANULARITY);

    unsigned char *pages = arena__reserve_pages(aligned_reserve_size);
    if (!pages) return 0;
    if (!arena__commit_pages(pages, aligned_commit_size)) {
        arena__free_pages(pages, aligned_reserve_size);
        return 0;
    }

    a__out->start = pages;
    a__out->next_bump = 0;
    a__out->next_commit = aligned_commit_size;
    a__out->cap = aligned_reserve_size;
    return 1;
}

int arena_deinit(Arena *a) {
    if (a->start) {
        if (!arena__free_pages(a->start, a->cap)) {
            return 0;
        } else {
            memset(a, 0, sizeof(Arena));
            return 1;
        }
    } else {
        memset(a, 0, sizeof(Arena));
        return 1;
    }
}

int arena_decommit(Arena *a) {
    if (!arena__decommit_pages(a->start, a->next_commit)) {
        return 0;
    } else {
        a->next_bump = 0;
        a->next_commit = 0;
        return 1;
    }
}

void arena_clear(Arena *a) {
    a->next_bump = 0;
}

void arena_clear_and_zero(Arena *a) {
    if (a->start) memset(a->start, 0, a->next_bump);
    a->next_bump = 0;
}

#endif /* #ifdef ARENA_IMPLEMENTATION */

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
