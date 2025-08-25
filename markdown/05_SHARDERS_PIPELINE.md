# FILE: 05_SHADERS_PIPELINE.md
Shader expectations (Phase 1)
- Compute: updates particle positions (SSBO).
- VS (billboard): expands a camera-facing quad per particle.
- FS: writes premultiplied colour (alpha-weighted colour) and soft edge via `alpha = 1 - smoothstep(inner, outer, r)`.

Common pitfalls (we’ve hit these)
- Missing SPIR-V (wrong working dir) ⇒ nothing renders; log sizes and paths.
- Reversed smoothstep edges ⇒ alpha ~ 0 on some drivers ⇒ invisible quads.
- Depth test on + no depth write/clear ⇒ particles culled; disable depth for a sanity pass.
- Descriptor set/bind group size mismatch ⇒ pipeline won’t draw; check binding counts and minBindingSize (esp. std140 vs std430).
- Transitions with dynamic rendering missing ⇒ validation errors; particles “draw” but you end in undefined present layout.

Minimal VS/FS contract
- VS consumes instance index to read SSBO position; outputs UV for quad.
- FS writes premultiplied colour; blend state as noted.

