

# Accretion-Disk Renderer — Final Roadmap (Hybrid + RTX)

## M0 — Stable Core (you’re basically here)

**Goal:** solid camera, clean state, correct barriers.
**Result:** smooth orbit/pan/zoom, particles draw correctly, no “vertical strip”.

**Paste to Claude / GPT-5**

```
Context: Vulkan 1.4 app with particle SSBOs and a volume pass.
Tasks:
1) Camera: implement orbit (RMB), pan (MMB), zoom (wheel). Compute view, proj, viewProj.
2) Billboard VS/mesh: use world-space particle pos; make quads face camera via camRight/camUp; multiply by viewProj.
3) Dynamic state: ensure all graphics pipelines enable dynamic viewport+scissor; after binding ANY pipeline, call vkCmdSetViewport/Scissor to full framebuffer.
4) Sync: after compute that writes SSBOs/volumes, insert vkCmdPipelineBarrier2:
   - srcStage=COMPUTE, srcAccess=SHADER_WRITE
   - dstStage=VERTEX|MESH|FRAGMENT, dstAccess=SHADER_READ.
5) Debug: name objects with vkSetDebugUtilsObjectNameEXT; add debug labels around passes.
```

---

## M1 — 3D Fields From Particles (ρ, T) → instant “nebula”

**Goal:** create **density ρ** and **temperature T** 3D textures from your particles.
**Result:** a coherent glowing fog that matches your cloud; this is the source for volume rendering.

**Paste to Claude / GPT-5**

```
Add resources:
- 3D textures: rhoTex (R16F), tempTex (R16F). Start at 256³. clamp, linear.
- SSBO brickOccupancy: 1 bit per 64³ brick (or your chosen brick size).

Compute "splat":
- Map each particle world pos to [0,1]³; compute voxel index.
- Use 8³ or 16³ shared-memory tiles: accumulate to LDS, then atomicAdd to global rho.
- Initialize temperature by analytic profile (e.g., thin-disk-ish: T(r) ~ r^(-3/4) or constant for now).

Compute "blur":
- Separable Gaussian/box blur on rho (X/Y/Z passes). Optional light blur on temp.

Compute "occupancy":
- For each brick, set bit if max rho > threshold.

Descriptors:
- Bind rhoTex/tempTex as sampled image3D in the fragment (volume) pass.
- Add brickOccupancy SSBO.
- Barrier: compute → fragment (SHADER_WRITE→SAMPLED_READ).
```

**UI knobs:** resolution (128³/256³), splat radius, blur strength, occupancy threshold.

---

## M2 — Proper Emission + Absorption Raymarch

**Goal:** front-to-back integration of **emission with absorption**.
**Result:** depth, self-attenuation, stable filmic glow (first “wow”).

**Paste to Claude / GPT-5**

```
Fragment volume integrator:
Uniforms/push: invViewProj, cameraPos, stepBase, maxSteps, kappa, exposure.
1) Reconstruct world ray; intersect with volume AABB.
2) March with trapezoid/midpoint:
   L = vec3(0); Tr = 1;
   for i=0..maxSteps and t<exit and Tr>1e-3:
     P = camPos + t*dir
     rho = sample(rhoTex,P); T = sample(tempTex,P)
     sigma_t = kappa * rho
     j = emission_rgb(rho,T)  // start with blackbody 1D LUT
     ds = stepBase            // adaptive later
     L += Tr * j * ds
     Tr *= exp(-sigma_t * ds)
     t += ds
3) Blue-noise jitter of the first sample to kill banding.
4) Output HDR; tone-map (ACES/Hable) later.
```

**UI knobs:** stepBase, maxSteps, kappa, exposure, blackbody on/off.

---

## M3 — Empty-Space Skipping + Adaptive Steps (perf)

**Goal:** get speed for quality.
**Result:** same look, more FPS / more steps for the same cost.

**Paste to Claude / GPT-5**

```
Empty-space skipping:
- Use brickOccupancy SSBO; compute current brick from P.
- If empty, advance t to next brick boundary along dir.

Adaptive step:
- Smaller ds when |∇rho| is large (sample 6 neighbors).
- Larger ds in empty/flat regions.

Wave-friendly control:
- Fixed maxSteps upper bound; subgroup ballots to early-exit when all lanes finished.
```

