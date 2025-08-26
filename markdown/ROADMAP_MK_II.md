Ben, love this pivot. Let’s build your **accretion-disk renderer** in tight, rewarding steps—each milestone gives you a visible upgrade you can enjoy while we climb to “cinematic plasma”. I’ll keep everything **Claude-ready**: short, punchy prompts that you can paste into Claude Opus 4.1, plus the why/what to check.

---

# Roadmap (6 milestones → pretty pictures fast)

## M0 – Baseline sanity (1–2 sessions)

**Goal:** lock in the stable core so later wins don’t wobble.
**What you’ll see:** your current particles draw; no more “vertical strand”; camera orbit/pan/zoom feels right.

### Paste to Claude (M0)

```
Context: PlasmaVK Vulkan 1.4 project. Keep existing descriptor set 0:
- binding0 = positions SSBO (vec4), binding1 = velocities SSBO (vec4)
- stageFlags include COMPUTE|VERTEX|MESH|FRAGMENT.

Tasks:
1) Camera controls: orbit (RMB drag yaw/pitch), pan (MMB drag), zoom (wheel). Compute view, proj, viewProj per-frame. Push to particle render path (VS and mesh shader) via push constants: { mat4 viewProj, vec4 camRight, vec4 camUp, float pointSize }.

2) Billboard in VS: compute worldPos = pos[id].xyz; corner = {±1,±1}; worldCorner = worldPos + camRight*corner.x*pointSize + camUp*corner.y*pointSize; gl_Position = viewProj*vec4(worldCorner,1).

3) Dynamic state: all graphics pipelines use dynamic viewport+scissor. After binding EACH pipeline (volume, wireframe, particles) call vkCmdSetViewport/Scissor with full framebuffer.

4) Barrier fix after compute: srcStage=COMPUTE, srcAccess=SHADER_WRITE, dstStage=VERTEX|MESH|FRAGMENT, dstAccess=SHADER_READ (vkCmdPipelineBarrier2).

5) Debug labels: name pipelines/buffers via vkSetDebugUtilsObjectNameEXT. Add vkCmdBegin/EndDebugUtilsLabel around each pass.
```

**Quick checks**

* Orbit/pan/zoom works.
* No validation errors.
* No skinny vertical strip (scissor fixed).

---

## M1 – Disc as a 3D field (ρ, T) from particles (instant “nebula” look)

**Goal:** create 3D **density ρ** and **temperature T** volumes your ray marcher can sample.
**What you’ll see:** a glowing fog that matches your particle cloud (already pretty).

### Paste to Claude (M1)

```
Add volume resources:
- 3D textures: R16F density (rhoTex), R16F temperature (tempTex), size 256^3, clamp, linear.
- SSBO occupancy bitmask for bricking: bricks=64^3/8 bytes.

Compute pass "splat_particles.comp":
- For each particle, map worldPos to [0,1]^3 tex coords, then to voxel.
- Tile into 8x8x8 blocks in shared memory: accumulate density; atomicAdd to global after tile reduce.
- Temperature: initialize as T0*(r/r0)^(-3/4) (use radius from center in world), atomicAdd similarly.

Blur:
- Three-pass separable blur on rhoTex (compute): X, Y, Z with small kernel (e.g., [1,2,1]).
- Optionally blur tempTex lightly.

Occupancy:
- Build 64^3 brick mask: set bit if max rho in brick > threshold.

Descriptors:
- Bind rhoTex/tempTex as sampledImage3D in fragment.
- Keep existing SSBOs and add occupancy SSBO.
- Barrier: compute → fragment (SHADER_WRITE → SAMPLED_READ).
```

**UI knobs (add to a simple ImGui pane)**

* Voxel size (resolution dropdown: 128³/256³).
* Splat radius / blur strength.
* Density threshold for occupancy.
* Disk inner/outer radius (for temp init).

**Quick checks**

* Slice debug view: show a Z slice of ρ and T (just for dev).
* CPU prints: % occupied bricks.

---

## M2 – Proper emission + absorption raymarch (beautiful & stable)

**Goal:** replace the toy marcher with front-to-back **emission/absorption** integration.
**What you’ll see:** depth, self-attenuation, natural glow (already “space-screenshot” quality).

### Paste to Claude (M2)

```
Fragment raymarch (volume_raymarch.frag):
Uniforms:
- sampler3D rhoTex, tempTex
- push: invViewProj (mat4), cameraPos (vec3), stepBase, maxSteps, kappa, exposure

Per-pixel:
1) Reconstruct world ray from invViewProj.
2) Intersect ray with volume AABB; t=entry..exit.
3) March front-to-back with trapezoid or midpoint integration:
   Tr = 1; L = vec3(0)
   for i in 0..maxSteps and t<exit and Tr>1e-3:
     P = camPos + t*dir
     rho = sample(rhoTex,P); T = sample(tempTex,P)
     sigma_t = kappa * rho
     j = emission_rgb(rho,T)    // start with blackbody LUT (1D texture)
     ds = adaptiveStep(P, dir, stepBase) // constant for now; adaptive in M3
     L += Tr * j * ds
     Tr *= exp(-sigma_t * ds)
     t += ds
4) Blue-noise jitter t start per-pixel; tone-map (ACES or Reinhard) to HDR target.
```

