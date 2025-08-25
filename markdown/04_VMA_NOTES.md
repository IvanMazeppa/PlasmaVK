# FILE: 04_VMA_NOTES.md
VMA integration (we’re using the SDK’s vulkan-1.lib path)
- One translation unit defines `#define VMA_IMPLEMENTATION` (src/vma_impl.cpp). Do **not** define it anywhere else (linker errors).
- Create allocator with VMA’s standard init; we are **not** importing function pointers from volk (we link against the SDK’s loader).
- Use VMA for SSBO and transient buffers; vmaCreateBuffer / vmaDestroyBuffer.

Refs:
- VMA Quick Start & docs.  [ref1] [ref2]
- General article confirming single-TU VMA_IMPLEMENTATION pattern.  [ref3]
