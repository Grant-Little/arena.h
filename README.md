## arena.h

arena.h is a custom memory allocator that makes use of Virtual Address Space. Most open source arena allocators operate by building linked lists of memory pools. This library instead reserves a large amount of virtual memory for an arena and then commits it in chunks before passing it to the caller.

Benefits:
- Extremely fast allocation.
- Fully C89 compatible. Any C or C++ compiler written in the last 30 years should compile this library.
- Cross-platform. Supports Windows, Mac, and Linux.
- Embraces Zero Is Initialization.
- STB-style. Minimal. One file. Only runtime dependencies are syscalls and `memset`.

Drawbacks:
- Does not fully support a libc `realloc` style api. For a resizable data structure, store a private arena for your data structure and allocate using `arena_private_realloc`.
  - Unlike libc `realloc`, the returned pointer value will always be the same, so realloc'ing won't invalidate stored pointers.
- Arenas should not be shared between threads.

## scratch.h

If arena.h still isn't fast enough for you, there is scratch.h. It can allocate in O(1) time and is branchless. It is absurdly fast. The main allocator function, `scratch_alloc`, has the following assembly output when compiled with clang using `-O1 -DNDEBUG`:

```nasm
scratch_alloc:
        mov     rcx, qword ptr [rdi + 8]
        add     rcx, 15
        and     rcx, qword ptr [rdi + 24]
        and     rcx, -16
        mov     rax, qword ptr [rdi]
        add     rax, rcx
        add     rcx, rsi
        mov     qword ptr [rdi + 8], rcx
        ret
```

scratch.h is meant for short lifetime allocations and uses a virtual ring buffer design to remove any need for branching.
