# FILE: 07_INCREMENTAL_PLAN.md
Phase 1 — Make particles boringly reliable (today → next few sessions)
[ ] Lock CMake shaders target; auto-build before run; log SPIR-V sizes at startup.  [ref]
[ ] Confirm premultiplied blending factors in pipeline state.  [ref]
[ ] Disable depth, verify particles visible; then add depth image + transitions.
[ ] Adopt per-image semaphores; re-test with validation (no warnings).  [ref]
[ ] Introduce compute pass (SSBO) with proper barriers: COMPUTE → VERTEX.
[ ] Add minimal ImGui controls: particle count, point size, hue speed.

Phase 2 — Juice it
[ ] Simple bloom (separable blur) to start; toggle in UI.
[ ] Temporal trails buffer (low-res) blended into main.
[ ] Volumetric raymarch pass behind particles; UI for density, HG g, blackbody temp & exposure; tone mapping pass.
[ ] Camera orbit/pan/zoom; record to image sequence; project “presets” for reproducible renders.

Perf targets on RTX 4060 Ti (1440p)
- 500k particles, no bloom/volume: 120 FPS.
- With bloom low quality: 90+ FPS.
- With volume low step count: tune for 60+ FPS.

