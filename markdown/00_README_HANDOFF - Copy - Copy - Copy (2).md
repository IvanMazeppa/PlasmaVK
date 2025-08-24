# FILE: 00_README_HANDOFF.md
Title: PlasmaVK — Claude Hand-Off (date: 24/08/2025)

Goal (Phase 1)
- Stable Vulkan app that renders 0.5–1.0M particles via compute → SSBO → billboard draw.
- Premultiplied alpha blending, basic UI, and clean validation (no errors/warnings).
- Shaders compiled to SPIR-V automatically before each run.

Stretch (Phase 2)
- Volumetric / ray-marched glow (density, HG g, blackbody colour, tone map).
- Bloom, temporal trails, camera controls, keyframe/record (image seq), export presets.

Hardware & OS
- CPU: Ryzen 9 5950X
- GPU: NVIDIA RTX 4060 Ti
- RAM: 32 GB
- OS: Windows 11

Dev Stack (pinned)
- IDE: CLion 2025.2 (Visual Studio toolchain + Ninja)
- Vulkan SDK: 1.4.321.1 (glslc & validation present)
- Tooling: vcpkg triplet x64-windows; CMake presets/profiles

3rd-party libs (via vcpkg; installed and known good)
- glfw 3.4
- glm 1.0.1
- imgui 1.91.9
- vk-bootstrap 1.4.312
- volk 1.4.309.0
- shaderc 2025.2, glslang 15.1.0, SPIRV-Tools 1.4.309.0
- vulkan-headers 1.4.309.0
- VulkanMemoryAllocator (VMA) 3.3.0

Repo layout (key)
  /CMakeLists.txt
  /src/main.cpp               (Vulkan init, swapchain, dynamic rendering)
  /src/volk_impl.cpp          (#define VOLK_IMPLEMENTATION TU)
  /src/vma_impl.cpp           (#define VMA_IMPLEMENTATION TU, linked to vulkan-1)
  /shaders/*.glsl             (compute + billboard vs/fs)
  (build dir) cmake-build-*/shaders/*.spv  (runtime load location)

Current runtime status (today)
- Window renders a colour-changing background.
- Particles **sometimes missing** after cloning or profile changes: almost always due to SPIR-V not found/loaded, wrong working dir, or a blend/depth misconfig (see “Known Issues & Quick Fixes”).

High-level approach
- Keep Phase-1 scope minimal but bullet-proof. Lock down shader compile, SPIR-V loading, descriptor/pipeline creation, per-frame sync & transitions under dynamic rendering, and premultiplied blend. Only then layer features.

