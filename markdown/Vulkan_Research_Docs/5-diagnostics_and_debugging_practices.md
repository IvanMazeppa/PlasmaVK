Diagnostics and Debugging Practices
 Proper instrumentation and diagnostics can catch subtle Vulkan issues and aid your understanding of
 the rendering pipeline. Below are recommendations to help locate and fix problems quickly.
 Name Your Objects
 Use 
vkSetDebugUtilsObjectNameEXT to assign human-readable names to Vulkan objects (buffers,
 images, pipelines, pipeline layouts, descriptor sets, etc.). These names appear in validation layer
 messages and RenderDoc captures. For example:
 VkDebugUtilsObjectNameInfoEXT nameInfo{};
 nameInfo.sType
 = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
 nameInfo.objectType = VK_OBJECT_TYPE_PIPELINE;
 nameInfo.objectHandle= reinterpret_cast<uint64_t>(volumePipe);
 nameInfo.pObjectName = "VolumePipeline";
 vkSetDebugUtilsObjectNameEXT(device, &nameInfo);
 Naming your resources makes it much easier to trace validation errors to the offending object.
 Log Pipeline Layout Addresses
 When creating each pipeline layout, print its pointer value along with the intended pipeline name:
 printf("Created volumeLayout = %p\n", (void*)volumeLayout);
 Later, print the layout you pass to 
vkCmdBindDescriptorSets() just before drawing:
 printf("Binding descriptor set with layout %p for volume pass\n",
 (void*)volumeLayout);
 If the addresses differ, you have accidentally shadowed or destroyed the original layout, which is a
 common source of 
VK_NULL_HANDLE errors.
 Enable GPU-Assisted Validation and Best Practices
 Include the validation features extension when creating the Vulkan instance:
 VkValidationFeatureEnableEXT enables[] = {
 VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_EXT,
 VK_VALIDATION_FEATURE_ENABLE_BEST_PRACTICES_EXT
 1
};
 VkValidationFeaturesEXT valFeatures{};
 valFeatures.sType = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT;
 valFeatures.enabledValidationFeatureCount = 2;
 valFeatures.pEnabledValidationFeatures
 instanceCI.pNext = &valFeatures;
 = enables;
 GPU-assisted validation instruments shaders to detect out-of-bounds accesses, uninitialised reads, and
 other errors. The best-practices layer warns you about suboptimal usage patterns.
 Insert RenderDoc Markers
 Add debug labels around each pass when recording command buffers:
 VkDebugUtilsLabelEXT label{};
 label.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
 label.pLabelName = "Volume Pass";
 label.color[0] = 0.0f; label.color[1] = 1.0f; label.color[2] = 0.0f;
 label.color[3] = 1.0f;
 vkCmdBeginDebugUtilsLabelEXT(cmd, &label);
 // draw volume
 vkCmdEndDebugUtilsLabelEXT(cmd);
 Using different colours and names for compute, wireframe, and particle passes helps you quickly locate
 them in RenderDoc. With markers, you can correlate draw calls with their pipeline names and confirm
 that dynamic state (viewport, scissor) is set correctly.
 Runtime Self-Tests
 While developing confinement logic, run periodic checks in debug builds:
 if (frameCount % 60 == 0) {
 vmaInvalidateAllocation(allocator, posSSBO.alloc, 0, VK_WHOLE_SIZE);
 float* data = (float*)posSSBO.info.pMappedData;
 size_t outside = 0;
 for (uint32_t i = 0; i < particleCount; ++i) {
 float x = data[4*i]; float y = data[4*i+1]; float z = data[4*i+2];
 if ((x*x + y*y + z*z) > R*R) { outside++; }
 }
 printf("%zu particles outside radius (%.4f%%)\n", outside,
 100.0 * outside / particleCount);
 }
 This code reads back a snapshot of positions (use 
vmaInvalidateAllocation on non-coherent
 memory) and reports the fraction of particles outside the sphere. In a correct implementation, this
 should drop to zero shortly after startup and remain there. If you ever see values creeping up, your
 bounce logic or barrier may be flawed.
 2
RenderDoc Triage Tips
 When investigating rendering artifacts:
 • 
• 
• 
• 
Viewport/Scissor: Inspect the pipeline state and dynamic state at the draw call. Confirm that
 viewport width and height match the framebuffer and that scissor covers the full area.
 Bound resources: In the mesh viewer, check which buffers are bound for vertex input and
 storage reads. Ensure the wireframe VBO is separate from the particle SSBO.
 Push constants: Examine the push constant values for each pipeline. A null or uninitialised push
 constant could explain invalid transformations.
 Barriers: Use the Synchronization Barriers viewer (if available) to confirm that compute writes
 are synchronised before subsequent draws.
 Conclusion
 Applying these diagnostics systematically reduces the guesswork when debugging Vulkan applications.
 They not only expose the root of problems like the 
VK_NULL_HANDLE pipeline layout or the vertical
 column artifact, but they also provide confidence that the simulation remains within defined boundaries
 and that all stages see consistent data.
 3