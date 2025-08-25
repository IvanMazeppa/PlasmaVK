# Plasma VK - Modern Vulkan Particle Simulation

A high-performance plasma particle simulation leveraging modern Vulkan 1.4 features including mesh shaders, timeline semaphores, and volumetric raymarching.

## 🚀 Performance Highlights

- **1 Million particles** at 145+ FPS on RTX 4060 Ti
- **Mesh shaders** for GPU-driven geometry generation (no vertex buffers!)
- **Volumetric raymarching** for atmospheric plasma effects
- **Timeline semaphores** for efficient GPU synchronization

## Features

### Core Technology
- **Vulkan 1.4** with automatic fallback to 1.3
- **VK_EXT_mesh_shader** for modern GPU geometry generation
- **VK_EXT_descriptor_indexing** for bindless resources
- **Dynamic rendering** (no render passes)
- **VMA (Vulkan Memory Allocator)** for optimized memory management

### Rendering Pipeline
- **Compute shader** particle physics simulation with damping
- **Mesh shader** GPU-driven billboard quad generation
- **Volumetric raymarching** for plasma atmosphere effects
- **Rotating 3D camera** for dynamic visualization
- **Soft circular particle sprites** with alpha blending

## Requirements

### Hardware
- GPU with Vulkan 1.3+ support
- Mesh shader support highly recommended (NVIDIA Turing/AMD RDNA2 or newer)
- 4GB+ VRAM recommended
- Tested on RTX 4060 Ti (Ada Lovelace)

### Software
- Windows 10/11 or Linux
- Visual Studio 2022 (Windows) or GCC 11+ (Linux)
- Vulkan SDK 1.3.296+
- CMake 3.20+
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

### Windows (Visual Studio 2022 - Recommended)

Using CMake presets (easiest):
```batch
# Configure with preset
cmake --preset windows-msvc-Release

# Build
cmake --build --preset windows-msvc-Release
```

Or manually:
```batch
# Configure
cmake -B build-msvc -G "Visual Studio 17 2022" -DCMAKE_TOOLCHAIN_FILE=E:/vcpkg/vcpkg/scripts/buildsystems/vcpkg.cmake

# Build
cmake --build build-msvc --config Release
```

### Windows (CLion)

1. Open project in CLion
2. Go to **Settings → Build, Execution, Deployment → Toolchains**
3. Select **Visual Studio 2022** toolchain
4. In CMake settings, choose preset: `windows-msvc-Release`
5. Build & Run (Shift+F10)

### Linux

```bash
# Install dependencies
sudo apt install vulkan-sdk libglfw3-dev

# Configure and build with preset
cmake --preset linux-gcc
cmake --build --preset linux-gcc
```

## Running

```batch
# Windows
cmake-build-debug-visual-studio\Debug\plasma_vk.exe

# Linux
./build/plasma_vk
```

Expected output:
```
Initialized 1000000 particles (30.5 MB total)
[Milestone 2] Mesh shaders available! Building mesh shader pipeline...
[Milestone 2] Mesh shader pipeline created successfully!
[Volumetric] Raymarching pipeline created successfully!
[Milestone 2] FPS: 145 | Pipeline: Mesh Shaders | Particles: 1000000
```

## Project Structure

```
plasma_vk/
├── src/
│   ├── main.cpp                    # Main application & Vulkan setup
│   ├── volk_impl.cpp              # Volk meta-loader implementation
│   └── vma_impl.cpp               # VMA memory allocator implementation
├── shaders/
│   ├── particles.comp.glsl        # Compute: particle physics simulation
│   ├── particles_billboard.mesh   # Mesh: GPU-driven quad generation
│   ├── particles_billboard.vert   # Vertex: fallback instanced rendering
│   ├── particles_billboard.frag   # Fragment: soft particle sprites
│   ├── volume_raymarch.frag       # Fragment: volumetric plasma effects
│   └── fullscreen.vert            # Vertex: fullscreen triangle
├── markdown/                       # Documentation & development notes
├── CMakeLists.txt                 # Build configuration
├── CMakePresets.json              # Build presets for Windows/Linux
└── vcpkg.json                     # Dependencies manifest

## Architecture & Milestones

### Completed Milestones

**Milestone 0: Modern Vulkan Foundation** ✅
- Timeline semaphores for GPU synchronization
- VkSubmitInfo2 with sync2 APIs
- Dynamic rendering (no render passes)
- Cross-platform build system

**Milestone 1: Production-Grade Compute** ✅
- Scaled from 50k to 1M particles
- VMA persistent-mapped buffers
- Descriptor indexing for bindless resources
- Ada Lovelace optimization (256 workgroup size)

**Milestone 2: Mesh Shader Pipeline** ✅
- Pure GPU geometry generation
- No vertex buffer overhead
- 31,250 workgroups for 1M particles
- Optimal for high particle counts

### Shader Pipeline Flow

```
[Compute Stage]
particles.comp.glsl
    ↓ Updates positions/velocities
    
[Geometry Stage]
particles_billboard.mesh
    ↓ Generates billboard quads on GPU
    
[Fragment Stage]
particles_billboard.frag + volume_raymarch.frag
    ↓ Renders particles + volumetric atmosphere
    
[Present]
```

## Performance Metrics

### RTX 4060 Ti (16GB) @ 1440p
- **Particles**: 1,000,000
- **FPS**: 145+ (Release build)
- **Memory**: 30.5 MB particle data
- **Workgroups**: 31,250 (32 particles each)
- **Billboard size**: 0.01-0.003 units

### Optimization Settings
- Workgroup size: 32 (Ada Lovelace optimal)
- VMA: Persistent mapped buffers
- Synchronization: Timeline semaphores
- Rendering: Dynamic rendering, no depth buffer

## Known Issues & Solutions

1. **Large single particle instead of many**
   - Ensure mesh shader dispatch is correct (31,250 workgroups)
   - Check particle size in mesh shader (0.003-0.01)

2. **Grey/washed out volumetric rendering**
   - Adjust density multiplier in volume parameters
   - Check fragment shader stage flags include VK_SHADER_STAGE_FRAGMENT_BIT

3. **WSL2 build issues**
   - Use Visual Studio 2022 toolchain, not WSL's GCC
   - Ensure VS Developer environment is loaded

## Future Roadmap

- **Milestone 3**: Weighted Blended OIT transparency
- **Milestone 4**: Enhanced volumetric rendering with 3D textures
- **Milestone 5**: Nsight Graphics integration & profiling
- **Milestone 6**: ImGui controls for runtime parameters
- **Milestone 7**: Multi-GPU scaling

## Contributing

Contributions welcome! Please ensure:
- Maintain 120+ FPS performance target at 1M particles
- Test with both Debug and Release builds
- Verify on Windows and Linux if possible
- Update documentation for new features

## Acknowledgments

- Ben's roadmap for modern Vulkan development patterns
- Vulkan community for mesh shader examples
- NVIDIA for Ada Lovelace architecture documentation

## License

MIT License (or your preferred license)