**UI knobs:** stepMin/stepMax, occupancy threshold.

---

## M4 — Accretion-Disk Field Generator + Relativistic Cues

**Goal:** parametric **thin disk** (tilt, inner/outer radius, thickness, emissivity and temperature falloff) with **Doppler/gravity** appearance.
**Result:** a tilted, bright inner rim, approaching/receding asymmetry—very “BH accretion” feel.

**Paste to Claude / GPT-5**

```
Compute "build_disk_fields":
Inputs (push/uniform): tilt angles, r_in, r_out, heightScale, emissivity_q, temp0, temp_pow, beta_scale.
For each voxel center P:
  - Rotate to disk frame; r = length(x,y); z = vertical.
  - If r<r_in or r>r_out -> rho=0 else:
      rho = rho0 * exp(-z²/(2*H(r)²)) * (r/r_in)^(-emissivity_q) where H(r)=heightScale*r
      T   = temp0 * (r/r_in)^(temp_pow)
  - Optionally store Keplerian velocity dir for Doppler cue.

In fragment during march:
  - Compute Doppler factor D = 1 / (gamma * (1 - beta * cosAlpha)), beta from velocity scale; cosAlpha from dir·vel.
  - Simple gravitational redshift: g ≈ sqrt(1 - rs/max(r, rs*1.05)).
  - Modulate emission: j *= pow(D,3) * g; shift temperature by D*g if using spectral LUT.
```

**UI knobs:** tilt, r\_in/r\_out, thickness, emissivity q, temp exponent, velocity scale, toggles for Doppler/redshift.

---

## M5 — Color Science + Post (filmic)

**Goal:** filmic color and bloom.
**Result:** crisp rim, soft glow, no banding.

**Paste to Claude / GPT-5**

```
- Switch color target to RGBA16F.
- Blackbody LUT (1000K..20000K) + optional 6–12 line spectrum mix (Hα, OIII, He/Ne).
- ACES or Hable tone map; exposure from UI.
- 4-pass Kawase bloom; small film grain (blue-noise).
- Keep accumulators in FP32; sample volumes in FP16 where safe.
```

**UI knobs:** exposure, bloom strength/threshold, color mode.

---

## M6 — RTX: Ray **Queries** for Soft Shadows & Occlusion (hybrid)

**Why this first:** ray queries slot neatly into your fragment march, with minimal plumbing; great “RTX payoff” without rewriting everything.

**Goal:** cast **shadow rays** from sample points toward a **central corona light** and/or other geometry; occlude emission realistically.
**Result:** dramatic depth and self-occlusion with controllable cost.

**Paste to Claude / GPT-5**

```
Enable VK_KHR_acceleration_structure + VK_KHR_ray_query.
Build BLAS/TLAS:
- Simple meshes: black-hole horizon sphere, optional proxy for thin disk (ring/plane).
- Defer complex scene; just a few primitives for now.

In fragment volume march:
- For each step P, optionally cast 1 ray query toward light L:
   if (rayQueryAnyHit(TLAS, rayOrigin=P, rayDir=normalize(L-P), tMin=eps, tMax=dist(P,L))) {
       // hard shadow on geometry
       shadow = 0;
   } else {
       shadow = 1;
   }
- Mix into emission: j *= mix(1.0, shadow, scatterWeight)

Notes:
- Keep 0–2 rays per sample; consider casting 1 ray every N steps to amortize.
- Jitter ray origin along blue-noise to reduce structured noise.
- Profile: guard with a quality toggle.
```

**UI knobs:** shadow on/off, light height, scatter weight, rays per N steps.

---

## M7 — RTX: Dedicated **Ray Tracing Pipeline** (procedural shapes & lensing)

**Why:** when you want **analytic** black-hole & disk geometry, custom intersectors, or heavier lighting. Do this after you’re happy with M6.

**Goal:** add a full ray-tracing pipeline to render analytic geometry and lens background; compose with the volume.
**Result:** physically neat intersections, optional lensing effects.

**Paste to Claude / GPT-5**

