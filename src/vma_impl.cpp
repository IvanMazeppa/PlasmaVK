// src/vma_impl.cpp
// Build this TU as part of your target (no other file should define VMA_IMPLEMENTATION).

#define VMA_IMPLEMENTATION
// We rely on Volk + helper, so VMA doesn't fetch functions itself:
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 0

#include <volk.h>
#include <vma/vk_mem_alloc.h> // vcpkg path; if yours is <vk_mem_alloc.h>, switch include accordingly
