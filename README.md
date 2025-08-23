# Plasma VK

A plasma fluid dynamics simulation using Vulkan compute shaders.

## Features

- Real-time particle-based plasma simulation
- Vulkan compute shaders for GPU acceleration
- Billboard particle rendering
- ImGui for UI controls

## Prerequisites

- CMake 3.25 or higher
- C++20 compatible compiler
- Vulkan SDK
- vcpkg (for dependency management)

## Dependencies

The project uses vcpkg for dependency management. Required packages:
- Vulkan headers and loader
- GLFW3 (windowing)
- GLM (mathematics)
- ImGui (UI)
- volk (Vulkan meta-loader)
- vk-bootstrap (Vulkan initialization)
- VMA (Vulkan Memory Allocator)
- shaderc (shader compilation)
- SPIRV-Tools (shader optimization)

## Building

```bash
# Configure with vcpkg toolchain
cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE=[path-to-vcpkg]/scripts/buildsystems/vcpkg.cmake

# Build
cmake --build build
```

## Running

The executable will be in the build directory. Shaders are automatically copied to the build output.

```bash
./build/plasma_vk
```

## Project Structure

- `src/` - Source code files
  - `main.cpp` - Main application and Vulkan setup
  - `main.h` - Header with structure definitions
  - `volk_impl.cpp` - Volk implementation
  - `vma_impl.cpp` - VMA implementation
- `shaders/` - GLSL shader files
  - `particles.comp.glsl` - Compute shader for particle simulation
  - `particles_billboard.vert` - Vertex shader for particle rendering
  - `particles_billboard.frag` - Fragment shader for particle rendering

## License

[Add your license here]