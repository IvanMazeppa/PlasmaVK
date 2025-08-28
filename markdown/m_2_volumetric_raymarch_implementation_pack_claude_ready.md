# PlasmaVK — M2 Volumetric Raymarch (Claude‑ready)

Purpose: add a **fragment raymarch pass** that samples the M1 density/temperature 3D textures with **emission+absorption**, uses the **brick occupancy** to skip empty space, and integrates cleanly with your existing particle + wireframe pipelines. Minimal diffs; validation‑safe.

> Assumptions: M1 is green (ρ/T storage images in set=1, brick SSBO in set=1/b2, images created with `STORAGE|SAMPLED`, in `GENERAL` during compute).

---

## 0) Descriptor sets (keep compute + fragment separate)

**Goal:** avoid mixing storage and sampled bindings in a way that causes layout confusion. We keep M1 intact and add a **new set dedicated to fragment sampling**.

- **set=1 (unchanged, compute)**
  - b0: `STORAGE_IMAGE` — `rhoImg` (R16F 3D)
  - b1: `STORAGE_IMAGE` — `tempImg` (R16F 3D)
  - b2: `STORAGE_BUFFER` — brick occupancy (u32 bitfield)

- **set=2 (new, fragment sampling)**
  - b0: `COMBINED_IMAGE_SAMPLER` — `rhoTex` (the same VkImageView as rhoImg + the linear sampler)
  - b1: `COMBINED_IMAGE_SAMPLER` — `tempTex` (same view as tempImg + the linear sampler)

> One image, two views? **Not required.** You can reuse the **same 3D image view** for both storage (set=1) and sampled (set=2). The descriptor **types differ**; the underlying VkImage/VkImageView is the same. Just make sure **layouts** are correct when used by each stage.

---

## 1) Pipeline layouts (exact arrays)

Create a **graphics pipeline layout** for the volume pass that sees both the brick SSBO and the sampled textures:

- **volumePL** = `[ set1Layout, set2SampledLayout ]` + push constants (fragment)
  - set 1 needed for `BrickOccupancy` buffer access from the fragment shader.
  - set 2 provides the combined image samplers.

> If you’d rather keep brick traversal in compute only, you can drop set=1 from the fragment path and pre‑bake a brick indirection texture. This version keeps it simple and reuses your SSBO.

---

## 2) Push constants (fragment) — 64 bytes, aligned

```glsl
// GLSL (fragment)
layout(push_constant) uniform PC {
  mat4 invViewProj;    // 64B
  vec3 camPos; float _pad0; // 16B (but overlaps the mat4 in std430 blocks on some compilers)
  vec3 volMin; float _pad1; // AABB min in world space
  vec3 volMax; float stepBase; // AABB max + base step in world units
  float kappa; float exposure; int maxSteps; int brickRes; // 16B
} pc;
```

> Notes
> - `invViewProj` reconstructs world rays from NDC.
> - `volMin/volMax` define the world‑space bounds of your 256³.
> - `brickRes = 4` for 4×4×4 bricks.
> - `stepBase` is your base step size in world units; we’ll modulate it.

On the C++ side, round the push‑constant **range** up to **96 bytes** (or 112) to be safe. A tight 80–96B range works; just be sure the `VkPushConstantRange.size` ≥ what SPIR‑V consumes.

---

## 3) Fragment shader — `volume_raymarch.frag` (full)

