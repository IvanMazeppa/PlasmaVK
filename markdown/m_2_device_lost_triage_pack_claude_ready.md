# PlasmaVK — M2 Device‑Lost Triage Pack (Claude‑ready)

**Symptom**: `VK_ERROR_DEVICE_LOST` on `vkWaitForFences` only when **volume rendering** is enabled.

**Most likely culprits** (ranked):
1) **Fragment loop not making forward progress** (dt = 0 / NaN) → TDR reset.
2) **SSBO OOB** in brick mask (bad `brickRes`, wrong word count) → fault.
3) **Pipeline layout / set compatibility** mismatch at draw.
4) **Image layout / barrier** mis‑sequencing compute↔fragment.

Below are surgical toggles to isolate, then hard fixes.

---

## A) One‑minute isolation toggles (no C++ changes required)

> Apply in this order; after each change, run and note if device‑lost disappears.

### A1) Kill the loop to prove the draw path
In `volume_raymarch.frag`, short‑circuit the loop:
```glsl
void main(){
  outColor = vec4(0.0,1.0,0.0,0.25); // solid overlay
}
```
If still device‑lost → it’s not the shader; jump to **C1** (layout).

### A2) Minimal sampler test (no SSBO, no march)
```glsl
layout(set=2,binding=0) uniform sampler3D rhoTex;
layout(push_constant) uniform PC { vec3 volMin; vec3 volMax; mat4 invViewProj; vec2 fb; } pc; // any PC ok
void main(){
  vec2 uv=(gl_FragCoord.xy+0.5)/pc.fb; vec2 ndc=uv*2.0-1.0;
  vec4 p0=pc.invViewProj*vec4(ndc,0,1); p0/=p0.w;
  vec4 p1=pc.invViewProj*vec4(ndc,1,1); p1/=p1.w;
  vec3 ro=p0.xyz, rd=normalize(p1.xyz-p0.xyz);
  // single sample halfway between AABB planes
  vec3 c=(pc.volMin+pc.volMax)*0.5; vec3 s=(pc.volMax-pc.volMin);
  vec3 pW=c; vec3 pT=(pW-pc.volMin)/s; float rho=texture(rhoTex,pT).r;
  outColor=vec4(rho,rho,rho,rho);
}
```
If you don’t see grayscale → descriptor/layout/barrier issue (**C1–C3**). If device‑lost persists → **B2** (robustness).

### A3) Disable brick skip (SSBO access)
```glsl
bool brickOccupied(ivec3 b,int n){return true;} // TEMP
```
If device‑lost vanishes → SSBO index/size mismatch (**B1**).

### A4) March but force forward progress
Inside your loop:
```glsl
float tPrev=t; t += max(ds, 1e-4); if(!(t>tPrev)) break; // progress guard
```
If this fixes it → dt (or ds) sometimes 0/NaN (**B3**).

---

## B) Hard fixes

### B1) Brick SSBO bounds
**CPU assert (one‑time)**:
```cpp
int n = brickRes; // push constant to shader
uint32_t expectedBits = n*n*n;
uint32_t words = (expectedBits + 31) / 32;
assert(brickBitsBufferSizeBytes >= words*4);
```
**Shader clamp (belt‑and‑braces)**:
```glsl
int idx = (b.z*bricksPerAxis + b.y)*bricksPerAxis + b.x;
int words = (bricksPerAxis*bricksPerAxis*bricksPerAxis + 31)/32;
int word = clamp(idx>>5, 0, words-1); int bit=idx&31;
```
**Optional safety**: enable **robustness** so OOB reads don’t nuke the GPU.
```cpp
// device creation pNext chain
VkPhysicalDeviceRobustness2FeaturesEXT rb{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
rb.robustBufferAccess2=VK_TRUE; rb.robustImageAccess2=VK_TRUE; rb.nullDescriptor=VK_TRUE;
VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,&rb};
vkCreateDevice(...,&f2,...);
```
(Out‑of‑bounds reads return 0; writes are discarded.)

### B2) Use GPU‑Assisted Validation + Device Fault reports
Enable **GPU‑AV** + **Best Practices** at instance creation:
```cpp
const VkValidationFeatureEnableEXT enables[] = {
  VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_EXT,
  VK_VALIDATION_FEATURE_ENABLE_BEST_PRACTICES_EXT,
  VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT
};
VkValidationFeaturesEXT vf{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT};
vf.enabledValidationFeatureCount=std::size(enables); vf.pEnabledValidationFeatures=enables;
VkInstanceCreateInfo ici{...}; ici.pNext=&vf; vkCreateInstance(&ici,...);
```
After a device‑lost, if supported, call **`vkGetDeviceFaultInfoEXT`** and dump the report.

