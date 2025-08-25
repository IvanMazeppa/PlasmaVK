# Cross-Platform Build Guide

## Overview

This project now supports building on both **Windows (MSVC)** and **Linux/WSL (GCC)** with proper platform guards and CMake presets.

## Platform Guards Added ✅

### Source Code (`src/main.cpp`)
```cpp
// Platform-specific includes (Windows vs Linux/WSL compatibility)
#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
#endif

#define VK_NO_PROTOTYPES
#include <volk.h>
```

### CMake Configuration (`CMakeLists.txt`)
```cmake
# Platform-specific compile definitions
if(WIN32)
    target_compile_definitions(plasma_vk PRIVATE
            VK_USE_PLATFORM_WIN32_KHR
            NOMINMAX
    )
elseif(UNIX AND NOT APPLE)
    target_compile_definitions(plasma_vk PRIVATE
            VK_USE_PLATFORM_XCB_KHR  # or VK_USE_PLATFORM_WAYLAND_KHR
    )
endif()
```

## Build Methods

### Method 1: CLion with CMake Presets (Recommended)

**Setup:**
1. Open project in CLion
2. CLion will auto-detect `CMakePresets.json`
3. Select profile:
   - **Windows:** `windows-msvc` (uses Visual Studio 2022 + vcpkg)
   - **Linux/WSL:** `linux-gcc` (uses system GCC)

**Build:**
- Debug: `Ctrl+F9` or select `windows-debug`/`linux-debug`
- Release: Select `windows-release`/`linux-release`

### Method 2: Command Line (Windows)

**Prerequisites:**
- Visual Studio 2022 with C++ workload
- vcpkg installed at `E:/vcpkg/vcpkg/`

**Build:**
```batch
# Open Visual Studio Developer Command Prompt
call "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" -arch=x64

# Configure and build
cmake --preset windows-msvc
cmake --build --preset windows-debug
```

### Method 3: Command Line (Linux/WSL)

**Prerequisites:**
```bash
# Install dependencies (Ubuntu/Debian)
sudo apt update
sudo apt install build-essential cmake ninja-build
sudo apt install libvulkan-dev vulkan-tools
sudo apt install libglfw3-dev libglm-dev
```

**Build:**
```bash
# Configure and build
cmake --preset linux-gcc
cmake --build --preset linux-debug
```

### Method 4: Manual CMake (Any Platform)

**Windows with vcpkg:**
```batch
cmake -S . -B build-manual ^
  -G "Ninja Multi-Config" ^
  -DCMAKE_TOOLCHAIN_FILE=E:\vcpkg\vcpkg\scripts\buildsystems\vcpkg.cmake ^
  -DVCPKG_TARGET_TRIPLET=x64-windows

cmake --build build-manual --config Debug
```

**Linux/WSL:**
```bash
cmake -S . -B build-manual -G "Ninja Multi-Config"
cmake --build build-manual --config Debug
```

## Platform Differences

### Windows Build
- **Compiler:** MSVC (cl.exe)
- **Dependencies:** vcpkg manifest mode
- **Vulkan WSI:** Win32 (VK_USE_PLATFORM_WIN32_KHR)
- **Headers:** Windows SDK + `windows.h`
- **Output:** `plasma_vk.exe`

### Linux Build  
- **Compiler:** GCC/Clang (g++/clang++)
- **Dependencies:** System packages (apt/yum/pacman)
- **Vulkan WSI:** XCB/Wayland (VK_USE_PLATFORM_XCB_KHR)
- **Headers:** System headers (no `windows.h`)
- **Output:** `plasma_vk`

## Troubleshooting

### Windows Issues

**"stddef.h not found" / "windows.h not found":**
- Ensure Visual Studio Developer environment is loaded
- Use `VsDevCmd.bat` before running CMake
- Check vcpkg toolchain path is correct

**vcpkg integration issues:**
- Verify `VCPKG_TARGET_TRIPLET=x64-windows`
- Check vcpkg is installed and up to date
- Run `vcpkg integrate install`

### Linux Issues

**Vulkan not found:**
```bash
# Install Vulkan SDK
sudo apt install vulkan-sdk
# or download from https://vulkan.lunarg.com/
```

**Missing dependencies:**
```bash
sudo apt install libglfw3-dev libglm-dev libvulkan-dev
```

## Performance Testing

### Windows (Primary Target)
- **GPU:** RTX 4060 Ti (Ada Lovelace)
- **Target:** 1440p, 1M particles, vsync-bound
- **Profiling:** Nsight Graphics

### Linux (Development)
- **GPU:** Same hardware, Mesa/AMDGPU drivers
- **Target:** Functional testing, validation layers
- **Profiling:** RenderDoc

## CMake Presets Reference

```json
{
    "configurePresets": [
        "windows-msvc",  // Windows + MSVC + vcpkg
        "linux-gcc"     // Linux + GCC + system deps  
    ],
    "buildPresets": [
        "windows-debug", "windows-release",
        "linux-debug",   "linux-release"
    ]
}
```

## Next Steps

1. **Test Windows build** with CLion + Visual Studio 2022 toolchain
2. **Test Linux build** in WSL with GCC
3. **Performance test** 1M particles on Windows
4. **Validate cross-platform** shader compilation
5. **Proceed to Milestone 2** (Mesh shaders)

---

**Status:** Cross-platform build system configured and ready for testing.