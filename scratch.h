#ifndef SCRATCH_H
#define SCRATCH_H

#if defined(__linux__) && !defined(_DEFAULT_SOURCE)
    #define _DEFAULT_SOURCE
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifndef SCRATCHDEF
    #define SCRATCHDEF extern
#endif

typedef struct {
    uint8_t *start;
    uint32_t mark;
    uint32_t len;
    uint32_t len_minus_one_;
} Scratch;

SCRATCHDEF void *scratch_alloc(Scratch *s, uint32_t size);

SCRATCHDEF void *scratch_alloc_aligned(Scratch *s, uint32_t size, uint32_t alignment);

SCRATCHDEF bool scratch_init(Scratch *s, uint32_t size);

SCRATCHDEF bool scratch_deinit(Scratch *s);

SCRATCHDEF void scratch_zero(Scratch *s);

#define scratch_push(scratch_p, type) (type *)scratch_alloc((scratch_p), sizeof(type))

#define scratch_push_aligned(scratch_p, type, align) (type *)scratch_alloc_aligned((scratch_p), sizeof(type), (align))

#define scratch_push_array(scratch_p, type, len) (type *)scratch_alloc((scratch_p), sizeof(type) * (len))

#define scratch_push_array_aligned(scratch_p, type, len, align) (type *)scratch_alloc_aligned((scratch_p), sizeof(type) * (len), (align))

#endif // #ifndef SCRATCH_H

#ifdef SCRATCH_IMPLEMENTATION

#ifndef SCRATCH_MEMSET
    #include <string.h>
    #define SCRATCH_MEMSET(ptr, val, len) memset(ptr, val, len)
#endif

#ifndef SCRATCH_ASSERT
    #include <assert.h>
    #define SCRATCH_ASSERT(exp) assert(exp)
#endif

#define SCRATCH__IS_POWER_OF_2(num) ((num) > 0 && (((num) & ((num) - 1)) == 0))

#define SCRATCH__ALIGN_FORWARD_POW2(val, align) (((val) + (align) - 1) & ~((align) - 1))

#ifndef SCRATCH_DEFAULT_ALIGNMENT
    #if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
        #define SCRATCH_DEFAULT_ALIGNMENT _Alignof(max_align_t)
    #else
        #define SCRATCH_DEFAULT_ALIGNMENT (2 * sizeof(void *))
    #endif
#endif

// needs to be a power of 2 multiple of system page size
#ifndef SCRATCH_GRANULARITY
    #define SCRATCH_GRANULARITY (65536ul)
#endif

#if !SCRATCH__IS_POWER_OF_2(SCRATCH_GRANULARITY)
    #error "SCRATCH_GRANULARITY must be a power of 2"
#endif

#if defined(_WIN32)

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static void *scratch__create_ring_buffer(uint32_t size) {
    uint8_t *temp1, *temp2, *view1, *view2;
    HANDLE fm;

    temp1 = VirtualAlloc2(NULL, NULL, 2 * size, MEM_RESERVE | MEM_RESERVE_PLACEHOLDER, PAGE_NOACCESS, NULL, 0);
    if (!temp1) {
        return NULL;
    }

    if (!VirtualFree(temp1, size, MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER)) {
        VirtualFree(temp1, 0, MEM_RELEASE);
        return NULL;
    }

    temp2 = temp1 + size;

    fm = CreateFileMapping(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, size, NULL);
    if (!fm) {
        VirtualFree(temp1, 0, MEM_RELEASE);
        VirtualFree(temp2, 0, MEM_RELEASE);
        return NULL;
    }

    view1 = MapViewOfFile3(fm, NULL, temp1, 0, size, MEM_REPLACE_PLACEHOLDER, PAGE_READWRITE, NULL, 0);
    if (!view1) {
        VirtualFree(temp1, 0, MEM_RELEASE);
        VirtualFree(temp2, 0, MEM_RELEASE);
        CloseHandle(fm);
        return NULL;
    }

    view2 = MapViewOfFile3(fm, NULL, temp2, 0, size, MEM_REPLACE_PLACEHOLDER, PAGE_READWRITE, NULL, 0);
    if (!view2) {
        VirtualFree(temp2, 0, MEM_RELEASE);
        CloseHandle(fm);
        UnmapViewOfFileEx(view1, 0);
        return NULL;
    }

    WIN32_MEMORY_RANGE_ENTRY mem[2];
    mem[0].VirtualAddress = view1;
    mem[0].NumberOfBytes = size;
    mem[1].VirtualAddress = view2;
    mem[1].NumberOfBytes = size;
    if (!PrefetchVirtualMemory(NULL, 2, mem, 0)) {
        CloseHandle(fm);
        UnmapViewOfFileEx(view1, 0);
        UnmapViewOfFileEx(view2, 0);
        return NULL;
    }

    CloseHandle(fm);
    return view1;
}