### B3) Numerics: make ray/AABB & DDA robust
- Use a **branchless slab** AABB (Majercik et al.) or guard 1/rd with `1e‑8`.
- Ensure **dtBrick** > 0 before advancing; if not, fall back to `t += max(ds, 1e‑4)`.
- Compute tex‑space step as: `vec3 dT = rd / (pc.volMax-pc.volMin); float dtBrick = marchToNextBrick(pT, dT, float(bricksPerAxis));` and convert to **world** by `t += dtBrick * max(max(volSize.x,volSize.y),volSize.z);` (or recompute using world‑space DDA to avoid conversions entirely).

### B4) TDR guard while debugging (Windows only)
Lower march cost while testing: `maxSteps=64`, `stepBase=2*voxelSize`. If that stops device‑lost → the shader was exceeding the **TDR** budget; fix your loop/step logic before raising limits.

---

## C) Pipeline / Descriptors / Barriers

### C1) Keep the volume pipeline layout **simple**
Prefer **two sets** in the graphics pipeline:
```cpp
// volume pipeline layout: [ set=1 (brick SSBO), set=2 (samplers) ]
VkDescriptorSetLayout volSets[] = { volumeSetLayout, set2SampledLayout };
VkPushConstantRange pc{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 128};
// create volumePL with setLayoutCount=2
```
Bind exactly those **two** sets starting at `firstSet=0`:
```cpp
VkDescriptorSet binds[] = { volumeDset /*set=1*/, set2Sampled /*set=2*/ };
vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, volumePL, 0, 2, binds, 0, nullptr);
```
> It is legal for a pipeline layout to include unused sets, but **you don’t have to bind them**. Keeping the layout to only what the fragment shader uses reduces compatibility foot‑guns.

### C2) Descriptor compatibility must match layout
- The set layouts in `volumePL` must be **compatible** with the descriptor sets you bind for those indices (binding numbers, types, counts, immutable samplers).
- If the fragment shader doesn’t statically use `set=0`, **do not bind** `dset` at index 0 for this pipeline.

### C3) Image layouts & barriers
After last compute:
```cpp
// GENERAL -> SHADER_READ_ONLY_OPTIMAL, make writes visible to FRAGMENT
srcStage=COMPUTE; srcAccess=SHADER_WRITE; dstStage=FRAGMENT; dstAccess=SAMPLED_READ;
```
Before next frame’s compute, transition back to `GENERAL`.

---

## D) “It still crashes” — binary search switches
1) **No SSBO**: comment out the buffer block; recompile → if fixed, SSBO sizing/index.
2) **No brick skip**: keep SSBO but skip DDA → if fixed, dtBrick math.
3) **No sampling**: return constant color from frag → if still device‑lost, graphics pipeline state (layout/bind/blend).
4) **Small `maxSteps` (<=32)**: if fixed, TDR / infinite loop.

---

## E) Drop‑in, safer `brickOccupied` (with bounds)
```glsl
layout(std430,set=1,binding=2) readonly buffer BrickOccupancy { uint bits[]; };
bool brickOccupied(ivec3 b,int n){
  if(any(lessThan(b,ivec3(0)))||any(greaterThanEqual(b,ivec3(n)))) return false;
  int idx=(b.z*n + b.y)*n + b.x; int words=(n*n*n+31)/32; int word=idx>>5; int bit=idx&31;
  if(word<0||word>=words) return false; // clamp for safety
  return (bits[word] & (1u<<bit))!=0u;
}
```

---

## F) Notes & references (spec‑backed)
- **Bind rules**: a compatible descriptor set must be bound for all statically used set indices; unused sets need not be bound even if present in the pipeline layout. (Khronos spec: `vkCmdBindDescriptorSets`)  
- **Descriptor/pipeline layout interface** & compatibility rules: match set layouts with shaders’ declared sets/bindings.  
- **Image layout transitions** between compute and graphics must use appropriate stages/access and final layout `SHADER_READ_ONLY_OPTIMAL` when sampling.  
- **Device lost** common causes: execution timeout (**TDR**) or invalid memory access (e.g., OOB in SSBO).  
- **Robustness** features (`robustBufferAccess2`, `robustImageAccess2`) clamp OOB to defined values, avoiding hard faults.  
- **Device fault reports**: `VK_EXT_device_fault` provides post‑mortem diagnostics (`vkGetDeviceFaultInfoEXT`).

---

## G) Checklist to close M2
- [ ] Two‑set **volumePL** created; bind only set=1 (SSBO) & set=2 (samplers).
- [ ] Compute→fragment barrier + layout transition applied every frame.
- [ ] Brick SSBO sized to `(brickRes^3+31)/32 * 4` bytes; shader clamps.
- [ ] March loop has **progress guard** and **finite** checks.
- [ ] GPU‑AV + Best‑Practices enabled; run RenderDoc to confirm descriptors/resources in the volume draw.
- [ ] Optional: Robustness2 enabled during bring‑up; can be disabled later.

Once this is green, re‑enable brick DDA and increase `maxSteps`/reduce `stepBase` to taste.