```glsl
#version 460 core

layout(location=0) out vec4 outColor;

// set=1 (compute SSBO reused in fragment for brick skipping)
layout(std430, set=1, binding=2) buffer BrickOccupancy { uint bits[]; };

// set=2 (sampled 3D textures)
layout(set=2, binding=0) uniform sampler3D rhoTex;
layout(set=2, binding=1) uniform sampler3D tempTex;

layout(push_constant) uniform PC {
  mat4 invViewProj;         // reconstruct ray from NDC
  vec3 camPos; float _pad0;
  vec3 volMin; float _pad1; // world AABB
  vec3 volMax; float stepBase;
  float kappa; float exposure; int maxSteps; int brickRes;
} pc;

// --- helpers ---
vec2 intersectAABB(vec3 ro, vec3 rd, vec3 bmin, vec3 bmax)
{
    vec3 t0 = (bmin - ro) / rd; vec3 t1 = (bmax - ro) / rd;
    vec3 tsm = min(t0, t1); vec3 tbg = max(t0, t1);
    float tmin = max(max(tsm.x, tsm.y), tsm.z);
    float tmax = min(min(tbg.x, tbg.y), tbg.z);
    return vec2(tmin, tmax);
}

// brick addressing (linear index into 4x4x4 = 64 bits)
bool brickOccupied(ivec3 b, int bricksPerAxis)
{
    if(any(lessThan(b, ivec3(0))) || any(greaterThanEqual(b, ivec3(bricksPerAxis)))) return false;
    int idx = (b.z * bricksPerAxis + b.y) * bricksPerAxis + b.x; // [0..63]
    int word = idx >> 5; int bit = idx & 31;
    uint m = 1u << bit;
    return (bits[word] & m) != 0u;
}

// Compute next brick boundary along the ray (3D DDA in brick space)
float marchToNextBrick(vec3 pTex, vec3 dTex, float brickVoxelsPerAxis)
{
    // pTex, dTex in [0,1] texture space. Convert to brick space
    vec3 pB = pTex * brickVoxelsPerAxis;    // [0..N)
    vec3 dB = dTex * brickVoxelsPerAxis;
    vec3 cell = floor(pB);

    vec3 tMax, tDelta;
    for(int i=0;i<3;i++){
        float dir = dB[i];
        float next = dir > 0.0 ? (cell[i] + 1.0) : cell[i];
        tMax[i]   = (next - pB[i]) / max(abs(dir), 1e-6);
        tDelta[i] = 1.0 / max(abs(dir), 1e-6);
    }
    // choose shortest axis to hit next boundary
    float m = min(tMax.x, min(tMax.y, tMax.z));
    return max(m, 0.0);
}

vec3 toneMapACES(vec3 x){
    // simple ACES approx
    const float a=2.51,b=0.03,c=2.43,d=0.59,e=0.14; return clamp((x*(a*x+b))/(x*(c*x+d)+e), 0.0, 1.0);
}

void main()
{
    // reconstruct NDC (pixel center) → world ray
    vec2 ndc = vec2((gl_FragCoord.x*2.0)/gl_FragCoord.w - 1.0,
                    (gl_FragCoord.y*2.0)/gl_FragCoord.w - 1.0);
    vec4 np = vec4(ndc, 0.0, 1.0);
    vec4 fp = vec4(ndc, 1.0, 1.0);
    vec3 nearW = (pc.invViewProj * np).xyz; nearW /= max((pc.invViewProj * np).w, 1e-6);
    vec3 farW  = (pc.invViewProj * fp).xyz; farW  /= max((pc.invViewProj * fp).w, 1e-6);
    vec3 ro = nearW; vec3 rd = normalize(farW - nearW);

    // intersect volume AABB
    vec2 tt = intersectAABB(ro, rd, pc.volMin, pc.volMax);
    if(tt.y <= max(tt.x, 0.0)){ discard; }
    float t = max(tt.x, 0.0);
    float tEnd = tt.y;

    // precompute transforms world→texture
    vec3 volSize = pc.volMax - pc.volMin; // world size
    vec3 w2t = 1.0 / volSize;            // world to [0,1]

    // brick parameters
    const float VOL_RES = 256.0; // match M1
    float vox2tex = 1.0 / VOL_RES;
    float brickVox = VOL_RES;    // voxels per axis (here 256)
    int bricksPerAxis = pc.brickRes;

    vec3 radiance = vec3(0.0);
    float Tr = 1.0; // transmittance

    int steps = 0;
    while(t < tEnd && steps < pc.maxSteps && Tr > 1e-3){
        vec3 pW = ro + rd * t;                 // world
        vec3 pT = (pW - pc.volMin) * w2t;      // [0..1]

        // brick empty-space skipping
        ivec3 b = ivec3(floor(pT * float(bricksPerAxis)));
        if(!brickOccupied(b, bricksPerAxis)){
            // advance to next brick boundary in texture space
            vec3 dT = normalize(rd) * (pc.stepBase * w2t); // rough tex‑space step dir
            float dtBrick = marchToNextBrick(pT, dT, float(bricksPerAxis));
            t += dtBrick * length(volSize); // convert tex step to world
            continue;
        }

        // sample fields
        float rho  = texture(rhoTex,  pT).r;      // density
        float temp = texture(tempTex, pT).r;      // temperature proxy

        // local step size: smaller where denser/hotter (optional)
        float ds = pc.stepBase * mix(1.0, 0.5, clamp(rho*2.0, 0.0, 1.0));

        // emission‑absorption (front‑to‑back)
        float sigma_t = pc.kappa * rho;            // extinction
        float tau = sigma_t * ds;                  // optical depth
        float A = exp(-tau);                       // Beer‑Lambert transmittance
        float alpha = 1.0 - A;                     // opacity of this step

        // simple blackbody‑ish coloring: temp→RGB ramp
        vec3 heat = vec3(clamp(temp*1.2,0,1), clamp(temp*0.6,0,1), clamp(0.2+temp*0.1,0,1));
        vec3 emission = heat * rho;                // scale by density

        radiance += Tr * emission * alpha;         // accumulate
        Tr *= A;                                   // attenuate

        t += ds;
        steps++;
    }

    vec3 color = toneMapACES(radiance * pc.exposure);
    outColor = vec4(color, 1.0 - Tr); // alpha = 1‑Tr (for compositing)
}
```