**UI knobs**

* stepBase, maxSteps, kappa, exposure.
* Blackbody on/off; temp scale.

**Quick checks**

* Turn density to zero: you see nothing. Increase: smooth brightening.
* Increase kappa: stronger self-shadowing.

---

## M3 – Empty-space skipping + adaptive steps (big perf win)

**Goal:** go faster for higher quality.
**What you’ll see:** same image, more FPS or more steps without hurting FPS.

### Paste to Claude (M3)

```
Skipping:
- In compute, fill occupancy bitmask per 64^3 brick (set if any rho > threshold).
- In fragment, advance t to next non-empty brick: compute brick index from P; if empty, t = nextBrickBoundary(t, dir).

Adaptive step:
- ds = mix(stepMin, stepMax, smoothstep(0,thresh, 1 - normalizedGradient(rho,T)))
- Or: smaller ds when |∇rho| large (sample 6 neighbors).

Subgroup early-exit:
- Use subgroup ballot to break loop when all lanes reached exit or Tr<epsilon.
```

**UI knobs**

* Occupancy threshold.
* stepMin/stepMax.

**Quick checks**

* On a sparse scene, step count distribution drops sharply.
* Visual equivalence with/without skipping at same quality.

---

## M4 – Accretion-disk physics paint (it looks like a black-hole disk)

**Goal:** shape ρ and T into a **thin Keplerian disk** with believable colors and relativistic cues (artistically plausible, not GR-exact).
**What you’ll see:** a tilted, glowing disc with a bright inner rim, bluish hot parts, reddish outer, asymmetry from Doppler beaming.

### Paste to Claude (M4)

```
Disk generator compute "build_disk_fields.comp":
- Parameters (push): BH_mass (in arbitrary units), r_in (ISCO-ish), r_out, heightScale, tilt (Euler), emissivity_q, temp0, temp_pow, beta_scale.
- For each voxel center P:
  1) Transform P by tilt rotation to disk frame (x,y in plane, z vertical).
  2) Radial r = length(x,y). If r<r_in or r>r_out → rho=0.
  3) Vertical profile: rho = rho0 * exp(-(z^2)/(2*H(r)^2)), with H(r)=heightScale*r.
  4) Emissivity: rho *= (r/r_in)^(-emissivity_q).
  5) Temperature: T = temp0 * (r/r_in)^(temp_pow)  // e.g., -3/4 for thin disk.
  6) Velocity (Keplerian): phi = atan2(y,x); v_phi = beta_scale * sqrt(r_in/r); // beta in [0,~0.5]
     Store direction in a 3D texture velTex or compute on the fly.

Relativistic cues in fragment:
- Ray dir vs disk velocity: cosAlpha = dot(normalize(vel), normalize(dir_local));
- beta = length(vel); gamma = 1/sqrt(1-beta^2);
- Doppler factor D = 1 / (gamma * (1 - beta * cosAlpha));
- Gravitational redshift approx: g_grav = sqrt(1 - rs/max(r, rs*1.05))  // rs ~ 2GM/c^2, scaled
- Intensity boost: j *= pow(D,3) * g_grav;  // spectral shift optional: sample LUT at T' = T * D * g_grav.

Note: Keep it "look good" over exact; parameters exposed to UI.
```

**UI knobs (ImGui “Disk” panel)**

* Tilt (pitch/yaw), inner/outer radius, thickness scale.
* Emissivity falloff q, temperature exponent, temp0.
* Velocity scale (beta\_scale).
* Enable Doppler, enable grav redshift.

**Quick checks**

* Tilt changes ellipse shape.
* Increasing beta\_scale brightens approaching side, dims receding side.
* Moving r\_in outward creates a darker hole.

---

## M5 – Color, post, and polish (cinematic)

**Goal:** color science + post make it “wow”.
**What you’ll see:** richer hues, bloom around hot rim, clean highlights without banding.

### Paste to Claude (M5)

```
Color:
- Implement blackbody LUT (1D texture from 1000K..20000K, D65, sRGB).
- Optional: add 6–12 emission lines (Hα, OIII, He, Ne/Ar). Mix with blackbody via weights(T).

Post:
- Render to RGBA16F.
- Tone-map: ACES (Narkowicz) or Hable; exposure from UI.
- Bloom: 4-pass Kawase with small radius; add to scene.
- Subtle film grain (blue-noise) at very low amplitude.

Performance:
- Use FP16 sampling for 3D textures where possible; keep accumulators FP32.
- Keep brick skipping enabled; profile step count and occupancy.
```

