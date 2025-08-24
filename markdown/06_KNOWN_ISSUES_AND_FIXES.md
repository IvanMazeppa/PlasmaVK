# FILE: 06_KNOWN_ISSUES_AND_FIXES.md
Symptom: Window shows colour, no particles
1) SPIR-V not found or zero-length
   - Verify build dir has `/shaders/*.spv`.
   - Ensure Run Config **Working directory** = your build dir.
   - Add “Before launch → CMake Target → shaders”.

2) Alpha output fully transparent
   - Fix FS to premultiplied output and correct smoothstep order.

3) Depth culling
   - Temporarily disable depth test; if particles appear, wire depth image & transitions correctly before re-enabling.

4) Dynamic rendering + present layout
   - Add explicit barriers: acquired → `COLOR_ATTACHMENT_OPTIMAL` before draw; → `PRESENT_SRC_KHR` before present.

5) Semaphore reuse validation
   - Move to per-swapchain-image present semaphores or the maintenance1 fence path.

6) vcpkg not found in a clone
   - Ensure profile has:
     -DCMAKE_TOOLCHAIN_FILE=E:/vcpkg/vcpkg/scripts/buildsystems/vcpkg.cmake
     -DVCPKG_TARGET_TRIPLET=x64-windows
   - Reset cache & reload.

