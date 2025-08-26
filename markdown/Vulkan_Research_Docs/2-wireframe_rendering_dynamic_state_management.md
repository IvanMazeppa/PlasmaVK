Wireframe Rendering and Dynamic State
 Management
 Problem
 A naïve wireframe implementation introduced a serious rendering artifact: particles clumped into a
 vertical strip on screen. This occurred because the wireframe pipeline either reused the wrong
 viewport/scissor state or aliased the particle SSBO. Without resetting dynamic state, subsequent draws
 inherited a leftover 1-pixel scissor or incorrect viewport from the wireframe pass, causing the next
 passes to draw only a narrow slice of the frame.
 Goals
 1. 
2. 
3. 
4. 
Render a visible bounding mesh (e.g. sphere, torus, or cube) to show the confinement volume.
 Use a dedicated vertex buffer for wireframe geometry and avoid aliasing the particle buffers.
 Create a separate pipeline for wireframe lines with its own layout and minimal shader logic.
 Restore dynamic viewport and scissor after binding the wireframe pipeline (and before each
 pipeline) to prevent state leakage.
 Generating the Sphere Wireframe
 The easiest way to approximate a spherical wireframe is to draw three great circles around the origin:
 1. 
2. 
3. 
XY plane: points 
(R·cos ?, R·sin ?, 0) for ? from 0 to 2p.
 YZ plane: points 
(0, R·cos ?, R·sin ?) .
 XZ plane: points 
(R·cos ?, 0, R·sin ?) .
 Choose a segment count (e.g. 64) and compute the vertices in the host. Store them consecutively in a
 CPU array. Allocate a 
VkBuffer 
with 
VK_BUFFER_USAGE_VERTEX_BUFFER_BIT 
and
 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT (or via VMA) and copy the vertices into it. Do not reuse
 the particle SSBO; this wireframe VBO is independent.
 Alternatively, for a smoother sphere, generate latitude and longitude lines, but the three circles suffice
 to visualise the boundary.
 Wireframe Shader
 • 
Vertex shader: multiplies each vertex by the camera’s view-projection matrix. It takes a
 world-space position (
 inPos ) and uses a push constant for the matrix:
 #version 460
 layout(location=0) in vec3 inPos;
 layout(push_constant) uniform PC {
 mat4 viewProj;
 1
} pc;
 void main() {
 gl_Position = pc.viewProj * vec4(inPos, 1.0);
 }
 • 
Fragment shader: outputs a constant colour. No textures or descriptors are needed:
 #version 460
 layout(location=0) out vec4 outColor;
 void main() {
 outColor = vec4(1.0, 1.0, 1.0, 1.0); // white lines
 }
 Because the wireframe does not read from any SSBO, you can create its 
VkPipelineLayout with no
 descriptor set layouts, just a push constant range (size 64 bytes) for the view-projection matrix.
 Pipeline Creation
 1. 
2. 
3. 
Vertex input: define one binding (stride = 
sizeof(vec3) , rate = 
VK_VERTEX_INPUT_RATE_VERTEX ) and one attribute (location = 0,
 format = VK_FORMAT_R32G32B32_SFLOAT, offset = 0).
 Input assembly: choose 
VK_PRIMITIVE_TOPOLOGY_LINE_STRIP for each circle, or 
LINE_LIST if you duplicate vertices to form individual segments. You can issue separate 
vkCmdDraw calls per circle to avoid using primitive restart.
 Rasterisation: disable culling and set 
polygonMode = VK_POLYGON_MODE_FILL (irrelevant
 for line primitives). Use 
4. 
5. 
lineWidth = 1.0f unless you enable wide-line support.
 Multisampling and blend: reuse your existing multisample state; disable blending (solid lines).
 Depth test/write is optional. With no depth buffer attached, the lines will always appear; if you
 add depth testing later, configure depth appropriately.
 Dynamic viewport and scissor: include 
VK_DYNAMIC_STATE_VIEWPORT and 
SCISSOR in the
 pipeline’s dynamic state create info. This ensures viewport/scissor can be set at draw time.
 When creating the pipeline, set 
pSetLayouts = nullptr (zero count) and define a
 VkPushConstantRange with 
stageFlags = VK_SHADER_STAGE_VERTEX_BIT and 
sizeof(mat4) . Pass this range when creating 
VkPipelineLayout .
 Command Buffer Integration
 1. 
size = 
Begin dynamic rendering with your colour attachment(s). If the volume pass is enabled, draw it
 f
 irst.
 2. 
Draw wireframe:
 vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wireframePipe);
 VkViewport vp {0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f};
 VkRect2D scissor = {{0,0}, {width, height}};
 vkCmdSetViewport(cmd, 0, 1, &vp);
 vkCmdSetScissor(cmd, 0, 1, &scissor);
 vkCmdPushConstants(cmd, wireframeLayout, VK_SHADER_STAGE_VERTEX_BIT, 0,
 sizeof(mat4), &viewProj);
 2
VkDeviceSize offset = 0;
 vkCmdBindVertexBuffers(cmd, 0, 1, &wireframeVBO, &offset);
 vkCmdDraw(cmd, circleVertexCount, 1, circleStartOffset, 0);
 // repeat vkCmdDraw for each circle with appropriate offsets
 1. 
Draw particles (mesh or instanced) after the wireframe. Before each draw, set viewport and
 scissor again and push the particle camera constants. This prevents any stale state from the
 wireframe pass affecting subsequent draws.
 Avoiding State Leakage
 The key to fixing the vertical strand bug is to reset dynamic state after each pipeline bind. Because
 the wireframe pipeline might specify static viewport or scissor values in its
 VkPipelineViewportStateCreateInfo if dynamic state is omitted, always include
 VK_DYNAMIC_STATE_VIEWPORT 
and 
SCISSOR 
vkCmdSetViewport /
 for 
every graphics pipeline and call
 vkCmdSetScissor before drawing. This guarantees that no previous pipeline’s
 viewport/scissor inadvertently clips the next draws. For extra safety, set the viewport and scissor after
 binding every pipeline, not just the wireframe.
 Drawing Other Shapes
 To visualise different bounding volumes:
 • 
• 
Cube: define eight vertices at 
(±hx, ±hy, ±hz) and draw line segments between them.
 Create a simple index buffer for the twelve edges.
 Torus: parameterise a torus with major radius 
R and minor radius 
r and draw lines along the
 sweep and cross-section. This produces a grid on the torus surface. You can pre-compute the
 vertices similarly to the sphere and store them in separate VBOs.
 Switch between different wireframes by binding the appropriate vertex buffer and drawing with the
 same wireframe pipeline.
 Impact
 • 
• 
• 
Visual feedback: a clear, flicker-free boundary shows whether particles remain inside the
 volume.
 Correct dynamic state: resetting viewport and scissor eliminates the one-pixel-wide particle
 column.
 Modularity: the wireframe pipeline is independent and does not interfere with particle SSBOs.
 Properly isolating the wireframe pass and managing dynamic state ensures that your volume outline
 enhances, rather than breaks, the overall rendering pipeline.
 3