**Why this works**
- Reconstructs a world‑space ray and intersects your world‑space AABB.
- Converts to texture space for sampling; uses brick SSBO to skip empty bricks with a simple DDA‑like step.
- Emission‑absorption integrates front‑to‑back; early‑outs on low `Tr`.
- Outputs **premultiplied** alpha (1‑Tr) friendly to standard blending.

---

## 4) C++ integration (minimal diffs)

### a) New set=2 layout and descriptor set

```cpp
// set=2 sampled layout
VkDescriptorSetLayoutBinding s0{}; s0.binding=0; s0.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; s0.descriptorCount=1; s0.stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT;
VkDescriptorSetLayoutBinding s1=s0; s1.binding=1;
VkDescriptorSetLayoutCreateInfo sampCI{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
sampCI.bindingCount=2; VkDescriptorSetLayout set2SampledLayout; sampCI.pBindings=(VkDescriptorSetLayoutBinding[2]){s0,s1};
VK_CHECK(vkCreateDescriptorSetLayout(device,&sampCI,nullptr,&set2SampledLayout));

// pool + allocate
VkDescriptorPoolSize poolSz[1] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2}};
VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; dp.maxSets=1; dp.poolSizeCount=1; dp.pPoolSizes=poolSz;
VkDescriptorPool sampPool; VK_CHECK(vkCreateDescriptorPool(device,&dp,nullptr,&sampPool));
VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; ai.descriptorPool=sampPool; ai.descriptorSetCount=1; ai.pSetLayouts=&set2SampledLayout;
VkDescriptorSet set2Sampled; VK_CHECK(vkAllocateDescriptorSets(device,&ai,&set2Sampled));

// write descriptors (reuse existing views + sampler)
VkDescriptorImageInfo rhoS{ volumeSampler, rhoImageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
VkDescriptorImageInfo tmpS{ volumeSampler, tempImageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
VkWriteDescriptorSet w[2]{};
w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set2Sampled,0,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&rhoS,nullptr,nullptr};
w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set2Sampled,1,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&tmpS,nullptr,nullptr};
vkUpdateDescriptorSets(device,2,w,0,nullptr);
```

### b) Volume graphics pipeline layout

```cpp
VkPushConstantRange pcVol{VK_SHADER_STAGE_FRAGMENT_BIT,0,96}; // >= shader usage
VkDescriptorSetLayout volSets[] = { volumeSetLayout, set2SampledLayout }; // set=1 and set=2
VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
pl.setLayoutCount = 2; pl.pSetLayouts = volSets; pl.pushConstantRangeCount=1; pl.pPushConstantRanges=&pcVol;
VkPipelineLayout volumePL; VK_CHECK(vkCreatePipelineLayout(device,&pl,nullptr,&volumePL));
```

> Your previous volume pipeline used the **particle set layout**; swap to the array above.

### c) Barrier: compute → fragment

After **occupancy** compute finishes and before drawing the volume:

```cpp
// transition both images for sampling + make writes visible
VkImageMemoryBarrier2 imgs[2]{}; for(int i=0;i<2;i++){ imgs[i].sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
  imgs[i].srcStageMask=VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT; imgs[i].srcAccessMask=VK_ACCESS_2_SHADER_WRITE_BIT;
  imgs[i].dstStageMask=VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT; imgs[i].dstAccessMask=VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
  imgs[i].oldLayout=VK_IMAGE_LAYOUT_GENERAL; imgs[i].newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  imgs[i].image = (i==0)?rhoImage:tempImage; imgs[i].subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}; }
VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; dep.imageMemoryBarrierCount=2; dep.pImageMemoryBarriers=imgs;
vkCmdPipelineBarrier2(cmd,&dep);
```

