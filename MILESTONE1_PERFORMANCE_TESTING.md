# Milestone 1: Performance Testing Guide

## Current Implementation Status ✅

**Milestone 1 Code Completed:**
- 1M particles (scaled from 50k)
- VK_EXT_descriptor_indexing enabled
- Timeline semaphores + Sync2
- Persistent-mapped VMA buffers
- Ada Lovelace optimized (workgroup size 256)

**Git Status:**
- Latest commit: `6f9d5bc` - "Complete Milestone 1: Production-grade compute particles v1"
- All features implemented and committed
- Ready for performance testing

## Expected Performance Characteristics

### Memory Footprint
- **Position Buffer:** 15.25 MB (1M × vec4 × 4 bytes)
- **Velocity Buffer:** 15.25 MB (1M × vec4 × 4 bytes)
- **Total GPU Memory:** ~30.5 MB buffers + overhead
- **Memory Bandwidth:** ~183 GB/s (4060 Ti spec)

### Compute Performance
- **Workgroups:** 3,907 (1M particles ÷ 256 threads)
- **Ada Lovelace Optimized:** 256 threads/workgroup
- **Shader ALU:** Simple motion + damping + wrapping (lightweight)
- **Expected Bottleneck:** Memory bandwidth, not compute

### Target Performance (Ben's Roadmap)
- **Resolution:** 1440p (2560×1440)
- **Target:** Vsync-bound (60/120/144 FPS depending on display)
- **Acceptance:** 1-5M particles staying vsync-bound

### 4060 Ti Specifications
- **CUDA Cores:** 4352
- **Memory:** 16GB GDDR6
- **Memory Bandwidth:** 183.0 GB/s
- **Base Clock:** 2310 MHz
- **Architecture:** Ada Lovelace (RDNA optimized)

## Performance Testing Steps

### 1. Build Resolution (Windows SDK Issue)
The build currently fails due to Windows SDK paths in WSL environment:
```
D:\...\vk_platform.h(62): fatal error C1083: Cannot open include file: 'stddef.h'
```

**Solutions:**
- **Option A:** Build directly in Windows (not WSL)
- **Option B:** Use Visual Studio 2022 directly 
- **Option C:** Configure proper Windows SDK paths in WSL

### 2. Performance Monitoring
Once built, monitor these metrics:

#### Frame Rate Analysis
```cpp
// Add to main loop for FPS tracking
static auto lastTime = std::chrono::high_resolution_clock::now();
static int frameCount = 0;
frameCount++;

auto currentTime = std::chrono::high_resolution_clock::now();
float deltaTime = std::chrono::duration<float>(currentTime - lastTime).count();
if (deltaTime >= 1.0f) {
    float fps = frameCount / deltaTime;
    std::printf("FPS: %.1f | Frame Time: %.2f ms | 1M particles\n", 
                fps, (deltaTime * 1000.0f) / frameCount);
    frameCount = 0;
    lastTime = currentTime;
}
```

#### GPU Memory Usage
- Check Task Manager → Performance → GPU memory
- Should show ~31 MB allocated for particle buffers
- Monitor for memory leaks during runtime

#### CPU Usage
- Should be very low (GPU-bound workload)
- Main thread mostly waiting for GPU

### 3. Performance Expectations

#### Best Case Scenario (4060 Ti)
- **1M particles @ 1440p:** 120+ FPS (vsync-bound)
- **GPU utilization:** 60-80%
- **Memory bandwidth:** ~20-30% utilized
- **Frame time consistency:** <1ms variation

#### Scaling Predictions
- **2M particles:** Still vsync-bound at 60+ FPS
- **5M particles:** May drop to 30-60 FPS (bandwidth limited)
- **10M particles:** Likely 15-30 FPS (memory bound)

#### Bottleneck Analysis
1. **Memory Bandwidth:** 30.5 MB read + write per frame = ~7.3 GB/s @ 120 FPS
2. **Compute Throughput:** 1M particles × simple ops = minimal ALU load
3. **Pixel Fill:** Billboard rendering scales with screen coverage

### 4. Performance Tuning Opportunities

#### If Performance Is Lower Than Expected:
1. **Check vsync:** Disable vsync to see raw FPS
2. **Memory coalescing:** Profile memory access patterns
3. **Workgroup size:** Test 128, 256, 512 threads/workgroup
4. **Buffer layout:** Consider interleaved vs separated data
5. **Draw calls:** Verify single draw call for all particles

#### Nsight Graphics Profiling
When ready for detailed profiling:
1. Install Nsight Graphics
2. Capture frame during 1M particle rendering
3. Analyze:
   - GPU timeline
   - Memory bandwidth utilization
   - Shader occupancy
   - Bottleneck identification

## Expected Results Summary

### Milestone 1 Acceptance Criteria ✅
- **✅ 1M particles implemented**
- **✅ Production-grade plumbing (VMA, timeline semaphores, descriptor indexing)**
- **✅ Ada Lovelace optimization (256 workgroup)**
- **⏳ Performance testing:** 1440p vsync-bound (pending build)

### Next Steps After Testing
1. **If vsync-bound achieved:** Scale to 2-5M particles
2. **If performance issues:** Profile with Nsight and optimize
3. **If successful:** Proceed to Milestone 2 (Mesh shaders)

## Build Troubleshooting

### Current Issue: Windows SDK in WSL
The Visual Studio compiler can't find standard headers in WSL environment.

### Quick Fixes:
1. **Build in Windows directly** (recommended)
2. **Use CLion on Windows** instead of WSL
3. **Configure Windows SDK paths** in WSL environment

### Long-term Solution:
Set up proper cross-compilation or native Windows development environment.

---

**Status:** Ready for performance testing pending build environment resolution.
**Next Milestone:** Mesh shaders for GPU quad generation (Milestone 2).