static bool scratch__destroy_ring_buffer(void *start, uint32_t size) {
    return (UnmapViewOfFile(start) && UnmapViewOfFile(((uint8_t *)start) + size));
}

#elif defined(__linux__) // #if defined(_WIN32)

#include <unistd.h>
#include <sys/mman.h>

static void *scratch__create_ring_buffer(uint32_t size) {
    int fd;
    uint8_t *start;

    fd = memfd_create("scratch", 0);
    if (fd == -1) return NULL;

    if (ftruncate(fd, size) == -1) {
        close(fd);
        return NULL;
    }

    start = mmap(NULL, size * 2, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (start == MAP_FAILED) {
        close(fd);
        return NULL;
    }

    if (mmap(start, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED | MAP_POPULATE, fd, 0) == MAP_FAILED) {
        munmap(start, size * 2);
        close(fd);
        return NULL;
    }

    if (mmap(start + size, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED | MAP_POPULATE, fd, 0) == MAP_FAILED) {
        munmap(start, size * 2);
        close(fd);
        return NULL;
    }

    close(fd);
    return start;
}

static bool scratch__destroy_ring_buffer(void *start, uint32_t size) {
    return (munmap(start, size * 2) == 0);
}

#else // #elif defined(__linux__)
    #error "supported platform not detected"
#endif

static uint32_t scratch__round_non_zero_to_next_power_of_2(uint32_t val) {
    --val;
    val |= val >> 1;
    val |= val >> 2;
    val |= val >> 4;
    val |= val >> 8;
    val |= val >> 16;
    return val + 1;
}

SCRATCHDEF void *scratch_alloc(Scratch *s, uint32_t size) {
    SCRATCH_ASSERT(s->start);
    SCRATCH_ASSERT(size <= s->len);
    uint32_t mark = SCRATCH__ALIGN_FORWARD_POW2(s->mark, SCRATCH_DEFAULT_ALIGNMENT) & s->len_minus_one_;
    void *addr = s->start + mark;
    s->mark = mark + size;
    return addr;
}

SCRATCHDEF void *scratch_alloc_aligned(Scratch *s, uint32_t size, uint32_t alignment) {
    SCRATCH_ASSERT(s->start);
    SCRATCH_ASSERT(size <= s->len);
    SCRATCH_ASSERT(SCRATCH__IS_POWER_OF_2(alignment));
    SCRATCH_ASSERT(alignment <= SCRATCH_GRANULARITY);
    uint32_t mark = SCRATCH__ALIGN_FORWARD_POW2(s->mark, alignment) & s->len_minus_one_;
    void *addr = s->start + mark;
    s->mark = mark + size;
    return addr;
}

SCRATCHDEF bool scratch_init(Scratch *s, uint32_t size) {
    if (size < SCRATCH_GRANULARITY) {
        size = SCRATCH_GRANULARITY;
    } else {
        size = scratch__round_non_zero_to_next_power_of_2(size);
    }

    void *start = scratch__create_ring_buffer(size);
    if (!start) return false;
    s->start = start;
    s->mark = 0;
    s->len = size;
    s->len_minus_one_ = size - 1;
    return true;
}

SCRATCHDEF bool scratch_deinit(Scratch *s) {
    SCRATCH_ASSERT(s->start);
    if (!scratch__destroy_ring_buffer(s->start, s->len)) return false;
    SCRATCH_MEMSET(s, 0, sizeof(Scratch));
    return true;
}

SCRATCHDEF void scratch_zero(Scratch *s) {
    SCRATCH_ASSERT(s->start);
    SCRATCH_MEMSET(s->start, 0, s->len);
}

#endif // #ifdef SCRATCH_IMPLEMENTATION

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
