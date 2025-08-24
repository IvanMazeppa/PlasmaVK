# FILE: 08_TASKS_FOR_CLAUDE.md
You are Claude Opus 4.1. The date is 24/08/2025. Do not rely on older training assumptions when docs disagree; use the references.

Start here (strict order):
1) Ensure CMake profile or Preset passes the vcpkg toolchain; reload; verify configure log shows non-empty CMAKE_TOOLCHAIN_FILE & triplet.  [vcpkg ref]
2) Build the `shaders` target; confirm .spv files exist and are non-zero in the build dir; make the Run Config auto-build shaders before launch.  [FindVulkan/CLion refs]
3) At runtime, print absolute paths + sizes for all shader modules. If size == 0 or fopen fails → exit with a friendly error.
4) Force premultiplied alpha blending in the pipeline; verify FS writes premultiplied colour (`outColor.rgb *= outColor.a`).  [blend refs]
5) Turn OFF depth; check particles; then wire a proper depth image + barrier to `DEPTH_ATTACHMENT_OPTIMAL` before draw, back after (if needed).  [dynamic rendering/layout refs]
6) Add explicit image layout transitions for the swapchain every frame: acquire→`COLOR_ATTACHMENT_OPTIMAL`, after draw→`PRESENT_SRC_KHR`.  [layout refs]
7) Rework present semaphores to per-image (index by `acquiredImageIndex`) or use maintenance1 with fence per SDK guidance.  [semaphore ref]

Only when the above is green:
8) Reintroduce compute SSBO update pass + appropriate pipeline barriers.
9) Add ImGui controls; plumb a few parameters into push constants.
10) Add a low-cost bloom pass (2-pass separable blur) and a toggle.

References (authoritative)
- CMake `FindVulkan` (Vulkan::glslc, glslangValidator) — compile shaders through imported tools.  [ref1] [ref2] [ref3]
- vcpkg CMake toolchain usage — set CMAKE_TOOLCHAIN_FILE; CMake evaluates the toolchain to wire deps.  [ref4]
- CLion Presets/Profiles — how to persist the profile/preset config.  [ref5] [ref6]
- Vulkan dynamic rendering and layout transitions — transitions are **not** implicit.  [ref7] [ref8] [ref9]
- Swapchain semaphore reuse best-practice — per-image or maintenance1.  [ref10] [ref11]
- Premultiplied alpha blending rationale — use ONE, ONE_MINUS_SRC_ALPHA.  [ref12] [ref13]
- VMA quick start + single-TU implementation pattern.  [ref14] [ref15] [ref16]
