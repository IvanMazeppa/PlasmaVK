# PlasmaVK — M1 Volume Compute Fix Pack (Claude‑ready)

Purpose: eliminate the VUIDs (07988 / push‑constant size / 08600), ship a stable “particles → 3D volume” path, and prepare for M2 ray‑march.

> Scope: **minimal diffs only**, no refactors. All snippets assume you patch them into your existing `main.cpp` and current shaders.

---

## 0) Descriptor Sets (lock these)

**set=0 (particles)**
- **b0**: `STORAGE_BUFFER` — positions SSBO (vec4)
- **b1**: `STORAGE_BUFFER` — velocities SSBO (vec4)
- `stageFlags`: `COMPUTE_BIT` (and `VERTEX_BIT|MESH_BIT_EXT` if reused by draw).

**set=1 (volume)**
- **b0**: `STORAGE_IMAGE` — `rhoImg` (3D, R16_SFLOAT)
- **b1**: `STORAGE_IMAGE` — `tempImg` (3D, R16_SFLOAT)
- **b2**: `STORAGE_BUFFER` — brick occupancy (u32 bitmask)
- `stageFlags`: `COMPUTE_BIT | FRAGMENT_BIT`

> Note: Storage images do **not** use samplers in descriptors. Image layout for compute = `GENERAL`.

---

## 1) Pipeline Layouts (exact arrays + push ranges)

Use **one layout per pipeline**, matching exactly what the shader statically uses:

```cpp
// sizes rounded up for safety across compilers
const VkPushConstantRange pcSplat  { VK_SHADER_STAGE_COMPUTE_BIT, 0, 80 }; // mat4 (64) + 4 scalars (16)
const VkPushConstantRange pcBlur   { VK_SHADER_STAGE_COMPUTE_BIT, 0, 16 }; // axis,kernel,strength (+pad)
const VkPushConstantRange pcOcc    { VK_SHADER_STAGE_COMPUTE_BIT, 0, 48 }; // ivec3 + ivec3 + float (+pad)

// SPLAT uses set=0 and set=1
VkDescriptorSetLayout splatSets[] = { set0Layout, volumeSetLayout };
VkPipelineLayoutCreateInfo pl{}; pl.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
pl.setLayoutCount = 2; pl.pSetLayouts = splatSets; pl.pushConstantRangeCount=1; pl.pPushConstantRanges=&pcSplat;
VK_CHECK(vkCreatePipelineLayout(dev,&pl,nullptr,&splatPL));

// BLUR uses only set=1  (layout has length=1 so you bind it as first set=0)
VkDescriptorSetLayout blurSets[] = { volumeSetLayout };
pl.setLayoutCount = 1; pl.pSetLayouts = blurSets; pl.pPushConstantRanges = &pcBlur;
VK_CHECK(vkCreatePipelineLayout(dev,&pl,nullptr,&blurPL));

// OCCUPANCY uses only set=1
pl.pPushConstantRanges = &pcOcc;
VK_CHECK(vkCreatePipelineLayout(dev,&pl,nullptr,&occupyPL));
```

Why this matters:
- Fixes **07988** at pipeline creation (shader resources exist in the declared set indices).
- Lets you bind exactly what’s needed → fixes **08600** at dispatch.

---

## 2) Bind sequences before dispatch

```cpp
// SPLAT: needs both sets (0 & 1)
vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, splatPipe);
VkDescriptorSet setsSplat[] = { set0DS, volumeDS };
vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, splatPL, 0, 2, setsSplat, 0, nullptr);
// push 80 bytes (worldToTex, temp0,tempPow,splatRadius,particleCount)
vkCmdPushConstants(cmd, splatPL, VK_SHADER_STAGE_COMPUTE_BIT, 0, 80, &pcSplatHost);
vkCmdDispatch(cmd, groupsX, 1, 1);

// BLUR: layout has only set=1 → bind it as firstSet=0
vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, blurPipe);
vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, blurPL, 0, 1, &volumeDS, 0, nullptr);
// 16‑byte push constants (see struct below)
vkCmdPushConstants(cmd, blurPL, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, &pcBlurHost);
vkCmdDispatch(cmd, gx, gy, gz);

// OCCUPANCY: same pattern as BLUR
vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, occupyPipe);
vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, occupyPL, 0, 1, &volumeDS, 0, nullptr);
vkCmdPushConstants(cmd, occupyPL, VK_SHADER_STAGE_COMPUTE_BIT, 0, 48, &pcOccHost);
vkCmdDispatch(cmd, nbx, nby, nbz);
```

Common mistake: binding only set 0 for a pipeline whose layout expects `[ set0, set1 ]`, or building blur/occupancy layouts with **two** sets then binding only one.

---

## 3) Push‑constant structs (pad to alignment)

