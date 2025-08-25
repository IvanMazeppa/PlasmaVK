# CMake Presets Testing Guide

## ✅ Success! 1M Particles Working

Your output shows the program is **working correctly**:
```
Initialized 1000000 particles (30.5 MB total)
Process finished with exit code 0
```

The validation error has been **fixed** by adding proper vertex input state for procedural vertex generation.

## CLion Preset Selection Methods

### Method 1: CMake Tool Window (Recommended)
1. **Open CMake Tool Window:** 
   - `View` → `Tool Windows` → `CMake`
   - Or click the CMake tab at the bottom of CLion

2. **Select Configuration Profile:**
   - Look for the configuration dropdown in the CMake window
   - You'll see profiles like:
     - `windows-msvc-Debug`
     - `windows-msvc-Release`
     - `linux-gcc-Debug` (if on Linux/WSL)

3. **Switch Profiles:**
   - Click dropdown → Select different preset
   - CLion will automatically reload CMake
   - Wait for "Generation finished successfully"

### Method 2: Build Configuration Toolbar
1. **Top Toolbar:** Look for the build configuration dropdown (next to ▶️ Run button)
2. **Select Target:** Choose from available configurations:
   - `plasma_vk | windows-msvc-Debug`
   - `plasma_vk | windows-msvc-Release`
3. **Build:** Click the hammer 🔨 icon or Ctrl+F9

### Method 3: CMake Settings  
1. **File** → **Settings** (Ctrl+Alt+S)
2. **Build, Execution, Deployment** → **CMake**
3. **Profiles Tab:** You'll see profiles from `CMakePresets.json`
4. **Select Active Profile:** Check the one you want to test
5. **Apply** → **OK**

## Testing Different Presets

### Test 1: Windows Debug (Current)
```
Configuration: windows-msvc-Debug
Expected Output: 
- Initialized 1000000 particles (30.5 MB total)
- Validation layers enabled (verbose output)
- Debug symbols and assertions
- Lower performance (validation overhead)
```

### Test 2: Windows Release
**Switch to:** `windows-msvc-Release`
```
Expected Changes:
- Higher FPS (no validation layer overhead)
- Optimized code (-O2 optimizations)
- Minimal console output
- Production performance metrics
```

### Test 3: Linux Debug (If available)
**Switch to:** `linux-gcc-Debug`
```
Platform Differences:
- Different Vulkan WSI (XCB instead of Win32)
- GCC compiler instead of MSVC
- Native Linux Vulkan drivers
- System package dependencies
```

## Performance Testing Matrix

| Preset | Expected FPS | Validation | Use Case |
|--------|-------------|------------|----------|
| `windows-msvc-Debug` | 60-120 | ✅ Enabled | Development |
| `windows-msvc-Release` | 120+ | ❌ Disabled | Performance |
| `linux-gcc-Debug` | 60-120 | ✅ Enabled | Cross-platform |
| `linux-gcc-Release` | 120+ | ❌ Disabled | Linux performance |

## Validation Error Fixed ✅

**Previous Error:** `pVertexInputState is NULL`

**Fix Applied:** Added empty vertex input state:
```cpp
VkPipelineVertexInputStateCreateInfo vi{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
vi.vertexBindingDescriptionCount = 0;     // No vertex buffers
vi.pVertexBindingDescriptions = nullptr;  // Procedural generation
vi.vertexAttributeDescriptionCount = 0;   // No attributes  
vi.pVertexAttributeDescriptions = nullptr;
```

**Why:** Our vertex shader generates vertices procedurally (no vertex buffer input), but Vulkan still requires a valid vertex input state structure.

## Expected Test Results

### Debug Build (With Validation)
```
✅ Initialized 1000000 particles (30.5 MB total)
✅ No validation errors
✅ ~60-120 FPS (validation overhead)
✅ Detailed error checking
```

### Release Build (Production)
```
✅ Initialized 1000000 particles (30.5 MB total)
✅ 120+ FPS (vsync-bound target)
✅ Minimal console output
✅ Maximum performance
```

## Next Testing Steps

1. **Test Release Build:**
   - Switch to `windows-msvc-Release`
   - Rebuild and run
   - Monitor FPS (should be much higher)

2. **Performance Monitoring:**
   - Add FPS counter to see actual frame rates
   - Check GPU utilization in Task Manager
   - Verify memory usage (~31 MB GPU memory)

3. **Scale Testing:**
   - Try 2M particles (change `PARTICLE_COUNT`)
   - Monitor performance degradation
   - Find maximum particle count for 60 FPS

## Troubleshooting Preset Switching

**Issue:** Preset not appearing in dropdown
- **Solution:** Reload CMake: `Tools` → `CMake` → `Reload CMake Project`

**Issue:** Build fails after switching presets  
- **Solution:** Clean and rebuild: `Build` → `Clean` then `Build` → `Rebuild Project`

**Issue:** vcpkg packages not found
- **Solution:** Check `CMakePresets.json` has correct vcpkg path

---

## Status: Ready for Performance Testing! 🚀

The validation error is **fixed** and 1M particles are **working**. Now you can test different configurations and measure the true performance of your RTX 4060 Ti with this production-grade implementation!