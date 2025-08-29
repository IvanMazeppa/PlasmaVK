# Volumetrics Debug Guide (GPT-5 Analysis)

## Most Likely Root Causes (Ranked by Probability)

### 1. Image visibility/sync issue between compute and fragment
- Compute writes to 3D storage images, but fragment samples zeros due to missing/wrong barrier
- Subresource mismatch: compute writes to one mip, fragment samples another
- Sampler using mipmapping > LOD0 while only LOD0 exists

### 2. Density is present but far too small to see
- R16F values < 1e-3 combined with conservative stepBase/kappa produce almost transparent results
- Premultiplied alpha makes faint scattering effectively invisible

### 3. Descriptor binding mistakes
- Density and temperature descriptors or bindings swapped, unbound, or bound to different image
- Using a view created for GENERAL/storage with unexpected component swizzle

### 4. Coordinate-space or subresource selection mismatch
- UV mode shows gradients (so UVW likely correct), but VOLUME path might flip Z or sample outside [0,1]
- Using normalized coordinates with sampler created as unnormalized

### 5. Sampler/mipmap configuration
- Sampler has mipmap mode linear with minLod > 0 or maxLod = 0
- Address mode border with transparent black border color

## Quick Parameter Ranges to Test

### Step Size (in voxel units):
- 2.0 * max(voxel) (very coarse, should fill fast)
- 1.0 * max(voxel)
- 0.5 * max(voxel)
- 0.25 * max(voxel)

### Other Parameters:
- **kappa**: 0.5, 1, 2, 5, 10, 20
- **exposure**: 0.7, 1.0, 1.5, 2.0, 3.0
- **maxSteps**: 64, 128, 256, 512
- **densityScale**: 1, 5, 10, 25, 50, 100

### Quick Starter Set:
```glsl
stepBase ≈ 0.5 * max(voxel)
kappa = 5
exposure = 1.5
maxSteps = 256
densityScale = 25
```

## Minimum Shader Debug Tests

### A. Visualize raw density directly (bypass raymarch):
```glsl
vec3 uvw = worldToUVW(rayPos);
float d = texture(rhoTex, uvw).r;
outColor = vec4(d, d, d, 1);
```

### B. Compare sampled vs imageLoad:
```glsl
float dSample = texture(rhoTex, uvw).r;
ivec3 icoord = ivec3(clamp(uvw * vec3(volumeDims), vec3(0), vec3(volumeDims - 1)));
float dLoad = imageLoad(rhoImg, icoord).r;
outColor = vec4(dSample, dLoad, 0, 1);
```

### C. Force constant density to test accumulation:
```glsl
float densityConst = 0.04; // moderate fog
float density = densityConst; // or: density = densityScale * texture(rhoTex, uvw).r;
```

## Short-Path Fix (Do These 5 Things)

### 1. Fix barrier and layout:
```cpp
VkImageMemoryBarrier2 b{
    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
    .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
    .srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT,
    .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
    .dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
    .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
    .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    .image = rhoImage,
    .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
};
```

### 2. Force sampling LOD and clamp:
```cpp
// Debug sampler
magFilter = NEAREST
minFilter = NEAREST
mipmapMode = NEAREST
minLod = 0, maxLod = 0
addressModeUVW = CLAMP_TO_EDGE
```

### 3. Density amplification in shader:
```glsl
// Simple front-to-back integrator
float sigma_t = kappa * density;
float absorb = exp(-sigma_t * ds);
float weight = 1.0 - absorb;
color += (1.0 - alpha) * weight * vec3(1.0); // white fog
alpha += (1.0 - alpha) * weight;
```

### 4. Lock down subresource usage:
- Ensure sampled image view is mip 0
- If multiple mips exist, recreate without or clamp maxLod to 0

### 5. If still blank, bypass sampler with imageLoad

## Execution Order in CLion:
1. Implement shader test A (raw density output)
2. Add/verify barrier and run again
3. Force sampler mip LOD 0 and CLAMP_TO_EDGE
4. Switch to simple integrator with densityScale
5. If still faint, flip Z and retry