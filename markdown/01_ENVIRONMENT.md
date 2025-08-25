# FILE: 01_ENVIRONMENT.md
CLion 2025.2 Profiles (per project/copy)
- Toolchain: Visual Studio 2022 (amd64), Generator: Ninja
- CMake options (per profile):
  -DCMAKE_TOOLCHAIN_FILE=E:/vcpkg/vcpkg/scripts/buildsystems/vcpkg.cmake
  -DVCPKG_TARGET_TRIPLET=x64-windows
- Use a unique build dir per branch/copy (e.g., cmake-build-debug-visual-studio-claude)

CMake Presets (portable/repeatable)
- Add to repo root (CLion auto-detects):
  {
    "version": 6,
    "configurePresets": [{
      "name": "msvc-vcpkg-debug",
      "generator": "Ninja",
      "binaryDir": "${sourceDir}/cmake-build-debug",
      "cacheVariables": {
        "CMAKE_BUILD_TYPE": "Debug",
        "CMAKE_TOOLCHAIN_FILE": "E:/vcpkg/vcpkg/scripts/buildsystems/vcpkg.cmake",
        "VCPKG_TARGET_TRIPLET": "x64-windows"
      }
    }]
  }
- CLion docs on Presets confirm this exact workflow. (See CLion Presets docs.)  [ref]

vcpkg integration (deterministic)
- vcpkg.json manifest at repo root should list the packages above.
- The toolchain is activated purely by setting CMAKE_TOOLCHAIN_FILE; that’s the Microsoft-documented method.  [ref]

Vulkan tools
- Vulkan SDK 1.4.321.1 installed; “Found Vulkan: … glslc glslangValidator” shows in configure logs when set up correctly.
- CMake’s FindVulkan provides imported tools targets `Vulkan::glslc` & `Vulkan::glslangValidator`. Use them.  [ref]

References:
- vcpkg CMake toolchain guidance (Microsoft).  [ref]
- CLion CMake Presets and Profiles.  [ref1] [ref2]
- CMake FindVulkan (Vulkan::glslc & friends).  [ref3] [ref4] [ref5]