### d) Record the volume pass (dynamic rendering)

```cpp
vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, volumePipe);
// bind set=1 (brick SSBO) and set=2 (samplers), starting at firstSet=0 in this pipeline layout
VkDescriptorSet volSetsBind[] = { volumeDset /*set=1*/, set2Sampled /*set=2*/ };
vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, volumePL, 0, 2, volSetsBind, 0, nullptr);

// push constants
PC pc{}; pc.invViewProj = invViewProj; pc.camPos = camPos; pc.volMin=volMin; pc.volMax=volMax;
pc.stepBase=stepBase; pc.kappa=kappa; pc.exposure=exposure; pc.maxSteps=maxSteps; pc.brickRes=4;
vkCmdPushConstants(cmd, volumePL, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PC), &pc);

// fullscreen triangle draw (use your existing fullscreen VS)
vkCmdDraw(cmd, 3, 1, 0, 0);
```

> **Order:** Draw the **volume first** (as background), then wireframe + particles on top. If you want fog *over* particles, swap the order and change blending (see below).

---

## 5) Blending & composition

- Default: **premultiplied** over the scene
  - color attach blend: `srcColor=ONE, dstColor=ONE_MINUS_SRC_ALPHA` with `outColor.rgb` premultiplied by alpha (`1‑Tr`).
  - alpha: `srcAlpha=ONE, dstAlpha=ONE_MINUS_SRC_ALPHA`.
- If drawing volume **behind** particles: draw volume first, clear color (or preserve), then particles additive/alpha.
- If drawing volume **over** particles (foggy look): draw particles first, then volume with the same blend. Consider writing depth from particles and sampling depth to stop marching behind solid geometry (future M3+).

---

## 6) Performance knobs (keep >200 FPS)

- **Step control:** start `stepBase = length(volMax-volMin)/256 * 0.75` and clamp `maxSteps` to ~192–256.
- **Early exit:** stop when `Tr < 1e-3`.
- **Brick skip:** the simple DDA above leaps to the next brick face. For higher ROI, store **per-brick min/max rho** in a small SSBO and skip bricks with `max<epsilon`.
- **Cache:** use **linear filtering** on 3D textures; keep **layout SHADER_READ_ONLY_OPTIMAL** during fragment.
- **Jitter:** add tiny blue‑noise offset to `t` to reduce banding; temporal average later.

---

## 7) Common pitfalls (avoid these)

- Binding the **wrong pipeline layout** (the volume pass must NOT use the particle set layout).
- Using `image3D` in fragment shaders (needs `sampler3D`).
- Forgetting the compute→fragment **barrier** / layout transition.
- Push‑constant range too small (< shader usage).
- Binding only one set when the pipeline layout has two.

---

## 8) Quick debug views

- **Z‑slice view**: a tiny fragment shader that samples `rhoTex` at a fixed `z` and draws grayscale; wire a UI slider to `z`.
- **Brick overlay**: if `brickOccupied(b)`, tint the pixel outline red; great to verify mask correctness.

---

## 9) Minimal CMake delta

- Ensure `volume_raymarch.frag` and `fullscreen.vert` compile to SPIR‑V and are copied to your runtime `shaders/`.
- If you add a **wireframe.frag/vert** later, keep them in the list too.

---

## 10) Validation checklist (2 min)

- Volume graphics **pipeline layout** uses `[ set1Layout, set2SampledLayout ]`.
- Fragment shader uses **`sampler3D`** for ρ/T.
- Compute→fragment barrier transitions images to **`SHADER_READ_ONLY_OPTIMAL`**.
- Push constants range ≥ **96B**.
- Draw order & blending as intended.
- SPIR‑V is rebuilt (no stale binaries).

---

## 11) Tuning presets (accretion disc look)

- `kappa = 1.0` (start), `exposure = 1.0`.
- Color ramp: map `temp` ~[0..1] → cool blue (outer) → hot white (inner). Replace the placeholder `heat` with a 1D LUT later.
- StepBase heuristic: `0.75 * voxelSize` (world), adapt by density as shown.

---

**Done.** Paste this file to Claude and implement in order (sets → pipeline → barrier → shader → draw).

