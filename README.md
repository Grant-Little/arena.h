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