```
Enable VK_KHR_ray_tracing_pipeline + VK_KHR_deferred_host_operations.
Create RT pipeline:
- rgen: per-pixel primary rays; query volume AABB for depth compositing with raster volume.
- rmiss: sample environment.
- rchit/rint: procedural intersection shaders for:
   - Event horizon sphere (analytic).
   - Thin disk plane with inner radius (ring); return hit distance and normal.

Composition:
- Option A: Ray trace to produce a G-buffer (depth/normal/color) for BH/disk; composite under/over the volume pass by depth.
- Option B: Use rgen to warp background based on simple GR deflection (Schwarzschild approx) near BH; then composite with volume.

Perf:
- Keep geometry minimal; denoise if you add multi-sampling.
- Share TLAS with M6; reuse transforms.
```

**UI knobs:** enable RT pipeline, lensing strength, environment brightness.

---

## M8 — Temporal & Perf polish

**Goal:** stabilize and squeeze perf.
**Result:** cleaner images at lower step counts.

**Paste to Claude / GPT-5**

```
- Temporal reprojection of volume color with neighborhood clamp.
- Step heatmap debug overlay (avg steps per pixel).
- Brick residency histogram; auto-tune occupancy threshold.
- FP16 path where safe; subgroup ops to compact active lanes.
- Optional NRD/ATrous denoiser if you add multi-ray lighting.
```

---

## UX / Visual Tips (keep this vibe throughout)

* **Tabs:** Camera | Disk | Render | RTX. Small tooltips on each slider.
* **Presets:** “Blue Thin Disk”, “Hot Inner Rim”, “Tilted Orange Disk”.
* **Reset** buttons for camera and disk.
* **Debug toggles:** show slice, show bricks, show step heatmap, show TLAS bounds.
* **Color:** start blackbody only; add line spectrum as a tasteful spice.
* **Lighting:** volume is emissive; RTX shadows are seasoning—keep rays per sample low.

---

## Definition of Done (per stage)

* **M1:** ρ/T grid updates each frame; slice viewer works.
* **M2:** front-to-back march, jittered start, HDR out; no banding.
* **M3:** brick skipping drops average step count; image unchanged.
* **M4:** disk parameters visibly change shape/color; Doppler side brighter.
* **M5:** ACES + bloom; no clipping, clean highlights.
* **M6:** toggling RTX shadows clearly adds occlusion; perf remains controllable.
* **M7:** RT pipeline composes analytic BH/disk with volume correctly by depth.

---

## One-shot “hand to Claude/GPT-5” bootstrap prompt

Use this when you want the assistant to start implementing from your current state:

```
You are extending a Vulkan 1.4 renderer with particles + a volume pass. Do not assume project file names—describe minimal, self-contained changes I can graft in. Keep descriptor set 0 for particle SSBOs; add new bindings only when required. Every step must include: (a) new resources, (b) shader changes, (c) host-side API calls, (d) barriers, (e) UI parameters, and (f) quick tests. Avoid refactors; small diffs only.

Implement milestones in order:
M1) 3D rho/temp textures (R16F, 256³), compute splat (tile+atomic reduce), 3-pass blur, brick occupancy SSBO, compute→fragment barrier.
M2) Fragment raymarch: emission+absorption (trapezoid, jitter, early exit), blackbody LUT, HDR out.
M3) Empty-space skipping via bricks + adaptive step, subgroup early-exit.
M4) Disk field generator compute (tilt, r_in/out, thickness, emissivity falloff, T exponent); in fragment, Doppler D^3 and simple gravitational redshift multipliers.
M5) ACES tone map, 4-pass Kawase bloom, exposure control. 
M6) Enable VK_KHR_acceleration_structure & VK_KHR_ray_query; build tiny TLAS (horizon sphere, optional ring). In fragment march, cast 0–2 shadow rays per N steps toward a corona light; modulate emission by shadow factor.
M7) Enable VK_KHR_ray_tracing_pipeline; add rgen/rmiss/rchit+rint for analytic sphere + ring. Render RT G-buffer and composite with volume by depth. Optional background lensing.

At each step, list exact descriptor additions, push-constant structs, pipeline state changes, and any required feature/extension enables. Provide code snippets for shaders and Vulkan calls (succinct), then a short validation checklist.
```