**UI knobs**

* Exposure, bloom strength, bloom threshold.
* Color mode (blackbody / blackbody+lines), color temperature scale.

**Quick checks**

* No banding (thanks to jitter + HDR + bloom).
* Bloom only around bright rim, not washing midtones.

---

## M6 – Optional: single-scatter shadowing from a central corona

**Goal:** an easy “wow” layer with controllable cost.
**What you’ll see:** the disk self-occludes from a light above the black hole, adding depth.

### Paste to Claude (M6)

```
Central light at position L:
- During main march, for each P sample:
  - Cast short secondary ray to L with 8–16 coarse steps:
    TL = exp(-∫ kappa * rho ds_L)  // reuse rhoTex, larger ds.
  - Modulate emission: j *= mix(1.0, TL, scatterWeight).
UI: light height, scatterWeight, shadowSteps.
```

**Quick checks**

* Lift lamp height → softer shadowing; lower → stronger occlusion.
* scatterWeight = 0 restores M5 look.

---

# Global advice (UI, behavior, colors, lighting)

**UI structure (3 tabs)**

* **Camera:** orbit speed, pan speed, zoom, reset view.
* **Disk:** tilt (two sliders), r\_in/r\_out, thickness, temp/exponent, emissivity q, velocity scale. Preset dropdowns (e.g., “Thin blue disk”, “Hot inner ring”).
* **Render:** stepBase, maxSteps, kappa, occupancy threshold, spectral mode, exposure, bloom, debug toggles (show slice, show bricks, show step heatmap).

**Particle behavior → volume**

* Keep particles for “source of truth” and interactivity (emitters). Splat→blur→advect volume each frame. You can also directly build parametric disk fields (M4) without particles for speed, then sprinkle particles for sparkles.

**Color**

* Start with blackbody LUT; it’s physically plausible and cheap. Then mix in a few emission lines to taste. Keep ACES tone mapping—instant cinematic look.

**Lighting**

* Disk is **emissive**; scattering is optional. If you add a central corona or ring light, keep shadow steps coarse and amortized.

**Performance hygiene**

* 256³ first; go 384³ only with brick skipping.
* Cap `maxSteps`, then adapt.
* Group-friendly loops; subgroup early exit.
* FP16 3D textures, FP32 accumulation.

**Debugging**

* RenderDoc: verify viewport/scissor per pipeline; inspect step counts, brick skipping.
* Validation: GPU-assisted + best-practices on in debug builds.
* Print pipeline layout pointers on create/bind (catches wrong layouts fast).

---

## “Drop-in” Claude prompt to start the whole plan

Use this when you want Claude to own the scaffolding and keep diffs minimal:

```
You are modifying a Vulkan 1.4 project (PlasmaVK). Constraints:
- Keep descriptor set 0 as is: binding 0 = positions SSBO (vec4), binding 1 = velocities SSBO (vec4).
- Add new descriptors only as needed (sampled 3D textures rhoTex/tempTex, occupancy SSBO).
- Use dynamic rendering; all graphics pipelines must enable dynamic viewport+scissor. After binding any graphics pipeline, call vkCmdSetViewport/Scissor.
- After compute that writes volume or particles, insert vkCmdPipelineBarrier2 with srcStage=COMPUTE, srcAccess=SHADER_WRITE, dstStage=VERTEX|MESH|FRAGMENT, dstAccess=SHADER_READ.

Deliverables in this order (each as a small PR):
M0) Camera controls + billboard-in-VS + dynamic state fix + barrier fix.
M1) 3D rho/temp textures (256^3), splat_particles.comp, 3-pass separable blur, occupancy mask build, descriptors and barriers.
M2) Replace fragment raymarch with emission+absorption integrator (trapezoid, jitter, early exit), blackbody LUT.
M3) Brick skipping and adaptive step; subgroup early-exit.
M4) Disk generator compute: thin Keplerian disk fields (rho/T) with tilt, r_in/r_out, thickness, emissivity falloff, temperature exponent; Doppler/gravity cues in fragment via D^3 and g_grav factors.
M5) HDR (RGBA16F), ACES tone map, 4-pass Kawase bloom, optional film grain. UI for all key params (ImGui).

For each milestone:
- Update CMake/shader packaging.
- Provide exact descriptor changes and push constant structs.
- Keep changes minimal; no refactors beyond what’s necessary.
- Include a simple debug overlay: FPS, avg steps per pixel, occupied brick %, exposure.

Return diffs and short rationale. 
```

---

Ben, this will get you from *“ugh accretion disks are hard”* to *“whoa, my disk has tilt, Doppler asymmetry, a hot rim, bloom, and it runs smooth”*—with satisfying visuals after **each** milestone. If you want, I can turn M0–M2 into concrete code blocks against your repo next.