```cpp
// BLUR (16 bytes)
struct BlurPC { int axis; int kernelSize; float strength; int _pad; };

// OCCUPANCY (48 bytes total)
struct OccPC {
  glm::ivec3 volSize; int _pad0;   // 16
  glm::ivec3 brickSize; float thr; // next 16 + 16 (packed with pad)
};
```

Rule of thumb: prefer 16/32/48/64‑byte sizes.

---

## 4) Image layouts & barriers (compute chain + handoff to fragment)

Create both 3D images with `VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT`.

**Before first compute (splat):** transition `rho/temp` to `GENERAL`.

Between compute passes:
```cpp
// splat → blur, blur → blur, blur → occupancy
VkImageMemoryBarrier2 img{}; img.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
img.srcStageMask=VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
img.srcAccessMask=VK_ACCESS_2_SHADER_WRITE_BIT;
img.dstStageMask=VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
img.dstAccessMask=VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_SHADER_WRITE_BIT;
img.oldLayout=VK_IMAGE_LAYOUT_GENERAL; img.newLayout=VK_IMAGE_LAYOUT_GENERAL; // stays GENERAL
// issue barrier with vkCmdPipelineBarrier2
```

Compute → Fragment hand‑off (for M2 sampling):
```cpp
img.srcStageMask=VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
img.srcAccessMask=VK_ACCESS_2_SHADER_WRITE_BIT;
img.dstStageMask=VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
img.dstAccessMask=VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
// keep GENERAL if sampling via storage→sampled is allowed; or transition to SHADER_READ_ONLY_OPTIMAL when switching to sampled descriptors later.
```

---

## 5) Shader interface (must match layouts)

**splat_particles.comp**
```glsl
layout(std430, set=0, binding=0) readonly buffer Positions { vec4 pos[]; };
layout(set=1, binding=0, r16f) uniform image3D rhoImg;
layout(set=1, binding=1, r16f) uniform image3D tempImg;
layout(push_constant) uniform PC {
  mat4 worldToTex; float temp0; float tempPow; float splatRadius; uint particleCount;
} pc;
```

**blur_1d.comp**
```glsl
layout(set=1, binding=0, r16f) uniform image3D rhoImg;
layout(push_constant) uniform PC { int axis; int kernelSize; float strength; } pc;
```

**build_occupancy.comp**
```glsl
layout(set=1, binding=0, r16f) uniform image3D rhoImg;
layout(std430, set=1, binding=2) buffer BrickOccupancy { uint bits[]; };
layout(push_constant) uniform PC { ivec3 volumeSize; ivec3 brickSize; float threshold; } pc;
```

If any SPIR‑V still references different sets/bindings, delete old `.spv` and rebuild.

---

## 6) Torus wireframe fix (visual glitch)

Your previous wireframe stored `(u,v,0)` as vertices. Use the parametric torus:

```cpp
// R = major radius, r = minor radius
float x = (R + r * cosf(v)) * cosf(u);
float y = (R + r * cosf(v)) * sinf(u);
float z =  r * sinf(v);
// push (x,y,z) per grid step; build line indices along u and v rings
```

This removes the “immobilised vertical strand” look.

---

## 7) In‑place blur caveat

Writing and reading the same storage image within a pass can smear. For quality later, ping‑pong `rhoImg` (src/dst) or do true separable passes X→tmp, Y→tmp, Z→dst. It’s not a validation issue, just image quality.

---

## 8) Common VUIDs → causes → fixes

- **07988** (descriptor used but not in layout): pipeline layout’s set array doesn’t include the set the shader uses → **ensure set=1 layout is present** at the right index (or use single‑set layouts for blur/occ).
- **Push constant range** too small: SPIR‑V expects e.g. 32B but C++ range was 28B → **pad to 16‑byte multiples**.
- **08600** (set out of bounds / not compatible at bind): bound fewer sets than the shader statically uses → **bind exactly the sets the pipeline layout declares**.

---

## 9) Quick validation checklist (2 min)

- Pipeline layout arrays exactly match shader sets.
- Push ranges: 80 (splat), 16 (blur), 48 (occ).
- `rho/temp` in `GENERAL` before compute; compute→compute barriers between passes.
- `vkCmdBindDescriptorSets`:
  - splat: 2 sets at firstSet=0 → `{ set0, set1 }`
  - blur/occ: 1 set at firstSet=0 → `{ set1 }`
- Delete and rebuild all SPIR‑V.

---

## 10) Minimal CMake nudge (ensure fresh SPIR‑V)

- Add the three `.comp` to your shader build rules.
- On Windows, make sure `glslc.exe` from the active SDK is the one being used.
- After shader edits: clean `_shaders` output dir to avoid stale binaries.

---

## 11) Ready for M2

Once M1 is green, bind `rho/temp` as **sampler3D** (separate set or reuse set=1 with combined samplers) in the fragment pass and implement the emission+absorption marcher. Keep compute→fragment barriers in place.

