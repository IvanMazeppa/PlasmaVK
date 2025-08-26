Descriptor Sets, Pipeline Layouts, and
 Synchronisation
 Unified Descriptor Set Layout
 PlasmaVK uses two storage buffers for particle data: positions (binding 0) and velocities (binding 1). To
 minimise complexity and avoid mismatches, all shaders (compute, mesh shader, fallback vertex shader,
 and the volumetric fragment shader) should reference the same descriptor set layout at set index 0.
 The layout should be defined once and reused when creating every pipeline’s 
VkPipelineLayout .
 • 
• 
• 
Binding 0: 
VK_DESCRIPTOR_TYPE_STORAGE_BUFFER ? positions buffer
 Binding 1: 
VK_DESCRIPTOR_TYPE_STORAGE_BUFFER ? velocities buffer
 Stage flags: specify 
VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | 
VK_SHADER_STAGE_MESH_BIT_EXT | VK_SHADER_STAGE_FRAGMENT_BIT for both bindings
 so that any stage can read the buffers. Without 
FRAGMENT_BIT , the volumetric ray-march
 fragment shader cannot read the positions.
 When creating pipelines, set 
setLayoutCount = 1 and 
pSetLayouts = &descriptorSetLayout
 for every pipeline that reads the SSBOs. The wireframe pipeline can omit descriptor sets entirely
 because it does not access particle data.
 Pipeline Layout Binding Order
 For each rendering pass, bind the appropriate pipeline and descriptor set in the correct order:
 vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compPipe);
 vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compLayout,
 0, 1, &descriptorSet, 0, nullptr);
 // push constants and dispatch…
 vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, volumePipe);
 vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, volumeLayout,
 0, 1, &descriptorSet, 0, nullptr);
 // push constants and draw…
 vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, particlePipe);
 vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, particleLayout,
 0, 1, &descriptorSet, 0, nullptr);
 Always use the matching 
VkPipelineLayout when binding descriptor sets; do not cross-bind (e.g.,
 binding the descriptor with the compute layout while a graphics pipeline is active). Printing the
 addresses of each layout at creation and binding time is a good diagnostic to catch any accidental
 shadowing or uninitialised handles.
 1
Memory Barriers
 After computing new positions and velocities, the data must be visible to subsequent shader stages.
 The original code only synchronised compute?mesh, leaving the fragment stage unsynchronised.
 Update the pipeline barrier after the compute dispatch as follows:
 VkMemoryBarrier2 barrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
 barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
 barrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
 barrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
 VK_PIPELINE_STAGE_2_MESH_SHADER_BIT_EXT |
 VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
 barrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
 VkDependencyInfo depInfo{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
 depInfo.memoryBarrierCount = 1;
 depInfo.pMemoryBarriers
 = &barrier;
 vkCmdPipelineBarrier2(cmd, &depInfo);
 This barrier ensures that writes by the compute shader are visible to the vertex, mesh, and fragment
 shaders in the same command buffer. Without the 
FRAGMENT_SHADER_BIT , the volumetric pass
 might sample stale positions.
 Dynamic State and Scissor
 Make every graphics pipeline use dynamic viewport and scissor and call 
vkCmdSetViewport and
 vkCmdSetScissor immediately after binding each pipeline. Failure to do this in the wireframe pass
 was the root cause of the “vertical column” bug. To avoid similar issues:
 VkViewport vp { 0.0f, 0.0f, float(width), float(height), 0.0f, 1.0f };
 VkRect2D scissor = { {0,0}, {width, height} };
 // Bind pipeline
 vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, somePipe);
 // Reset dynamic state
 vkCmdSetViewport(cmd, 0, 1, &vp);
 vkCmdSetScissor(cmd, 0, 1, &scissor);
 // Push constants, descriptor sets, and draw…
 Resetting the viewport and scissor for each pipeline prevents state leakage across passes.
 Descriptor Updates
 The SSBOs hold 
vec4 per particle; the velocities buffer may be unused by certain shaders but remains
 bound. There is no need to update descriptor sets every frame because the buffers themselves are
 updated in place. Simply bind the descriptor set once per pass. If you later change to a single
 interleaved buffer, adjust the descriptor layout accordingly but continue to share it across all pipelines.
 2
Additional Tips
 • 
• 
• 
Object naming: Use 
vkSetDebugUtilsObjectNameEXT on buffers, descriptor sets, pipelines,
 and pipeline layouts to aid debugging.
 Validation features: Enable GPU-assisted validation and best practices to catch descriptor
 misuse and synchronisation issues early.
 Pipeline layouts: Keep pipeline layouts simple; avoid accidentally creating local copies of layouts
 (e.g., 
VkPipelineLayout volumeLayout declared in an inner scope) which then go out of
 scope. Always assign the created layout to the long-lived variable you use during binding.
 By maintaining a unified descriptor set layout, binding each pipeline with its matching layout, properly
 synchronising compute and graphics stages, and managing dynamic state, you avoid the subtle bugs
 that arise from mismatched layouts and stale rendering state.
 3