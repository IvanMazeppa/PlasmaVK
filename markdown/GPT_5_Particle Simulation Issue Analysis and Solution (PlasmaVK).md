Skip to content
Open sidebar
You said:
here's a prompt frobm claude as we're trying to figure out why we're not able to get ray marching working with a large number of particles. at the moment we're limited to just one large pixel, here the error from the last test:  Context: I'm implementing volumetric raymarching with Vulkan 1.4 mesh shaders for a plasma particle simulation. The mesh shader     
   particles (1M particles at 145+ FPS) work perfectly, but adding volumetric raymarching causes validation errors and crashes.       

  System Configuration:
  - Hardware: RTX 4060 Ti (Ada Lovelace, 16GB)
  - OS: Windows 11 via WSL2
  - Vulkan: 1.4.321.1 SDK
  - Compiler: Visual Studio 2022, CLion 2025.2
  - Extensions: VK_EXT_mesh_shader, timeline semaphores, dynamic rendering, descriptor indexing

  Current Error:
  Validation Error: [ UNASSIGNED-GeneralParameterError-RequiredHandle ] | MessageID = 0x8fdcb17b
  vkCmdBindDescriptorSets(): layout is VK_NULL_HANDLE.

  Validation Error: [ VUID-vkCmdBindDescriptorSets-layout-parameter ] | MessageID = 0xe0b77545
  vkCmdBindDescriptorSets(): layout Invalid VkPipelineLayout Object 0x0.

  Issue: Volume pipeline layout creation fails silently, leaving volumeLayout = VK_NULL_HANDLE, but render loop tries to use it.      

  Source Files to Review:
  1. src/main.cpp - Main application with mesh shader + volume pipeline creation
  2. shaders/volume_raymarch.frag - Volumetric raymarching fragment shader
  3. shaders/fullscreen.vert - Fullscreen triangle vertex shader
  4. shaders/particles_billboard.mesh - Working mesh shader (for reference)

  Key Questions:
  1. Why would VkPipelineLayout creation fail silently without throwing a VK_CHECK error?
  2. Is there an issue with descriptor set layout sharing between mesh shaders and fragment shaders?
  3. Are there common pitfalls when adding volume rendering to an existing mesh shader pipeline?

  What Works: Mesh shaders with 1M particles, rotating camera, proper MVP matrices, cross-platform build system.

  What Fails: Only volumetric pipeline creation - everything else is production-ready.

  ---
  Files you'll need to share with GPT-5:
  1. src/main.cpp (around lines 440-520 for pipeline creation, 600-640 for render loop)
  2. shaders/volume_raymarch.frag
  3. shaders/fullscreen.vert
  4. CMakeLists.txt (shader compilation section)
D:\Users\dilli\AndroidStudioProjects\plasma_vk\cmake-build-default-visual-studio\Debug\plasma_vk.exe                                 
  Initialized 1000000 particles (30.5 MB total)                                                                                       
  [Milestone 2] Mesh shaders available! Building mesh shader pipeline...                                                              
  [Milestone 2] Mesh shader pipeline created successfully!                                                                            
  [Volumetric] Raymarching pipeline created successfully!                                                                             
  Validation Error: [ UNASSIGNED-GeneralParameterError-RequiredHandle ] | MessageID = 0x8fdcb17b                                      
  vkCmdBindDescriptorSets(): layout is VK_NULL_HANDLE.                                                                                
  Objects: 1                                                                                                                          
      [0] VkCommandBuffer 0x1915bedb8c0                                                                                               

  [ERROR: Validation] - UNASSIGNED-GeneralParameterError-RequiredHandle                                                               
  vkCmdBindDescriptorSets(): layout is VK_NULL_HANDLE.                                                                                
  Validation Error: [ VUID-vkCmdBindDescriptorSets-layout-parameter ] | MessageID = 0xe0b77545                                        
  vkCmdBindDescriptorSets(): layout Invalid VkPipelineLayout Object 0x0.                                                              
  The Vulkan spec states: layout must be a valid VkPipelineLayout handle (https://vulkan.lunarg.com/doc/view/1.4.321.1/win            
  dows/antora/spec/latest/chapters/descriptorsets.html#VUID-vkCmdBindDescriptorSets-layout-parameter)                                 

  [ERROR: Validation] - VUID-vkCmdBindDescriptorSets-layout-parameter                                                                 
  vkCmdBindDescriptorSets(): layout Invalid VkPipelineLayout Object 0x0.                                                              
  The Vulkan spec states: layout must be a valid VkPipelineLayout handle (https://vulkan.lunarg.com/doc/view/1.4.321.1/win            
  dows/antora/spec/latest/chapters/descriptorsets.html#VUID-vkCmdBindDescriptorSets-layout-parameter)                                 

  Process finished with exit code -1073741819 (0xC0000005)  
ChatGPT said:

Thought for 1m 31s
Alright Ben — the validation spam is super telling: you’re calling vkCmdBindDescriptorSets with a VK_NULL_HANDLE pipeline layout for the volume pass. Your mesh pass is fine; the volumetric path is binding with a layout that was never set (or got shadowed/reset).

Here’s the short, opinionated triage order that catches 95% of cases like this:

Kill variable shadowing (most likely)
I’ve seen this exact pattern dozens of times:

You have a member volumeLayout but inside your “create volume pipeline” function you wrote VkPipelineLayout volumeLayout = VK_NULL_HANDLE; (local), create into the local, and never assign the member. Render loop then uses the uninitialized member (VK_NULL_HANDLE), boom.

Fix: ensure you assign the created handle to the exact variable you later pass to vkCmdBindDescriptorSets. Easiest belt-and-braces check is to log the address and value of the handle at both creation and bind sites and make sure it’s the same one.

Actually check the layout creation result (don’t trust the later “pipeline created!” log)
vkCreateGraphicsPipelines can’t succeed with a null layout, so either:

You never called vkCreatePipelineLayout for the volume pass, or

You created a different (local) layout and used that in VkGraphicsPipelineCreateInfo.layout while your render loop binds another (null) one, or

You created/destroyed the right layout before the bind (RAII reset, or manual vkDestroyPipelineLayout) and also nulled the member.

Minimal instrumentation I recommend (adapt naming to your code — not drop-in):

// After vkCreatePipelineLayout(..., &volumeLayout)
VK_CHECK(res);
assert(volumeLayout != VK_NULL_HANDLE);
printf("[Volumetric] layout=%p (created)\n", (void*)volumeLayout);

// When you bind:
printf("[Volumetric] binding layout=%p\n", (void*)volumeLayout);
vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                        volumeLayout, 0, 1, &volumeSet, 0, nullptr);
If those two prints show different pointers (or the bind prints (nil)), you’ve got shadowing/scope or lifetime corruption. Fix that first.

One layout variable, one owner
Make it impossible to shadow:

Put volumeLayout in the same struct/class that owns the volume pipeline.

Explicitly qualify with this->volumeLayout (or a unique name) at both creation and bind.

Don’t re-declare VkPipelineLayout volumeLayout in any inner scope. If you use RAII wrappers, avoid temporary UniquePipelineLayout that gets moved or destroyed before the draw.

Descriptor set layout sharing gotcha
If you’re reusing the mesh pass’s VkDescriptorSetLayout for the fragment raymarcher, all bindings that the fragment shader reads must include VK_SHADER_STAGE_FRAGMENT_BIT in their stageFlags. If the DSL only had MESH_BIT_EXT/TASK_BIT_EXT, the volume shader will validate/bind weirdly later. This won’t produce VK_NULL_HANDLE by itself, but it will bite you right after you fix (1). Make sure:

pSetLayouts in VkPipelineLayoutCreateInfo points to the layouts your fragment shader expects.

stageFlags include FRAGMENT for those bindings.

Bind the matching pipeline before binding sets
Call order in the volume pass should be:

vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, volumePipeline);
vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, volumeLayout, ...);
If you accidentally bind the mesh pipeline then try to bind sets with the volume layout, validation complains (different error usually), but let’s keep the order clean.

Dynamic state & fullscreen “one big pixel” symptom
That single fat pixel you’re seeing is often just bad viewport/scissor on the volume pipeline:

If the volume pipeline declares dynamic viewport/scissor, you must call vkCmdSetViewport/Scissor after binding that pipeline (state persists, but I’ve seen people accidentally reset it in the mesh pass).

If not dynamic, check the static viewport in the pipeline state: width/height have to match the current render area. A (1,1) viewport samples one pixel.

Barriers between passes (once it draws)
When you start sampling your particle buffers/3D density texture in the fragment shader, you need a barrier from the mesh/compute write stages to FRAGMENT_SHADER read:

srcStageMask: VK_PIPELINE_STAGE_2_MESH_SHADER_BIT_EXT (or whatever wrote)

dstStageMask: VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT

srcAccessMask: VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT (or color/depth write)

dstAccessMask: VK_ACCESS_2_SHADER_SAMPLED_READ_BIT
Without this you’ll get flicker/black, not the null-layout error, but fix it when you get past (1).

Make the validation layer your copilot
Enable:

VK_KHR_validation_features with GPU_ASSISTED + BEST_PRACTICES

Name your objects (vkSetDebugUtilsObjectNameEXT) — seeing “layout volumeLayout (0x1234…)” in errors is gold.

Direct answers to your three questions
“Why would VkPipelineLayout creation fail silently?”
It basically won’t. If vkCreatePipelineLayout fails, it returns an error. What does happen silently is variable shadowing or lifetime/reset: you created the layout into a different variable than the one you later bind, or you reset/destroyed it, leaving the member as VK_NULL_HANDLE.

“Is there an issue with descriptor set layout sharing between mesh and fragment?”
Sharing is fine if all bindings used by the fragment shader include VK_SHADER_STAGE_FRAGMENT_BIT in stageFlags, and the descriptor types match what the fragment shader declares (e.g., combined image samplers vs storage images, 3D textures for volume, etc.). If you reused mesh-only flags, fix the stage flags and recreate the pipeline layout.

“Common pitfalls when adding volume rendering to a mesh pipeline?”

Shadowed VkPipelineLayout / wrong handle at bind (your current crash).

Forgetting to (re)bind viewport/scissor for the new pipeline ? “one big pixel” or nothing.

Using vkCmdBindDescriptorSets with the wrong pipelineBindPoint.

Descriptor stage flags missing FRAGMENT.

Missing image layout transitions for the textures you sample in the volume shader.

Mismatch between dynamic rendering formats (VkPipelineRenderingCreateInfo) and your actual render target.

What I need from you next (minimal, surgical)
Per your checklist, please paste these exact slices (no guessing on my side):

src/main.cpp: the volume pipeline layout creation block (a few lines before and after), the graphics pipeline create info that uses it, and the render loop lines where you bind the volume pipeline + descriptor sets.

shaders/volume_raymarch.frag: the descriptor bindings (the layout(set=…, binding=…) lines) and top-level uniforms.

shaders/fullscreen.vert: just to sanity-check the viewport/fullscreen tri.

CMakeLists.txt: the shader compile section (just to confirm no odd -fvk-* options are stripping reflection).

If you want a super quick isolation test while you gather that: temporarily make a dummy volume fragment shader that uses no descriptors and draws a solid color. Create a pipeline layout with setLayoutCount = 0, skip vkCmdBindDescriptorSets, and confirm you get a full-screen quad. If that works, the only remaining culprit is the layout/bind path above.

You said:
i've finally managed to link my PlasmaVK repo to gpt-5, giving you full access to the entire codebase. could you have a look around and see if you can spot any problems before we more on to the next milestone.
ChatGPT said:

Worked for 3 minutes
I took a look through the PlasmaVK repository you just connected, focusing on the volumetric ray-marching code paths you mentioned. There are a few things worth calling out that could explain why the volume descriptor set bind is complaining about a null VkPipelineLayout and why you’re only seeing one fat pixel in the output.

Variable scope and lifetime:
In your main() function, you correctly declare VkPipelineLayout volumeLayout = VK_NULL_HANDLE at the beginning of the “volumetric raymarching pipeline” section, and you populate it inside the if(enableVolumeRendering) block using vkCreatePipelineLayout. There’s no second declaration of volumeLayout elsewhere in the file, so there isn’t obvious variable shadowing. That said, it’s worth double-checking that all descriptor and pipeline layout handles (compLayout, gfxLayout, meshLayout, and volumeLayout) live in the same scope as the render loop. If any of these are declared inside an inner { … } block, they’ll go out of scope before you use them later. In the current code, setLayout and all of the pipeline layouts are defined in the outermost scope of main(), so they should remain valid throughout main()
raw.githubusercontent.com
. Make sure you didn’t accidentally re-introduce a second volumeLayout declaration when refactoring.

Descriptor set layout lifetime:
volumeLayoutCI.pSetLayouts = &setLayout; uses a pointer to a local variable, which is safe as long as setLayout remains in scope until after the pipeline layout is created. In the current code setLayout is a local variable at the same level as your pipeline layouts, so it persists throughout main()
raw.githubusercontent.com
. However, if you ever wrap descriptor creation in its own scope (for instance, in a helper function or a new { … } block), setLayout will be destroyed and the pointer in volumeLayoutCI.pSetLayouts will point to freed stack memory, causing undefined behaviour during pipeline creation. Be careful with braces.

Guard conditions on the render loop:
In your render loop you only bind the volumetric pipeline if enableVolumeRendering is true, volumePipe is not null, and volumeLayout is not null
raw.githubusercontent.com
. This guard looks correct; if volumeLayout were genuinely VK_NULL_HANDLE, this branch shouldn’t run at all. The fact that validation sees a VK_NULL_HANDLE here suggests that either:

volumeLayout was never set because enableVolumeRendering was false at creation time, or

a different variable named volumeLayout (perhaps in another scope) is being used, or

the pipeline layout creation silently failed and left volumeLayout as zero.

Make sure enableVolumeRendering isn’t being toggled elsewhere and that you log the layout handle right after creation. Adding a printf/assert after vkCreatePipelineLayout is good practice; you already have assert(volumeLayout != VK_NULL_HANDLE) and a log line
raw.githubusercontent.com
. Compare the pointer printed there to the pointer printed right before you bind in the render loop; if they differ, you have a shadowed variable or lifetime issue.

Descriptor set stage flags:
In the descriptor set layout definition you’ve already added VK_SHADER_STAGE_FRAGMENT_BIT to b0.stageFlags
raw.githubusercontent.com
, which is essential so the fragment shader can read the SSBO. Without that, the pipeline layout would validate incorrectly. Good job on that. Just ensure that all bindings referenced by the fragment shader are included in the descriptor set layout and that their descriptorType matches (storage_buffer in your case).

Viewport/scissor and dynamic state:
Seeing only one large pixel usually means your viewport/scissor wasn’t set or was set to {1,1}. In the render loop you set the dynamic viewport and scissor right before drawing
raw.githubusercontent.com
, but remember that dynamic state is reset per-pipeline. If you add a new graphics pipeline (such as the volumetric pipeline) and use dynamic viewport/scissor, you must set them after binding that pipeline and before drawing. In the current code the viewport/scissor are set before entering the volume rendering branch, so they apply to the volumetric pipeline as well, but double-check that ordering if you change anything.

Barriers between compute and fragment:
Once you get past the null layout error, ensure you insert a memory barrier from the compute shader write stage to the fragment shader read stage. Right now you have a barrier from compute to mesh shader
raw.githubusercontent.com
, but if your fragment shader also reads from the SSBO, you should add VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT to dstStageMask and VK_ACCESS_2_SHADER_SAMPLED_READ_BIT to dstAccessMask to guarantee visibility.

Build and run the latest code:
The raw main.cpp file on GitHub shows the fixes discussed above
raw.githubusercontent.com
raw.githubusercontent.com
. Make sure your local build is using this version; if you still get the VK_NULL_HANDLE error, it may be coming from an old binary built before you removed the variable shadowing. A full clean rebuild (cmake --build … --clean-first) is often the easiest way to confirm you’re running the newest code.

In summary, the most likely culprits for your validation error are either a scope/variable shadowing issue with volumeLayout or running an outdated binary that still uses the buggy code. Double-check the scope of all pipeline layout variables, ensure your descriptor set layout stays valid until all pipelines are created, and rebuild the project completely. Once the layout is valid, verify that dynamic viewport/scissor state and proper memory barriers are in place to avoid the “single pixel” artefact.



Sources
You said:
the single clumped up pixel bug is now fixed. the problem right now would be the particles are moving around from left to right, seemingly orbiting the camera. the particles need to be confined in a wireframe mesh, in the previous webgpu html version we had 3 wireframes; a sphere, torus and a cube. could you describe how to implement something like that i can pass along to claude code opus 4.1 in the form of a prompt. be as technical as you need as this prompt will be sent directly to claude opus
ChatGPT said:

Worked for 38 seconds
Okay Ben, here’s a detailed prompt you can hand off to Claude Opus explaining exactly what you want to build next. This is framed as a technical specification rather than a conversational question, so Claude knows to dive straight into implementation details:

Context / Current State

You have a Vulkan 1.4 particle simulation. A compute shader updates position/velocity and a mesh shader renders billboards for ~1 M particles.

A volumetric raymarching pass now works properly (full-screen triangle draws behind the particles).

The remaining problem is that particles drift left?right and “orbit” the camera. You want them constrained within a bounding volume and a wireframe representation of that volume drawn on screen.

In a previous WebGPU/HTML version you had three wireframes (sphere, torus and cube) and you’d like to replicate that behaviour here.

Goals

Modify the compute shader so that after integrating velocity, each particle is confined to a chosen volume (sphere, torus or cube).

Add a rendering pipeline to draw a wireframe for the active volume (preferably via a separate vertex+fragment pipeline).

Provide a mechanism (e.g. push constant or enum uniform) to select which volume is active and its parameters (e.g. sphere radius, torus radii, cube half-extents).

Recommended Implementation

Compute shader confinement logic

Add a layout(push_constant) or layout(set=0,binding=X) uniform struct that contains:

uint shapeType;    // 0=sphere, 1=torus, 2=cube
vec4 shapeParams;  // For sphere: (radius, ..., ...). For torus: (majorRadius, minorRadius, ..., ...). For cube: (halfX, halfY, halfZ, ...).
After updating pos and vel, call a function confine(pos, vel, shapeType, shapeParams):

void confine(inout vec3 pos, inout vec3 vel, uint shapeType, vec4 params) {
    if (shapeType == 0u) {
        // Sphere: reflect off radius
        float rad = params.x;
        float len = length(pos);
        if (len > rad) {
            vec3 n = pos / len;                // normal at contact
            pos = n * rad;                    // project back to surface
            vel = reflect(vel, n);            // invert component normal to surface
        }
    } else if (shapeType == 1u) {
        // Torus: R=major radius in XY plane, r=minor radius
        float R = params.x;
        float r  = params.y;
        // Flatten to XY and compute distance from torus centre line
        float xyLen = length(pos.xy);
        float distFromCentre = sqrt((xyLen - R) * (xyLen - R) + pos.z * pos.z);
        if (distFromCentre > r) {
            // Normal direction: gradient of torus implicit surface
            vec3 n;
            n.xy = (pos.xy / xyLen) * (xyLen - R);
            n.z  = pos.z;
            n = normalize(n);
            // Project position back to surface
            pos = pos - (distFromCentre - r) * n;
            vel = reflect(vel, n);
        }
    } else {
        // Cube: half-extents in params.xyz
        vec3 halfExt = params.xyz;
        // For each axis, clamp pos and reflect vel component
        for (int i = 0; i < 3; i++) {
            if (abs(pos[i]) > halfExt[i]) {
                float sign = pos[i] > 0.0 ? 1.0 : -1.0;
                pos[i] = sign * halfExt[i];
                vel[i] = -vel[i];
            }
        }
    }
}
Integrate it in your existing compute shader (after you update position and before writing back to the SSBO). This will keep particles “bouncing” inside your chosen shape rather than drifting away.

Wireframe rendering pipeline

Create a small static VBO/IBO on the host for each wireframe shape:

Sphere: generate an icosphere or lat/long wireframe; simplest is to build three circles: one in XY, one in XZ and one in YZ planes at the sphere’s radius. Each circle can be approximated with, say, 64 line segments. Compute vertex positions in host code (CPU), upload to a vertex buffer, and record index buffer for a VK_PRIMITIVE_TOPOLOGY_LINE_LIST.

Torus: approximate with circles around the major radius; e.g. generate M segments along the sweep and N segments around the tube, connecting adjacent vertices in both directions to form a grid of lines on the torus surface.

Cube: eight vertices and twelve edges. Define vertices at (±halfX, ±halfY, ±halfZ) and create index pairs for each edge.

Each wireframe can live in its own buffer; you can choose the active one via a uniform/push constant or simply bind the correct buffer at draw time. The vertex shader for the wireframe should transform vertices by your view-projection matrix (you already push view matrices for mesh rendering; reuse or compute one here) and output positions. The fragment shader can be a trivial colour pass with additive blending (VK_BLEND_FACTOR_SRC_ALPHA/ONE_MINUS_SRC_ALPHA) so the wireframe draws over the volume.

Create a separate VkPipeline and VkPipelineLayout for this wireframe pass. Use VK_PRIMITIVE_TOPOLOGY_LINE_LIST and enable dynamic states (viewport/scissor) as you do elsewhere. Bind the appropriate descriptor set (if you need the view-projection matrix via a uniform buffer or push constant).

In the render loop, after the volumetric raymarch pass and before drawing particles, insert:

if (drawWireframe) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wireframePipe);
    // Bind VBO/IBO for current shape or update push constants for radii
    vkCmdBindVertexBuffers(cmd, 0, 1, &wireframeVBO, offsets);
    vkCmdBindIndexBuffer(cmd, wireframeIBO, 0, VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexed(cmd, indexCount, 1, 0, 0, 0);
}
Store drawWireframe, shapeType and the associated radii/half-extents in a struct you update each frame from UI or key presses. Push them to the compute shader and wireframe shader via push constants.

Switching between shapes

Expose a runtime control (keyboard, UI, or pre-defined sequence) to set shapeType and shapeParams. For example, press ‘1’ for sphere, ‘2’ for torus, ‘3’ for cube. Update the compute shader push constant accordingly. Also rebuild (or choose) the corresponding wireframe VBO/IBO.

Use a global shapeType variable in the CPU code and pass it as a uint push constant to both the compute shader (for confinement) and the wireframe shader (so the shader knows which radii or half-extents to use for scaling the vertices). This keeps your host code simple.

Refinements

If you want particles to “stick” to the boundary rather than bounce, you can simply project them onto the surface (pos = n * radius) and zero their normal velocity component.

Consider updating your compute shader dispatch to bounce or clamp velocities gracefully (e.g. apply damping on reflection).

The torus containment logic might need fine-tuning if you use very high particle speeds; consider sub-stepping or limiting dt to prevent tunnelling (particles skipping past the boundary).

By following the above outline, you’ll confine your particles within user-selectable shapes and draw a corresponding wireframe. This will stop the “orbiting camera” artefact and provide visual feedback on the volume. Let me know if you need the exact GLSL or Vulkan API calls – the above should give Claude enough detail to generate working code in your existing project structure.

ChatGPT said:
Nice — love the momentum. Here’s a drop-in prompt you can paste straight into Claude Opus. It’s framed as a spec + concrete tasks so it will produce code, not an essay.

Task: Add particle confinement + wireframe volume rendering (sphere / torus / cube) to an existing Vulkan 1.3/1.4 particle engine (compute updates + mesh/graphics rendering + volumetric pass). Maintain ~1M particles @ high FPS.

Constraints / Assumptions

Positions/velocities live in SSBO(s) in world space (origin-centred).

Compute shader integrates pos += vel * dt.

Rendering already binds dynamic viewport/scissor; keep that.

Do not change existing descriptor set numbers or binding indices unless absolutely necessary.

Keep the volume raymarch pass as-is.

1) Compute shader confinement (post-integration)
Add push constants or a small UBO to the compute pipeline:

// Common to compute + wireframe VS
layout(push_constant) uniform SimPC {
    uint  shapeType;     // 0=sphere, 1=torus, 2=cube
    float p0, p1, p2;    // params: sphere: (R, -, -); torus: (R, r, -); cube: (hx, hy, hz)
    float restitution;   // 0..1 (1 = perfectly elastic)
    float boundaryDamp;  // tangential damping 0..1
} pc;
Use SDF-based confinement right after you integrate velocity; project back inside and reflect along the surface normal. Implement analytic SDFs + normals (fast + branch-light):

float sdfSphere(vec3 p, float R) { return length(p) - R; }

float sdfTorus(vec3 p, float R, float r) {
    vec2 q = vec2(length(p.xy) - R, p.z);
    return length(q) - r;
}

float sdfBox(vec3 p, vec3 b) {
    vec3 q = abs(p) - b;
    return length(max(q, 0.0)) + min(max(q.x, max(q.y, q.z)), 0.0);
}

// Analytic gradients (unit normals)
vec3 nSphere(vec3 p) { return normalize(p); }

vec3 nTorus(vec3 p, float R) {
    float xy = length(p.xy);
    vec3 g;
    g.xy = (xy > 0.0 ? p.xy/xy : vec2(0.0)) * (xy - R);
    g.z  = p.z;
    return normalize(g);
}

// Box normal: face with greatest penetration
vec3 nBox(vec3 p, vec3 b) {
    vec3 q = abs(p) - b;
    if (q.x > q.y && q.x > q.z) return vec3(sign(p.x),0,0);
    if (q.y > q.z) return vec3(0,sign(p.y),0);
    return vec3(0,0,sign(p.z));
}

void confine(inout vec3 pos, inout vec3 vel) {
    float d; vec3 n;

    if (pc.shapeType == 0u) {
        d = sdfSphere(pos, pc.p0);
        if (d > 0.0) { n = nSphere(pos); }
        else return;
    } else if (pc.shapeType == 1u) {
        d = sdfTorus(pos, pc.p0, pc.p1); // R, r
        if (d > 0.0) { n = nTorus(pos, pc.p0); }
        else return;
    } else { // cube
        vec3 halfExt = vec3(pc.p0, pc.p1, pc.p2);
        d = sdfBox(pos, halfExt);
        if (d > 0.0) { n = nBox(pos, halfExt); }
        else return;
    }

    // Project back onto surface (inside)
    pos -= d * n;

    // Reflect velocity with restitution; apply optional tangential damping
    float vn = dot(vel, n);
    if (vn > 0.0) { // only if moving outward
        vel -= (1.0 + pc.restitution) * vn * n;
    }
    vel *= (1.0 - pc.boundaryDamp);
}
Integrate into your compute kernel:

// ... load pos, vel
pos += vel * dt;
// Optional: clamp dt or substep if vel is huge to reduce tunneling
confine(pos, vel);
// ... store back
Notes

For very high speeds, consider a max step for dt or 2–4 substeps to avoid tunneling through thin regions of the torus.

If you want a “sticky shell”, set restitution˜0, boundaryDamp˜0.1–0.3.

2) Wireframe volume rendering pass
Create a small graphics pipeline that draws a wireframe model of the active shape. Use VK_PRIMITIVE_TOPOLOGY_LINE_LIST (easiest) and a minimalist VS/FS:

Vertex shader (wireframe)

#version 450
layout(location=0) in vec3 inPos;  // unit-shape vertices

layout(push_constant) uniform WirePC {
    mat4 viewProj;
    uint shapeType;
    float p0, p1, p2; // same meaning as compute
} wpc;

vec3 applyShapeScale(vec3 p) {
    if (wpc.shapeType == 0u) {           // sphere
        return p * wpc.p0;
    } else if (wpc.shapeType == 1u) {    // torus
        // We'll generate torus at exact (R, r) in CPU; no scale needed
        return p;
    } else {                              // cube
        return p * vec3(wpc.p0, wpc.p1, wpc.p2);
    }
}

void main() {
    vec3 wp = applyShapeScale(inPos);
    gl_Position = wpc.viewProj * vec4(wp, 1.0);
}
Fragment shader (wireframe)

#version 450
layout(location=0) out vec4 outColor;
void main(){ outColor = vec4(1.0, 1.0, 1.0, 0.66); } // or parametric colour
Geometry (CPU-generated)

Sphere: build three great-circle rings (XY, XZ, YZ) and optionally additional latitude/longitude rings. For each ring of N=64, append line segments between consecutive points.

for i in [0..N-1]: theta = 2p*i/N; v = (cos?, sin?, 0) -> ringXY
Cube: 8 vertices at (±1,±1,±1), 12 edges ? line pairs. Scale in shader by half-extents.

Torus: parametric lines in two directions (u around major circle, v around minor circle). Choose M = 96 (u segments), N = 32 (v segments). Vertices:

x = (R + r*cos v) * cos u
y = (R + r*cos v) * sin u
z =  r * sin v
Connect (u,v) to (u+?u,v) and to (u,v+?v) to make the grid.

Create one VBO/IBO per shape or one large buffer region per shape; bind the appropriate one based on shapeType. You can keep a single wireframe pipeline and switch buffers.

Pipeline state

Topology: LINE_LIST

Depth test/write: optional (depth test ON usually looks better so lines occlude properly)

Blending: optional additive/translucent

Dynamic: viewport, scissor (set after binding this pipeline)

Render loop order

Volume raymarch pass (background).

Wireframe pass (bind wireframe pipeline + buffers; push WirePC; draw indexed lines).

Particle pass (mesh or billboard pipeline).

3) CPU-side controls & data flow
Add a small struct mirrored to both compute and wireframe push constants:

shapeType (0/1/2)

p0,p1,p2 (radius or radii)

For compute only: restitution, boundaryDamp

UI: keys 1/2/3 to switch Sphere/Torus/Cube; [/] to tweak radii; log current settings.

Keep world origin at the centre of the volume for simple confinement.

Barriers (important)

You already barrier compute?mesh. If any FRAGMENT stage (e.g. volumetric pass) reads particle SSBOs, also include:

srcStageMask: COMPUTE_SHADER
dstStageMask: FRAGMENT_SHADER
srcAccess:    SHADER_WRITE
dstAccess:    SHADER_STORAGE_READ_BIT  // or SAMPLED_READ if using TBO/texture
The wireframe pass does not read particle data, so no extra barrier needed there.

Dynamic state

Re-set vkCmdSetViewport/Scissor after binding each graphics pipeline that relies on dynamic viewport/scissor (volume, wireframe, particles). This prevents the “one huge pixel” artefact when switching pipelines.

4) Acceptance checklist
With shapeType=Sphere (R=3.0) particles never leave the sphere surface over 60s soak, even at high velocities.

With shapeType=Torus (R˜2.0, r˜0.6) particles stay within the tube; no drift through the inner/outer walls.

With shapeType=Cube (hx,hy,hz) axis bounces are correct; no corner tunneling at normal dt.

Wireframe overlays line up visually with the confinement boundary for all three shapes.

Performance: regression = 5% compared to pre-confinement at 1M particles.

5) Nice-to-haves (if quick)
Add float friction to damp tangential component only:

vec3 vt = vel - dot(vel,n)*n;
vel = vel - friction * vt;
Optional “stick to surface” mode: set restitution=0 and add small inward bias to keep particles grazing the boundary.

Deliverables

Updated compute shader with SimPC and confine() (SDF based) integrated.

New wireframe pipeline + VS/FS; CPU geometry builders for sphere/torus/cube; draw call in render loop.

CPU controls to toggle shape + parameters; push constants wired to both compute and wireframe.

Correct barriers (compute?mesh and compute?fragment if needed).

Brief note showing where in the code you inserted the new calls (no path assumptions).

If anything in the existing project structure blocks these changes (e.g., different descriptor layouts or push-constant ranges), propose the smallest compatible adaptations and call them out explicitly.

You said:
Uploaded image
the particles are still moving as before, left to right in an apparent orbit around the camera. could you create a sphere mesh that can contain the particles and bounce off them. there is still no camera control either. could you add basic c ontrol - pan, rotate and zoom. the latest build is available through github
ChatGPT said:

Worked for 4 minutes
It looks like the compute shader you’re currently using updates only XY positions and wraps them into the range –1..1 with a modulo; this produces the “orbiting” behaviour you’re seeing. There is no notion of depth or of a bounding volume, so the particles simply wrap around horizontally
GitHub
. The mesh shader then treats these 2D positions as X-Y coordinates in 3D space (Z=0), so the volume pass always sees a flat sheet of points and the camera essentially orbits a plane.

To confine particles within a sphere and make them bounce off its surface you need to stop wrapping positions in 2D and instead maintain full 3-D positions and velocities. You then detect when a particle has gone outside the sphere’s radius, reposition it on the surface, and reflect its velocity about the surface normal. You also need to add a simple camera model (position/orientation, input handling and a view-projection matrix) so you can pan, rotate and zoom the scene. Finally, to visualise the bounding volume you can draw a wireframe sphere as an additional graphics pipeline.

Here’s a high-level implementation plan based on the files you have:

Modify the compute shader (shaders/particles.comp.glsl)

Change the SSBOs to treat positions and velocities as 3-component vectors. Instead of vec2 p/vec2 v, load vec3 p = pos[i].xyz; vec3 v = vel[i].xyz;.

Add a radius field to the push constants (e.g. float radius; after count). Pass this value from main.cpp when dispatching the compute shader.

Remove the wrapping via mod(p + 1.0, 2.0) - 1.0
GitHub
 and insert bounce logic:

p += v * pc.dt;
// simple damping if desired
v *= 0.999;
float len = length(p);
if (len > pc.radius) {
    vec3 normal = p / len;
    p = normal * pc.radius;        // clamp back onto the sphere
    v = reflect(v, normal);        // reflect velocity off the surface
}
pos[i] = vec4(p, 1.0);
vel[i] = vec4(v, 0.0);
This confines particles to a spherical shell and causes them to bounce elastically when they hit the boundary. You can add a friction factor to reflect or to the velocity update for damping.

Update the host code (src/main.cpp)

When preparing the push constants for the compute dispatch, include the sphere radius. For example:

struct { float dt; uint32_t count; float radius; } PCc { dt, PARTICLE_COUNT, 3.0f };
vkCmdPushConstants(cmd, computeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PCc), &PCc);
Ensure the SSBOs store full vec4 positions and velocities (x,y,z,w) so the compute shader can write back a 3-component position and velocity. Your existing buffer initialisation sets z=0 and w=1 for position and zeroes for velocity, which is fine for 3-D simulation
GitHub
.

Add basic camera controls

Define variables for camera yaw, pitch and distance (e.g. float camYaw=0, camPitch=0, camDist=4.0f;).

On each frame, after glfwPollEvents(), read input from the keyboard/mouse:

Rotate the camera: when the right mouse button is held down, update yaw/pitch based on mouse movement.

Zoom: use the mouse scroll wheel to change camDist.

Pan: you can pan by translating the camera’s target point when the middle mouse button is held.

Compute the camera’s position in world space:

glm::vec3 dir(
    cos(camPitch) * sin(camYaw),
    sin(camPitch),
    cos(camPitch) * cos(camYaw)
);
glm::vec3 camPos = target + dir * camDist;
glm::mat4 view = glm::lookAt(camPos, target, glm::vec3(0,1,0));
glm::mat4 proj = glm::perspective(glm::radians(45.0f), extent.width/float(extent.height), 0.1f, 100.0f);
proj[1][1] *= -1; // Vulkan clip correction
glm::mat4 viewProj = proj * view;
Pass viewProj to your mesh/graphics shaders via push constants (replacing the simple rotation-scale matrix you currently assemble at lines 40–41 of main.cpp). For the volumetric raymarching pass, compute and pass inv(viewProj) and cameraPos as before.

Draw a wireframe sphere to show the boundary

Generate a small vertex buffer of unit-sphere ring vertices on the CPU. A simple way is to build three great circles (XY, XZ, YZ planes) using ~64 segments each and connect consecutive points with line segments.

Create a pipeline with VK_PRIMITIVE_TOPOLOGY_LINE_LIST, no depth write (depth test on), and a basic vertex shader that multiplies each vertex by your viewProj matrix and scales by the radius. The fragment shader can output a constant colour.

Bind this pipeline and vertex buffer after your volumetric pass and before drawing the particles. Draw the lines via vkCmdDraw().

These changes keep your existing SSBO layout and descriptor set usage intact but extend the simulation into 3-D and provide proper boundary handling. The camera control relies on GLFW for input and GLM (already used in your project) for matrices. This should stop the particles from orbiting the camera and give you intuitive pan, rotate and zoom control over the scene.


Sources
You said:
Uploaded image
the attempts to add a wireframe mesh to contain the particles has caused this strange effect wthere the particles still pass through the scene by seem to be immobilised by some form of wireframe. i'm going to use one of my deep research tokens to ask for some in depth assistance. could you create a prompt that i could use that will ask the right sort of questions. could you include the goal of the project, my PC hardware, and any pertinent info you can think of. please be as thorough as possible.
ChatGPT said:

Thought for 43s
Ben—nice catch, and good call using a deep-research token here. Below is a ready-to-paste prompt you can give to Claude Opus (or your Deep Research tool). It’s exhaustive, technical, and asks for the right proofs, diffs, and sanity checks.

Deep-Dive Request: Vulkan PlasmaVK — Particle Confinement + Wireframe + Camera
Goal (big picture):
A real-time Vulkan 1.4 particle simulator (=1M particles at 120–165 FPS on RTX 4060 Ti) with:

Compute-updated particle positions/velocities in 3D (no 2D wrapping artifacts).

Confinement within selectable volumes (Sphere, Torus, Cube) with physically plausible bounce.

A wireframe of the active volume rendered over the volumetric background.

A proper camera (orbit/pan/zoom) and correct view-projection use in particle rendering.

Volumetric ray-marching background that plays nicely with the particle + wireframe passes.

Why I need help now (symptom):
After adding a wireframe pass, particles still stream left?right as if orbiting the camera, and I get a weird “immobilised vertical strand” effect (screenshot available). Particles don’t truly collide with a volume; they look 2D and constrained by something invisible/linear.

Environment
Hardware: RTX 4060 Ti 16GB (Ada)

OS: Windows 11; development via WSL2 also used

SDK: Vulkan SDK 1.4.321.1

Compilers/IDEs: Visual Studio 2022; CLion 2025.2

Extensions/Features: VK_EXT_mesh_shader, timeline semaphores, dynamic rendering, descriptor indexing, sync2

Libs: GLFW, GLM, vk-bootstrap, VMA (GPUOpen), volk, ImGui

Renderer: dynamic rendering (no render pass objects), swapchain with vk-bootstrap

Repo: IvanMazeppa/PlasmaVK (commit around a03712d). Please examine current HEAD as well.

What’s implemented today (key files)
Compute: shaders/particles.comp.glsl — updates vec2 positions/velocities, applies damping, and wraps with mod() into [-1,1]. (This is likely the left?right “orbit” artifact.)

Particles rendering:

Mesh path: shaders/particles_billboard.mesh (GPU quads) — works at scale; MVP pushed from CPU in a basic form.

Fallback VS path: shaders/particles_billboard.vert ? outputs clip-space positions using pos[id].xy and a clip-space size (no real view-proj).

Volume: shaders/volume_raymarch.frag — reads positions SSBO (first 100), uses inverse MVP push constant, ray-marches a plasma effect behind particles.

Host: src/main.cpp — creates pos/vel SSBOs separately; has mesh/fallback pipelines; assembled an ad-hoc rotation/scale “MVP”; volumetric pipeline created; command flow is mesh/fallback ? volume ? present. (We’ve also dealt with a VK_NULL_HANDLE pipeline layout bug.)

What I suspect
2D sim + clip-space quads

Compute treats positions as vec2 in clip space and wraps via mod().

Billboard VS uses those clip-space positions directly (no view-projection), so “camera movement” is just how we draw, not true world navigation.

Result: an apparent left?right flow/orbit, independent of any true camera.

Wireframe side-effects

The new wireframe might be:

Sharing descriptor set indices/types incorrectly with particle SSBOs, or

Overwriting/aliasing SSBO memory (VMA allocation mix-up), or

Using the same dynamic state without resetting viewport/scissor post-pipeline bind, causing a skinny 1-pixel column.

Depth state / cull / topology mistakes on the wireframe pipeline can also cause “single vertical line” visuals.

Descriptor set layout and stage flags

Fragment (ray-march) reads positions; ensure stageFlags include FRAGMENT.

All pipelines using set=0 must agree on the exact descriptor set layout (binding 0=positions, binding 1=velocities). Mixing different layouts bound to the same set index is a common trap.

What I want from you
A. Root-cause analysis checklist (with code pointers)
Confirm the current compute shader still uses 2D positions + mod() wrapping and no 3D confinement. If so, identify everywhere in host code that assumes 2D and list the minimal patches to go 3D (vec3 pos/vel).

Audit descriptor set layouts across: compute, mesh, fallback VS, volume frag. Do all pipelines’ VkPipelineLayouts reference a layout that matches the shaders (bindings & stageFlags)? Provide an exact table of set/binding ? type, stages per pipeline.

Check that wireframe VBO/IBO is its own buffer(s) (usage VK_BUFFER_USAGE_VERTEX_BUFFER_BIT/INDEX_BUFFER_BIT) and is not aliasing the SSBO allocations.

Verify dynamic viewport/scissor are set after binding each graphics pipeline (volume, wireframe, particle).

Validate barriers: compute ? mesh/VS (SHADER_WRITE ? SHADER_STORAGE_READ), and compute ? fragment if the volume shader reads positions.

Ensure no pipeline uses a wrong bind point with another pipeline’s layout.

B. Implementation plan (precise & minimal diffs)
Produce patch-style diffs (or code blocks) for these:

Compute confinement in 3D

Switch to vec3 positions/velocities in particles.comp.glsl.

Remove mod() wrapping; implement sphere bounce:

If length(p) > R: project p to R * normalize(p), reflect v with reflect(v, n), then optional restitution & tangential damping.

Add push constants for radius, restitution, friction.

Update main.cpp push constants and SSBO init (z can start at 0).

Add optional sub-step if needed (high speeds tunnelling).

Camera (orbit/pan/zoom)

Add GLFW input: RMB = orbit (yaw/pitch), MMB = pan, wheel = zoom.

Build viewProj = proj * lookAt(camPos, target, up); multiply in shaders (mesh VS, fallback VS).

Replace billboard VS’s clip-space math with world?viewProj transform and screen-aligned quads sized in world units (or keep your mesh shader to generate quads in world space).

Pass inv(viewProj) + cameraPos to the volume shader as you already do, but computed from the real camera.

Wireframe sphere render pass

CPU-generate lines: three great circles (XY/XZ/YZ) with 64 segments each (or a lat/long grid).

Create a separate pipeline: LINE_LIST, depth-test on, depth-write off (or on), basic VS/FS; VS applies viewProj and a radius uniform/push constant.

Bind correct VBO/IBO and draw after volume, before particles.

Descriptor & pipeline sanity

One descriptor set layout for positions/velocities used across all pipelines that need it, with correct stageFlags.

Ensure vkCmdBindPipeline/vkCmdBindDescriptorSets orders are correct per pass.

Barriers & dynamic state

Insert vkCmdPipelineBarrier2 with COMPUTE_SHADER ? FRAGMENT_SHADER when the volume shader reads the SSBO.

Re-issue viewport/scissor after each pipeline bind.

C. Diagnostics you must add (and keep in PR)
Name objects via vkSetDebugUtilsObjectNameEXT.

Print pointer values of pipeline layouts at creation and at bind points (to detect shadowing/lifetime bugs).

Enable validation features: GPU-assisted + Best Practices.

RenderDoc capture with markers bracketed around each pass (Volume, Wireframe, Particles).

A small self-test: toggle confinement off/on at runtime and print % of particles outside radius; must be 0% when on.

D. Deliverables
A branch or patch with changes limited to:

shaders/particles.comp.glsl

shaders/particles_billboard.vert (and/or mesh shader if you choose)

src/main.cpp (push constants, camera, command order, new wireframe pipeline + buffers)

New small shaders for the wireframe (wireframe.vert/.frag)

Build notes: confirm CMakeLists.txt compiles the new shaders and copies SPIR-V to the runtime _shaders dir.

Performance note: FPS before/after at 1M particles; target =5% regression.

A short checklist I can run locally to verify it’s fixed.

Specific questions I need answered (show your working)
Why are the particles forming a vertical strand after wireframe was added?

Is a vertex buffer or descriptor aliasing/overwriting the SSBO?

Are viewport/scissor or depth states causing all geometry to collapse into a skinny region?

Did we bind the wrong pipeline layout or use the wrong bind point? Provide the exact call sequences per pass.

What minimal changes convert the pipeline to proper world-space with a real camera for both the particle path and volume? Provide diffs.

What’s the exact, unified descriptor set layout (set=0) used across compute, mesh/fallback, and volume shaders? Include binding numbers, descriptor types, and stageFlags. If they differ, give a migration plan.

Show the correct barriers between compute ? (mesh/VS + fragment). Provide the exact VkDependencyInfo you’d record.

If we later add Torus/Cube confinement, what are the SDF + normal calculations you recommend, and how would you integrate them (push-constant enum + parameters) without tanking perf?

Provide a RenderDoc triage recipe: which resources and state to inspect to catch this kind of “all points align on a line” bug in 2 minutes.

Acceptance Criteria
Particles advance in 3D, remain within a sphere of radius R, and bounce realistically (no wrapping).

Wireframe sphere renders at the right place/scale; particles never cross it in a steady run (e.g., 60 seconds).

Camera orbit/pan/zoom works; particles are transformed by a view-projection matrix, not clip-space hacks.

Volume pass renders behind and respects barriers; no descriptor validation errors; no layout mismatches.

1M particles =120 FPS on RTX 4060 Ti at 1080p with the wireframe enabled.

You can assume I’ll provide a RenderDoc capture and can test your patch immediately. Please keep changes minimal, include diffs and exact Vulkan calls, and justify each fix.

You said:
Deep-Dive Request: Vulkan PlasmaVK — Particle Confinement + Wireframe + Camera

Goal (big picture):
A real-time Vulkan 1.4 particle simulator (=1M particles at 120–165 FPS on RTX 4060 Ti) with:

Compute-updated particle positions/velocities in 3D (no 2D wrapping artifacts).

Confinement within selectable volumes (Sphere, Torus, Cube) with physically plausible bounce.

A wireframe of the active volume rendered over the volumetric background.

A proper camera (orbit/pan/zoom) and correct view-projection use in particle rendering.

Volumetric ray-marching background that plays nicely with the particle + wireframe passes.

Why I need help now (symptom):
After adding a wireframe pass, particles still stream left?right as if orbiting the camera, and I get a weird “immobilised vertical strand” effect (screenshot available). Particles don’t truly collide with a volume; they look 2D and constrained by something invisible/linear.

Environment

Hardware: RTX 4060 Ti 16GB (Ada)

OS: Windows 11; development via WSL2 also used

SDK: Vulkan SDK 1.4.321.1

Compilers/IDEs: Visual Studio 2022; CLion 2025.2

Extensions/Features: VK_EXT_mesh_shader, timeline semaphores, dynamic rendering, descriptor indexing, sync2

Libs: GLFW, GLM, vk-bootstrap, VMA (GPUOpen), volk, ImGui

Renderer: dynamic rendering (no render pass objects), swapchain with vk-bootstrap

Repo: IvanMazeppa/PlasmaVK (commit around a03712d). Please examine current HEAD as well.

What’s implemented today (key files)

Compute: shaders/particles.comp.glsl — updates vec2 positions/velocities, applies damping, and wraps with mod() into [-1,1]. (This is likely the left?right “orbit” artifact.)

Particles rendering:

Mesh path: shaders/particles_billboard.mesh (GPU quads) — works at scale; MVP pushed from CPU in a basic form.

Fallback VS path: shaders/particles_billboard.vert ? outputs clip-space positions using pos[id].xy and a clip-space size (no real view-proj).

Volume: shaders/volume_raymarch.frag — reads positions SSBO (first 100), uses inverse MVP push constant, ray-marches a plasma effect behind particles.

Host: src/main.cpp — creates pos/vel SSBOs separately; has mesh/fallback pipelines; assembled an ad-hoc rotation/scale “MVP”; volumetric pipeline created; command flow is mesh/fallback ? volume ? present. (We’ve also dealt with a VK_NULL_HANDLE pipeline layout bug.)

What I suspect

2D sim + clip-space quads

Compute treats positions as vec2 in clip space and wraps via mod().

Billboard VS uses those clip-space positions directly (no view-projection), so “camera movement” is just how we draw, not true world navigation.

Result: an apparent left?right flow/orbit, independent of any true camera.

Wireframe side-effects

The new wireframe might be:

Sharing descriptor set indices/types incorrectly with particle SSBOs, or

Overwriting/aliasing SSBO memory (VMA allocation mix-up), or

Using the same dynamic state without resetting viewport/scissor post-pipeline bind, causing a skinny 1-pixel column.

Depth state / cull / topology mistakes on the wireframe pipeline can also cause “single vertical line” visuals.

Descriptor set layout and stage flags

Fragment (ray-march) reads positions; ensure stageFlags include FRAGMENT.

All pipelines using set=0 must agree on the exact descriptor set layout (binding 0=positions, binding 1=velocities). Mixing different layouts bound to the same set index is a common trap.

What I want from you
A. Root-cause analysis checklist (with code pointers)

Confirm the current compute shader still uses 2D positions + mod() wrapping and no 3D confinement. If so, identify everywhere in host code that assumes 2D and list the minimal patches to go 3D (vec3 pos/vel).

Audit descriptor set layouts across: compute, mesh, fallback VS, volume frag. Do all pipelines’ VkPipelineLayouts reference a layout that matches the shaders (bindings & stageFlags)? Provide an exact table of set/binding ? type, stages per pipeline.

Check that wireframe VBO/IBO is its own buffer(s) (usage VK_BUFFER_USAGE_VERTEX_BUFFER_BIT/INDEX_BUFFER_BIT) and is not aliasing the SSBO allocations.

Verify dynamic viewport/scissor are set after binding each graphics pipeline (volume, wireframe, particle).

Validate barriers: compute ? mesh/VS (SHADER_WRITE ? SHADER_STORAGE_READ), and compute ? fragment if the volume shader reads positions.

Ensure no pipeline uses a wrong bind point with another pipeline’s layout.

B. Implementation plan (precise & minimal diffs)

Produce patch-style diffs (or code blocks) for these:

Compute confinement in 3D

Switch to vec3 positions/velocities in particles.comp.glsl.

Remove mod() wrapping; implement sphere bounce:

If length(p) > R: project p to R * normalize(p), reflect v with reflect(v, n), then optional restitution & tangential damping.

Add push constants for radius, restitution, friction.

Update main.cpp push constants and SSBO init (z can start at 0).

Add optional sub-step if needed (high speeds tunnelling).

Camera (orbit/pan/zoom)

Add GLFW input: RMB = orbit (yaw/pitch), MMB = pan, wheel = zoom.

Build viewProj = proj * lookAt(camPos, target, up); multiply in shaders (mesh VS, fallback VS).

Replace billboard VS’s clip-space math with world?viewProj transform and screen-aligned quads sized in world units (or keep your mesh shader to generate quads in world space).

Pass inv(viewProj) + cameraPos to the volume shader as you already do, but computed from the real camera.

Wireframe sphere render pass

CPU-generate lines: three great circles (XY/XZ/YZ) with 64 segments each (or a lat/long grid).

Create a separate pipeline: LINE_LIST, depth-test on, depth-write off (or on), basic VS/FS; VS applies viewProj and a radius uniform/push constant.

Bind correct VBO/IBO and draw after volume, before particles.

Descriptor & pipeline sanity

One descriptor set layout for positions/velocities used across all pipelines that need it, with correct stageFlags.

Ensure vkCmdBindPipeline/vkCmdBindDescriptorSets orders are correct per pass.

Barriers & dynamic state

Insert vkCmdPipelineBarrier2 with COMPUTE_SHADER ? FRAGMENT_SHADER when the volume shader reads the SSBO.

Re-issue viewport/scissor after each pipeline bind.

C. Diagnostics you must add (and keep in PR)

Name objects via vkSetDebugUtilsObjectNameEXT.

Print pointer values of pipeline layouts at creation and at bind points (to detect shadowing/lifetime bugs).

Enable validation features: GPU-assisted + Best Practices.

RenderDoc capture with markers bracketed around each pass (Volume, Wireframe, Particles).

A small self-test: toggle confinement off/on at runtime and print % of particles outside radius; must be 0% when on.

D. Deliverables

A branch or patch with changes limited to:

shaders/particles.comp.glsl

shaders/particles_billboard.vert (and/or mesh shader if you choose)

src/main.cpp (push constants, camera, command order, new wireframe pipeline + buffers)

New small shaders for the wireframe (wireframe.vert/.frag)

Build notes: confirm CMakeLists.txt compiles the new shaders and copies SPIR-V to the runtime _shaders dir.

Performance note: FPS before/after at 1M particles; target =5% regression.

A short checklist I can run locally to verify it’s fixed.

Specific questions I need answered (show your working)

Why are the particles forming a vertical strand after wireframe was added?

Is a vertex buffer or descriptor aliasing/overwriting the SSBO?

Are viewport/scissor or depth states causing all geometry to collapse into a skinny region?

Did we bind the wrong pipeline layout or use the wrong bind point? Provide the exact call sequences per pass.

What minimal changes convert the pipeline to proper world-space with a real camera for both the particle path and volume? Provide diffs.

What’s the exact, unified descriptor set layout (set=0) used across compute, mesh/fallback, and volume shaders? Include binding numbers, descriptor types, and stageFlags. If they differ, give a migration plan.

Show the correct barriers between compute ? (mesh/VS + fragment). Provide the exact VkDependencyInfo you’d record.

If we later add Torus/Cube confinement, what are the SDF + normal calculations you recommend, and how would you integrate them (push-constant enum + parameters) without tanking perf?

Provide a RenderDoc triage recipe: which resources and state to inspect to catch this kind of “all points align on a line” bug in 2 minutes.

Acceptance Criteria

Particles advance in 3D, remain within a sphere of radius R, and bounce realistically (no wrapping).

Wireframe sphere renders at the right place/scale; particles never cross it in a steady run (e.g., 60 seconds).

Camera orbit/pan/zoom works; particles are transformed by a view-projection matrix, not clip-space hacks.

Volume pass renders behind and respects barriers; no descriptor validation errors; no layout mismatches.

1M particles =120 FPS on RTX 4060 Ti at 1080p with the wireframe enabled.

You can assume I’ll provide a RenderDoc capture and can test your patch immediately. Please keep changes minimal, include diffs and exact Vulkan calls, and justify each fix.
ChatGPT said:
Thanks for sharing the deep-dive prompt. Before I begin the research, could you confirm if you’d like me to send this directly to the Claude 4.1 code model and analyze its response for you? Or are you looking for independent Vulkan guidance from my side as well?

You said:
claude opus 4.1 is the main ai i'm using and is integrated into my ide, so it would probably be a good idea to keep it claude centric. although i have been using gpt-5 as well which has proved to be much more powerful than either of them on their own. so you could also include vulkan guidance from your side too if possible
ChatGPT said:
Great — I’ll run an in-depth technical investigation focused on your current Vulkan implementation in the PlasmaVK repo. I’ll audit how particle confinement, descriptor sets, pipeline layouts, and rendering passes interact, especially with the new wireframe addition and camera work. I’ll also synthesize Vulkan guidance alongside Claude-compatible patch suggestions and diagnostic tooling advice. I’ll update you with the results shortly.

Research completed in 10m · 17 sources · 11 searches
Diagnosing 3D Particle Confinement and Wireframe Artifacts in Vulkan PlasmaVK

Particle Simulation Issue Analysis and Solution (PlasmaVK)
A. Root-Cause Analysis of Current Behavior
2D Simulation & Wrapping: The compute shader currently treats particle positions and velocities as 2D (using only x and y components) and confines them by wrapping around in the [-1,1] range. In particles.comp.glsl, each particle’s position is updated with a simple Euler step and then wrapped using mod() instead of bouncing
GitHub
. This means when a particle exits one side of the unit square, it re-enters on the opposite side with no velocity inversion, creating the illusion of continuous orbital motion. In practice, this causes particles to stream left-to-right as if the camera were orbiting, because there is no true 3D confinement or collision – just teleportation across boundaries. All particles lie in the plane z=0 (z is never updated
GitHub
), so the motion is effectively 2D. The lack of a 3D volume collision is why particles appear constrained by an invisible flat region.
Billboard Rendering Lacks Camera Transform: The particle rendering shaders currently do not apply any view or projection matrix to transform particle positions from world space to camera space. The fallback vertex shader simply takes the 2D position from the SSBO and outputs it directly as a clip-space position (with a fixed size quad)
GitHub
. This means the “camera” in the current implementation is not moving at all – any camera orbit logic is effectively being faked by rotating the world in the shader (as done in the mesh shader path). In the mesh shader path, a makeshift MVP matrix is constructed on the CPU (just a rotation + scale) and passed as a push constant, but it’s not a true view-projection; there is no perspective division being applied. The result: particles don’t actually move in 3D or respond to camera position – the rendering makes them appear to drift due to the simulated rotation, not because we have an actual movable camera. This is a root cause of the left?right streaming artifact – the shader’s rotation gives the impression of orbiting, but the simulation itself remains in a fixed 2D frame.
Unified Descriptor Set Layout (No Mix-ups): All compute and rendering pipelines use a single descriptor set layout (set index 0) that binds two storage buffers: binding 0 = positions, binding 1 = velocities. This layout is created once and shared across compute, vertex, mesh, and fragment shaders
GitHub
. The descriptor is updated with the position buffer and velocity buffer, and each pipeline’s VkPipelineLayout includes this same set layout. Importantly, the stageFlags for both bindings include VK_SHADER_STAGE_COMPUTE_BIT, VERTEX_BIT, MESH_BIT_EXT, and FRAGMENT_BIT
GitHub
. This means any shader stage in any pipeline can access those buffers. There is no inherent descriptor layout mismatch among the existing passes – e.g., the volume ray-march fragment shader uses binding 0 for positions and was correctly declared with fragment stage access (we see that stageFlags includes FRAGMENT, which covers the volume pass’s use of the position SSBO)
GitHub
. In short, the descriptor set itself is consistent across pipelines and not the cause of the bugs, assuming each pipeline binds it properly. (We will double-check that binding order below.)
Wireframe Pass Side-Effects: The introduction of the wireframe volume outline seems to have introduced a rendering state issue. The “immobilized vertical strand” of particles suggests that after adding the wireframe pass, a large subset of particles appear clumped in a vertical line on screen and do not move. This is most likely due to a viewport/scissor state misconfiguration when drawing the wireframe, rather than an error in the physics. A likely scenario is that the wireframe pipeline was created with a static scissor or viewport (or an incorrect dynamic state setup), causing subsequent geometry to render only in a thin vertical slice of the screen. In Vulkan, if one pipeline has a fixed scissor rectangle (for example, width=1 pixel) and the code doesn’t re-set the dynamic viewport/scissor afterward, the next draws could still be constrained to that 1-pixel-wide region. This would manifest exactly as a “vertical strand” of particles. (The description of a “skinny 1-pixel column” artifact in your notes aligns with this diagnosis.) In other words, all particles were being drawn but clipped to a narrow vertical region due to leftover scissor state. Another possibility – less likely but worth mentioning – is that the wireframe pass may have inadvertently overwritten part of the particle buffer memory or descriptor by misuse. For example, if the wireframe used the same descriptor set but expected a different layout or accidentally bound the vertex buffer incorrectly, it could corrupt the position/velocity data. We should verify that the wireframe uses its own vertex buffer (for the sphere mesh lines) and does not alias the particle SSBO memory. Assuming the wireframe vertex data was allocated with VMA as a separate buffer and bound properly, memory aliasing shouldn’t happen. There were no indications in the code of reuse of the particle SSBO for the wireframe geometry, but this is something to double-check. The far more common cause for a bunch of points collapsing into a line is a scissor/viewport issue.
Pipeline Layout Binding Sequence: Each rendering pass uses the appropriate pipeline layout and descriptor set binding, but it’s worth verifying to rule out any layout-binding mixups:
Compute Pass: Binds compPipe and its layout compLayout, then binds the descriptor set dset at set=0
GitHub
. This is correct (the compute pipeline layout was created with the one descriptor set layout, and we pass the matching descriptor).
Volume Pass: Binds volumePipe and volumeLayout, then binds the same dset with volumeLayout
GitHub
. This is correct usage – the volume pipeline’s layout expects the same set0 (positions/velocities) which we provide. The fragment shader in volume_raymarch.frag reads the position buffer (binding 0) to sample particle positions for the volumetric effect, so it’s crucial that stageFlags included fragment (it does) and that we issued a memory barrier for compute?fragment (we’ll address the barrier shortly).
Particle Pass (Mesh Shader Path): Binds meshPipe and meshLayout, then binds dset with meshLayout
GitHub
GitHub
. The mesh shader uses the position buffer (and possibly velocity) as well, so this is expected.
Particle Pass (Vertex Shader Fallback): Binds gfxPipe with gfxLayout, then binds dset with gfxLayout
GitHub
. The instanced vertex shader reads pos[id] from the SSBO
GitHub
, so again this is correct.
Wireframe Pass: We need to ensure a similar pattern. If the wireframe pipeline has its own pipeline layout (say wireframeLayout), we must bind the correct descriptor set or none at all, depending on whether the wireframe shader uses the SSBOs. Ideally, the wireframe’s vertex shader should not need the particle SSBO at all (it can have its own vertex buffer for line endpoints), so its pipeline layout could omit the descriptor set entirely. In that case, binding the particle descriptor for the wireframe would be unnecessary (and a no-op or potential validation issue if done). If, however, the wireframe pipeline was (perhaps mistakenly) set up to reuse the existing descriptor set layout, then the code might be binding dset to it as well. That wouldn’t by itself cause a visible bug (unused descriptor binding is harmless), but it’s extra work we don’t need. In summary, no obvious pipeline layout binding errors were found in the provided code – each pass binds the descriptor with the matching pipeline layout. The main concern for the wireframe is ensuring it has the right pipeline layout and that we call the right binds (and dynamic states) around it.
Missing Memory Barrier for Fragment Stage: One oversight in the current command flow is the memory barrier after the compute dispatch. The code inserts a barrier to make compute shader writes (to the SSBOs) available to the mesh shader (storage read)
GitHub
. However, the barrier’s dstStageMask does not include the fragment stage, even though the volume fragment shader also reads the position buffer. Currently it is:
mem.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
mem.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
mem.dstStageMask = VK_PIPELINE_STAGE_2_MESH_SHADER_BIT_EXT;
mem.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
This covers compute ? mesh/vertex, but not compute ? fragment. If the volume pass runs in the same frame, the fragment shader could sample outdated or partially written position data (especially on GPUs with separate compute/graphics queues or with relaxed ordering). In a single-command-buffer scenario, the execution order guarantees the compute dispatch happens before the draws, but without a memory barrier, the compute writes might still reside in caches and not be visible to the fragment stage. This could lead to subtle artifacts in the volumetric effect (e.g. using last frame’s or partial positions). It likely isn’t the cause of the “vertical strand” bug (that’s almost certainly the scissor issue), but it is a correctness issue we need to fix. We’ll update the barrier to include VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT (and also cover the vertex shader when mesh shaders are not used).
Summary: The core problems are that the simulation is confined to 2D with wraparound and no real collision handling, and the rendering doesn’t use a real camera transform. The wireframe pass introduced a new bug, almost certainly due to not resetting dynamic state or using an improper state, leading to the vertical line of particles. Descriptor layouts and binding usage seem consistent across passes, but we will maintain vigilance when adding the wireframe to ensure no misuse. Finally, a missing memory barrier for the fragment stage needs correction to integrate the volumetric pass properly.
B. Implementation Plan and Proposed Changes
1. Implement True 3D Confinement and Bounce in Compute Shader
We will upgrade the particle simulation to three dimensions and replace the wraparound with physically plausible collisions against a containing volume (starting with a sphere of radius R). Key changes in shaders/particles.comp.glsl:
Use vec3 for positions/velocities: Currently each particle’s data is in a vec4 but only xy are used (z is always 0, w may be a dummy). We will treat xyz as the 3D position or velocity, and use w only if needed for padding or an extra property. The compute shader will operate on vec3 positions and velocities (stored in the existing vec4 slots). Initially, we can ignore the w component or use it to store something like an “alive” flag if needed (not required here except to keep 16-byte alignment).
Remove mod() wrapping: Instead of teleporting particles with mod, we detect when a particle goes out of bounds and respond with a bounce. For a spherical volume, this means if length(p) > R (particle is outside the sphere of radius R), we reflect its trajectory.
Sphere collision response: When a particle crosses the sphere boundary:
Project it onto the sphere surface: We find the outward normal n = normalize(p) (pointing from sphere center to the particle). We clamp the particle’s position to the sphere surface by setting p = n * R. This places the particle exactly on the boundary.
Reflect velocity: We reflect the velocity vector v about the normal n. In GLSL, reflect(v, n) gives the reflection of v against a plane with normal n, effectively reversing the component of v along n. This simulates an elastic collision with the sphere surface.
Apply restitution: To make the bounce “lossy” or control elasticity, we multiply the reflected velocity by a restitution coefficient (e.g., 0.9 for a slight bounce energy loss, or 1.0 for a perfectly elastic bounce). We’ll make this a push constant so it’s tunable (pc.restitution).
Apply friction (tangential damping): Optionally, to simulate friction against the surface, we can damp the component of velocity tangent to the surface. One approach: after reflecting, project the velocity into normal and tangential components: v_n = dot(v, n)*n (normal component) and v_t = v - v_n (tangential). We can then reduce the tangential component by a friction factor, e.g. v_t *= (1 - friction), where friction in [0,1] is another parameter (pc.friction). For example, friction=0.2 would retain 80% of tangential speed on each bounce. Then recombine: v = v_n + v_t. This will make particles lose some tangential velocity upon collision, simulating a sliding or sticky bounce. If friction is 0, the bounce is purely elastic with no tangential loss.
(Alternatively, a simpler model is to just scale the entire velocity by a factor on collision to simulate energy loss, but the above gives more control.)
Push constants for volume parameters: We will extend the push constant structure for the compute shader. Currently it has { float dt; uint count; } (8 bytes)
GitHub
. We will replace count with the new parameters (since the shader can derive count from gl_NumWorkGroups * local_size_x or we keep it if needed, but it’s not strictly necessary to pass as push constant). For example:
layout(push_constant) uniform PC {
    float dt;
    float radius;
    float restitution;
    float friction;
} pc;
This is 16 bytes, which is within available push constant limits. We’ll supply radius (R), restitution, and friction from the CPU each frame (these can be constant or even compile-time for now, but push constants make them easy to tweak).
Global damping: We will keep the small damping factor on velocity each step (v *= 0.999 or so) to prevent particles from accelerating indefinitely or to generally stabilize the system. This simulates a tiny drag in the environment. We can leave this as a hardcoded factor or also expose it as a constant if desired.
Time step control: We continue to use pc.dt (delta time) from the CPU. Ensure the host is setting dt each frame (it is – they compute it each loop).
Update host code for push constants: In src/main.cpp, when we prepare the compute push constant data, we now need to send 16 bytes instead of 8. For example:
struct { float dt, radius, restitution, friction; } PCc;
PCc.dt = dt;
PCc.radius = 1.0f;      // example radius
PCc.restitution = 1.0f; // perfectly elastic
PCc.friction = 0.0f;    // no tangential friction
vkCmdPushConstants(cmd, compLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PCc), &PCc);
We will also adjust the pipeline layout creation for compLayout to specify a push constant range of 16 bytes (instead of the old 8 bytes) when creating the compute pipeline layout
GitHub
.
Initialize particles in 3D: We should give particles an initial z-position (and possibly z-velocity) so they occupy a 3D volume, not a flat disk. We can, for example, sample z from a uniform distribution in [-0.9, 0.9] similar to x and y. Another approach is to generate initial positions inside a sphere of radius ~0.9 by rejection sampling or spherical coordinates. A simple strategy: generate x,y,z independently in [-0.9,0.9] and if the point lies outside radius 0.9, discard and re-sample (or clamp it to surface). Given 1M particles, rejection might be mildly expensive at startup, but still fine. Even simpler: set z=0 initially (as it was) for now – that will effectively start them in a thin disk, but as soon as any velocity has a z component (which we can also introduce), they will spread out. Let’s at least initialize velocities with a small random z-component. In main.cpp, where velocities are initialized
GitHub
, set v[4*i+2] = V(rng) (a small random between -0.05 and 0.05, similar to x and y) instead of 0.0f. And for positions, you could initialize z to 0 as before or give it a tiny random offset too. To really fill the volume, you might sample z from the same distribution as x,y. We must be careful that no particle starts outside the radius – if we keep positions in [-0.9,0.9] on each axis, the farthest distance could be ~v3*0.9 ˜ 1.56 which is outside a unit sphere. If we plan R = 1.0, some initial particles would immediately get clamped in. To avoid that, we can initially pick points in a cube of side 1.8 and then clamp any that lie outside R=1.0 onto the sphere surface (or simply ensure R large enough to enclose the initial distribution). Perhaps easier: use R = 1.0 and initialize positions in [-0.8,0.8] for each axis to be well inside. This ensures a margin so the initial state has no collisions. We will document the chosen approach (say, R=1.0, initial positions ~U(-0.8,0.8) for x,y,z).
Sub-stepping for fast particles (optional): If a particle’s velocity is so high that it could cross the boundary between time steps, a single-step collision handling could miss the boundary and not reflect properly (tunneling through). For our scenario (1M particles, presumably moderate velocities), this is likely not a big issue. We can mention that if dt is large or velocities high, one might implement a loop that sub-divides the step or iteratively resolves if length(p) > R+... multiple times. But given the small random velocities (±0.05) and dt on the order of maybe 1/60s, particles won’t travel more than a tiny fraction of the volume per frame. We can skip this complexity unless needed later.
Diff snippet for particles.comp.glsl: Below is how the shader’s main loop will look after modifications (comments indicate new vs old):
// OLD push_constant layout (2D):
// layout(push_constant) uniform PC { float dt; uint count; } pc;

// NEW push_constant layout (3D + volume params):
layout(push_constant) uniform PC {
    float dt;
    float radius;
    float restitution;
    float friction;
} pc;

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= /*pc.count*/ gl_WorkGroupSize.x * gl_NumWorkGroups.x) return; 
    // ^ can remove count and just ensure dispatch covers all particles

    vec3 p = pos[i].xyz;
    vec3 v = vel[i].xyz;

    // Integrate motion
    p += v * pc.dt;

    // Sphere collision detection
    float R = pc.radius;
    if (dot(p, p) > R*R) {              // if outside sphere
        vec3 n = normalize(p);          // surface normal at collision point
        p = n * R;                      // clamp position to sphere surface
        // Reflect velocity on surface
        v = reflect(v, n);
        // Apply restitution (bounce energy loss)
        v *= pc.restitution;
        // Apply friction (damp tangent component)
        vec3 v_n = dot(v, n) * n;       // normal component
        vec3 v_t = v - v_n;             // tangential component
        v = v_n + v_t * (1.0 - pc.friction);
    }

    // Global damping (air drag)
    v *= 0.999f;

    pos[i] = vec4(p, 1.0);
    vel[i] = vec4(v, 0.0);
}
This change will ensure particles remain within a sphere of radius pc.radius (no more escaping or wrapping) and bounce naturally. By tuning pc.restitution and pc.friction, we can control how “bouncy” and “sliding” the collisions are. For initial testing, you might use restitution = 1.0 and friction = 0.0 to simulate perfectly elastic, frictionless billiard-ball-like bounces off the sphere. Later, you can play with values (e.g., restitution 0.9, friction 0.2) to see more dissipative behavior. We will update the host code to set these push constant values each frame (or once if constant). Additionally, update the descriptor or pipeline layout if needed: since we aren’t changing the descriptor bindings, the descriptor set remains as is. Only the push constant size for the compute pipeline layout changes (from 8 to 16 bytes).
2. Introduce a Proper Camera (Orbit/Pan/Zoom) with View-Projection Transform
We will implement a real camera system so we can orbit around the particle volume, pan, and zoom, with the particles and wireframe correctly projected. This involves both input handling and mathematical transforms:
Camera Parameters: We define a camera position, a focal point (target) and an up vector. For an orbit camera, the target is typically the center of the volume (e.g., the origin). We can store spherical coordinates for the camera or angles:
cameraYaw (rotation around the vertical Y axis),
cameraPitch (rotation up/down),
cameraDistance (radius of orbit – how far the camera is from the target).
cameraTarget (a 3D point to look at, initially the origin (0,0,0)).
For example, start with cameraYaw = 0°, cameraPitch = 0° (looking from positive X axis or so), and cameraDistance = 2.5 (so the camera is 2.5 units from the origin – if the sphere radius is 1, this gives a good view).
GLFW Input Controls: We’ll use GLFW to capture mouse and scroll input.
Orbit (RMB drag): When the right mouse button is held, we interpret mouse movement (dx, dy) as changes in yaw and pitch. For instance, cameraYaw += dx * sensitivity, cameraPitch += dy * sensitivity. A small sensitivity (e.g., 0.3 degrees per pixel) will do. Clamp cameraPitch to avoid flipping (e.g., between -89° and +89° so we don’t cross the poles and invert up vector).
Pan (MMB drag): Panning moves the target point within the view plane. This is a bit more involved: one way is to translate the camera target by an amount proportional to mouse movement and distance. We can compute a right vector and up vector for the camera (in world space) and move the target opposite to camera motion. For example, if the user drags right with MMB, we shift the target right relative to the camera by some factor. Specifically: if dx, dy are mouse deltas, define a pan speed (like 0.002 * distance). Then do cameraTarget += -dx * panSpeed * cameraRight + dy * panSpeed * cameraUp. (Note the signs: moving mouse right should move the scene target right relative to camera, which means move the cameraTarget left in world to compensate).
Zoom (Mouse wheel): On scroll, adjust cameraDistance. For example, cameraDistance *= 0.95^scrollDelta or simply cameraDistance -= scrollDelta * zoomSpeed. We must clamp this to some min and max (e.g., min ~0.5 so we don’t go inside the sphere, max maybe 10 or whatever is reasonable for overview).
In code, we can use GLFW callbacks or poll within the loop:
glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED); // if capturing
// In the main loop:
if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS) {
    double xpos, ypos;
    glfwGetCursorPos(window, &xpos, &ypos);
    double dx = xpos - lastMouseX;
    double dy = ypos - lastMouseY;
    cameraYaw   += dx * 0.3f;
    cameraPitch += dy * 0.3f;
    cameraPitch = std::clamp(cameraPitch, -89.0f, 89.0f);
}
if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_MIDDLE) == GLFW_PRESS) {
    // Compute right and up vectors for camera
    glm::vec3 camDir = glm::normalize(cameraTarget - cameraPos);
    glm::vec3 worldUp(0,1,0);
    glm::vec3 camRight = glm::normalize(glm::cross(worldUp, camDir));
    glm::vec3 camUp    = glm::normalize(glm::cross(camDir, camRight));
    cameraTarget += (-dx * panSpeed * camRight) + (dy * panSpeed * camUp);
}
// Scroll callback can update cameraDistance
(We would retrieve dx, dy from cursor position differences; lastMouseX/Y updated each frame when using raw input mode, etc. The exact integration with your loop will depend on how you set up event callbacks or polling.)
Compute View-Projection Matrix: Each frame, after updating the camera parameters from input, we compute a 4×4 view-projection matrix. We can use GLM (since you already include GLM in other parts, if available) or manual math:
Camera Position: Convert spherical coords (yaw, pitch, distance) to Cartesian. Assuming yaw=0 at +X axis, pitch=0 at horizontal plane, for example:
float yawRad   = glm::radians(cameraYaw);
float pitchRad = glm::radians(cameraPitch);
glm::vec3 camPos;
camPos.x = cameraTarget.x + cameraDistance * cos(pitchRad) * cos(yawRad);
camPos.y = cameraTarget.y + cameraDistance * sin(pitchRad);
camPos.z = cameraTarget.z + cameraDistance * cos(pitchRad) * sin(yawRad);
This gives camPos, the camera’s world coordinates.
View Matrix: Use glm::lookAt(camPos, cameraTarget, upVector) where upVector = (0,1,0) if pitch is not ±90. This produces the view matrix (transforms world to camera space). If not using GLM, we can construct it by building the camera basis:
forward = normalize(cameraTarget - camPos) (direction camera looks).
right = normalize(cross(forward, worldUp)).
up = cross(right, forward) (recompute up to ensure orthogonal).
Then form a 4x4 matrix where the rotation part is { right, up, -forward } as columns (or rows depending on convention) and translation part is -camPos·(basis), etc. But using GLM is less error-prone.
Projection Matrix: We choose a perspective projection. For a typical view, 45° field of view, aspect ratio = width/height of the framebuffer, near plane ~0.1, far plane ~ (maybe 100 or whatever covers the distance). Using GLM:
glm::mat4 proj = glm::perspective(glm::radians(45.0f), aspect, 0.1f, 100.0f);
Note: GLM’s perspective gives a matrix that expects a column-vector convention and a depth range of [-1,1]. Since Vulkan’s clip space is also [-1,1] for Z, this is fine. We just need to ensure the Y coordinate isn’t flipped (GLM by default does OpenGL convention where +Y is up in NDC, which matches our usage since we haven’t inverted Y).
Combine ViewProj: glm::mat4 viewProj = proj * view;.
Pass to shaders: We will send this matrix (16 floats) to the particle render shaders (both mesh and vertex pipeline) and the wireframe pipeline via push constants. We already decided on push constant for compute; for graphics, we can have a separate push constant block. Currently, particles_billboard.vert uses a push constant with just float size and uint offset
GitHub
. We will expand that to:
layout(push_constant) uniform PC {
    mat4 viewProj;
    float pointSize;
} pc;
We drop the offset (assuming we always start at 0 index; if needed, we can keep an offset or just always use 0). The pointSize will represent the half-size of the billboard quad in world units. In the old code it was a clip-space half-size, but now we want it in world space (say our particles represent something like 0.02 units in radius in world). We can use the same numeric value as before (e.g., 0.01) but now interpret it as world-space. We will adjust how we apply it below.
Billboard Facing and Sizing: Ensuring the quads face the camera and have consistent size in world units:
In the vertex shader, after we transform the particle’s center to clip space, we cannot simply add a fixed offset to gl_Position as we did in 2D, because that offset needs to be oriented toward camera right/up directions and also respect perspective. The approach:
Option A: Compute the corner offsets in camera space or screen space.
Transform the particle’s world position to view space (multiply by just the view matrix).
In view space, the camera is at origin looking down -Z. So the axes in view space correspond to camera’s left-right (X) and up-down (Y). This means in view space, a billboard quad’s corners offset by (±size, ±size, 0) will be aligned with the camera plane.
So we can take the particle center in view space, add corner.x * pointSize to the view-space X coordinate and corner.y * pointSize to the view-space Y coordinate, then project that to clip.
However, doing this properly in the vertex shader requires us to have both view and projection matrices separate, or an inverse projection to go from clip to view. It might be simpler to do everything in world space using camera basis vectors:
Option B (preferred): Use camera right and up vectors passed from the CPU:
We can compute cameraRight and cameraUp in world space on the CPU (from the view matrix or from the spherical angles).
cameraRight = normalize(cross(camDir, worldUp)) where camDir = normalize(cameraTarget - camPos).
cameraUp = normalize(cross(cameraRight, camDir)) (this ensures orthonormal basis).
Pass these as part of the push constants (two vec3s). If using 16-byte alignment, we’ll pack them as vec4s or pad accordingly:
layout(push_constant) uniform PC {
    mat4 viewProj;
    vec4 camRight;  // .xyz used, .w padding
    vec4 camUp;     // .xyz used, .w padding
    float pointSize;
} pc;
This totals 16 (mat4) + 4+4 (two vec4) + 1 (float) = 25 floats (~100 bytes), which is within Vulkan’s minimum 128-byte push constant limit.
In the vertex shader, we do:
uint id = gl_InstanceIndex;  // particle index
vec3 worldPos = pos[id].xyz;
vec3 right = pc.camRight.xyz;
vec3 up    = pc.camUp.xyz;
// corner from 0/1 bits:
vec2 corner = vec2((gl_VertexIndex & 1u) != 0 ? 1.0 : -1.0,
                   (gl_VertexIndex & 2u) != 0 ? 1.0 : -1.0);
// Compute world-space vertex position of this corner
vec3 worldCornerPos = worldPos 
                     + right * (corner.x * pc.pointSize) 
                     + up    * (corner.y * pc.pointSize);
// Project to clip space
gl_Position = pc.viewProj * vec4(worldCornerPos, 1.0);
pc.vUV = corner * 0.5 + 0.5; // pass UV for fragment (unchanged)
This way, each quad is oriented such that one axis of the quad lies along camera right and the other along camera up, meaning it always faces the camera. The size on screen will vary with distance (perspective correct), because we’re moving the corner in world space by a fixed world length. A particle twice as far away will yield almost the same worldCornerPos difference but when projected it will appear smaller by the perspective division. This fulfills “screen-aligned quads sized in world units.”
We’ll implement the above in the particles_billboard.vert shader. This replaces the old method where corner * pc.size was added directly to clip coords
GitHub
.
Note: We must remove the usage of gl_InstanceIndex + pc.offset (we can just use gl_InstanceIndex since we aren’t implementing an offset for subsets – presumably not needed unless we draw a subset of particles).
Also ensure the pipeline’s input assembly is still triangle strip (it is, unchanged) and vertex input is none (same as before). The shader now uses push constants of ~100 bytes, so we must update the pipeline layout for the graphics pipeline to push constant range = 100 and stageFlags = VERTEX (since we use it in vertex shader).
Apply to Mesh Shader: The mesh shader path can be updated similarly. The mesh shader currently expects a push constant with (mat4 + vec2 viewport)
GitHub
. We will modify it to accept the full viewProj matrix (and possibly camRight/camUp, though we could also calculate right/up in the mesh shader by deriving from the viewProj – but passing them is easier and consistent). We can mirror the approach:
Pass the same viewProj, camRight, camUp, and pointSize to the mesh shader via push constants (adjust pcMesh.size etc. accordingly).
In the mesh shader code (which generates vertices for each particle), for each particle we can compute the four corner positions in clip space similarly: start from world position, offset by ±right/±up * size, then multiply by viewProj to get clip coordinates.
Because mesh shaders allow us to generate the whole quad in one invocation, this is straightforward and similar to the vertex shader logic above, just done in the mesh shader’s task output to vertices.
By doing this, the mesh shader will produce identical results to the vertex shader path, but with potentially better performance at high particle counts (mesh shader can eliminate the instancing overhead).
We will ensure the mesh pipeline’s push constant range is updated (it was defined as sizeof(mat4)+sizeof(vec2) = 68 bytes
GitHub
, we will increase it to, say, 100 bytes as well). The pipeline layout for mesh will be recreated to include the new push constant size.
For now, to keep changes minimal, I will focus on getting the vertex shader path correct (since either path can be used). The mesh shader adjustments are analogous. If mesh shaders are primarily used on your target GPU (RTX 4060 Ti supports them, and your code enables them by default if available), we should definitely apply these changes to the mesh shader as well.
Update Host Code for Push Constants (Graphics): In src/main.cpp, when binding the particle graphics pipeline (whether mesh or vertex), we now need to push the camera matrices. We will compute viewProj as described and also camRight and camUp on the CPU. For example, using glm:
// After updating cameraYaw, cameraPitch, cameraDistance, cameraTarget from input:
glm::vec3 camPos = cameraTarget + // spherical to Cartesian as above
glm::mat4 view = glm::lookAt(camPos, cameraTarget, glm::vec3(0,1,0));
float aspect = float(extent.width) / extent.height;
glm::mat4 proj = glm::perspective(glm::radians(45.0f), aspect, 0.1f, 100.0f);
glm::mat4 viewProj = proj * view;
// Compute camRight and camUp in world space:
glm::vec3 camDir   = glm::normalize(cameraTarget - camPos);
glm::vec3 camRight = glm::normalize(glm::cross(camDir, glm::vec3(0,1,0)));
glm::vec3 camUp    = glm::normalize(glm::cross(camRight, camDir));
// Prepare push constant data for graphics
struct GraphicsPC {
    glm::mat4 viewProj;
    glm::vec4 camRight;
    glm::vec4 camUp;
    float pointSize;
} pcData;
pcData.viewProj = viewProj;
pcData.camRight = glm::vec4(camRight, 0.0f);
pcData.camUp    = glm::vec4(camUp, 0.0f);
pcData.pointSize = 0.01f; // world-space half-size of particle quad
vkCmdPushConstants(cmd, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pcData), &pcData);
The above assumes pipelineLayout is either gfxLayout or meshLayout depending on which pipeline we bound. We’ll do this in both the mesh and fallback cases. The value 0.01 for point size can be adjusted; it’s the radius of the quad in world units. If particles appear too small or large relative to the view, tweak this value. Note: We should remove the old push constant usage where it was just {size, offset}
GitHub
 and the instanced draw call. We will replace it with the new struct as shown and adjust the draw call:
For instanced (vertex shader) path, previously we did vkCmdDraw(cmd, 4, PARTICLE_COUNT, 0, 0) (4 vertices, N instances)
GitHub
. However, in the new approach, we actually use the instance ID in the shader and still draw instanced. That draw call can remain the same (4 vertices per instance, instance count = N). We did not change that fundamental approach in the VS; we only changed how the vertex positions are computed.
We must verify that using gl_InstanceIndex with instancing still works when we push a 100-byte constant – it should. The pipeline still has instancing enabled (set by that draw call).
In the earlier documentation you had, there was an issue noted that the shader expected non-instanced drawing (with 4*N vertices) vs instanced. However, since we reverted to the instanced method, we keep it consistent: we will continue to draw instanced and use gl_InstanceIndex. (This matches the current shader’s expectation). So vkCmdDraw(cmd, 4, PARTICLE_COUNT, 0, 0) remains correct if the vertex shader uses gl_InstanceIndex. Indeed in our modified shader, we still use gl_InstanceIndex. So that’s fine.
With a proper view-projection matrix in place, the particles will actually appear in perspective. You can orbit around the sphere with the right mouse, pan with middle, and zoom with scroll, and the particle cloud and wireframe sphere will respond correctly. Particles will no longer always stream left-right; instead the direction they move on screen will depend on your viewing angle, as expected in 3D. This addresses the camera part of the problem.
3. Add Wireframe Sphere Rendering (Volume Outline)
We will render a wireframe representation of the active volume (sphere) so you can visually confirm particles are confined. The approach:
Geometry Generation: We’ll generate line segments approximating a sphere wireframe. A simple method is to draw three great circles: one in the X-Y plane (equator), one in Y-Z, and one in X-Z. This gives a rough wireframe sphere outline. For a smoother sphere outline, we could draw multiple latitude/longitude lines, but three circles are often sufficient to convey a spherical boundary.
For each circle, choose a resolution (e.g., 64 segments). We create a list of points on the circle.
Circle in X-Y plane: Points: (R*cos?, R*sin?, 0) for ? from 0 to 2p.
Circle in Y-Z plane: (0, R*cos?, R*sin?).
Circle in X-Z plane: (R*cos?, 0, R*sin?).
We will create a CPU array of vertices for these. For example, 64 segments means 65 points (repeating the first at end) if using a line strip. If using line list, it would be 128 points with each adjacent pair making a segment.
We will likely use VK_PRIMITIVE_TOPOLOGY_LINE_STRIP with primitive restart to draw all three circles in one go (using an index buffer with an 0xFFFF restart delimiter between circles), or simply call vkCmdDraw for each circle separately. To keep it simple, we can do separate draws for each circle and avoid needing an index buffer or primitive restart.
The total number of vertices is small (3 * 64 ˜ 192). The memory overhead is trivial. We’ll allocate a small vertex buffer for these line vertices.
For example, in code:
std::vector<glm::vec3> wireframeVertices;
int segments = 64;
// XY circle
for(int i=0;i<=segments;i++){
    float theta = 2 * M_PI * float(i) / segments;
    wireframeVertices.push_back({ R*cos(theta), R*sin(theta), 0.0f });
}
int xyCount = wireframeVertices.size();
// YZ circle
for(int i=0;i<=segments;i++){
    float theta = 2*M_PI*float(i)/segments;
    wireframeVertices.push_back({ 0.0f, R*cos(theta), R*sin(theta) });
}
int yzCount = wireframeVertices.size() - xyCount;
// XZ circle
for(int i=0;i<=segments;i++){
    float theta = 2*M_PI*float(i)/segments;
    wireframeVertices.push_back({ R*cos(theta), 0.0f, R*sin(theta) });
}
int xzCount = wireframeVertices.size() - (xyCount+yzCount);
// Now wireframeVertices contains all points.
We actually might not even need to repeat the first point if we draw with line strip and then break; but repeating ensures closure if drawn alone.
Buffer Allocation: Create a VkBuffer for these vertices with usage VK_BUFFER_USAGE_VERTEX_BUFFER_BIT. Using VMA, something like:
Buffer wireframeVBO;
VkBufferCreateInfo vbInfo{...};
vbInfo.size = wireframeVertices.size() * sizeof(glm::vec3);
vbInfo.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
VmaAllocationCreateInfo allocInfo{};
allocInfo.usage = VMA_MEMORY_USAGE_CPU_TO_GPU; // or GPU only, but CPU_TO_GPU since we'll fill from CPU
vmaCreateBuffer(allocator, &vbInfo, &allocInfo, &wireframeVBO.buf, &wireframeVBO.alloc, &wireframeVBO.info);
// Map and copy data:
void* data;
vmaMapMemory(allocator, wireframeVBO.alloc, &data);
memcpy(data, wireframeVertices.data(), vbInfo.size);
vmaUnmapMemory(allocator, wireframeVBO.alloc);
This allocates and fills the vertex buffer with the sphere line points.
Wireframe Shaders: We need a simple vertex and fragment shader for the wireframe:
Vertex Shader (wireframe.vert): This will take the vertex positions (which are in world space, assuming we generated coordinates centered at origin) and transform them by the view-projection matrix to clip space. If we generated the vertices at radius R already (i.e., positions already scaled by R), we don’t even need to supply R separately – they’re in the buffer. However, if we want to be flexible (e.g., draw other volumes like cube later by regenerating data), we could also pass R as a uniform. But since we likely will regenerate geometry for different shapes, let’s keep it simple: assume the buffer was built for the current volume dimensions.
The vertex shader will have:
#version 460
layout(location=0) in vec3 inPos;        // vertex position in world space
layout(push_constant) uniform PC {
    mat4 viewProj;
} pc;
void main() {
    gl_Position = pc.viewProj * vec4(inPos, 1.0);
}
That’s it – we multiply by the same camera matrix we computed.
Fragment Shader (wireframe.frag): We can output a constant color for the lines, e.g., white or bright green for contrast. Also possibly an alpha < 1 for transparency if desired (blending already enabled for particles/volume, but we might render lines without blending since they’re distinct).
#version 460
layout(location=0) out vec4 outColor;
void main() {
    outColor = vec4(1.0, 1.0, 1.0, 1.0);  // solid white lines
}
We can refine the color (maybe tie it to volume type or something) later.
We will compile these to SPV and include them in the build (update shaders/CMakeLists.txt to add wireframe.vert and wireframe.frag if using a shader build system).
Pipeline Creation for Wireframe: In src/main.cpp, create a graphics pipeline for the wireframe:
Shader stages: load the wireframe.vert.spv and wireframe.frag.spv into shader modules. (Similar to how fullscreenVert and volumeFrag are loaded
GitHub
).
Vertex input: We do have vertex buffer data now (positions), so we need to define a vertex input binding. This is unlike the particle pipeline which had no vertex attributes. For the wireframe:
Binding 0: rate = per-vertex, stride = 3×float = 12 bytes.
Attribute 0: location=0, format = VK_FORMAT_R32G32B32_SFLOAT, offset 0.
We will create a VkPipelineVertexInputStateCreateInfo with these (binding desc and attribute desc).
Input assembly: topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP (or LINE_LIST if we prefer). I will choose LINE_LIST for simplicity of not dealing with closing the loop (we can generate each segment explicitly). Actually, since we already duplicated the first vertex for closure in the data, using LINE_STRIP is straightforward. But if we separate draws per circle, we can use LINE_STRIP for each circle without needing primitive restart. We’ll likely do multiple draws anyway, so LINE_STRIP is fine.
Rasterizer: set polygonMode = VK_POLYGON_MODE_FILL or VK_POLYGON_MODE_LINE? We are drawing lines primitives, so polygonMode can remain FILL (it’s irrelevant for line primitives, polygon mode matters for filled polygons). We do want them rasterized as lines, which is implicit when using line topology. We should set lineWidth = 1.0f (which we do; but note: if we ever wanted thicker lines, we’d need to enable wideLines feature and set lineWidth dynamically. Probably 1px lines are fine).
Cull mode: none (doesn’t matter for lines).
Depth testing: This is an important choice. If we had a depth buffer, enabling depth test for the wireframe would occlude the far side of the sphere by particles or by itself properly. Currently, we have no depth buffer in the pipeline (we never created a depth attachment for the dynamic rendering; we only had color). If we want correct layering of lines and particles, we might consider adding a depth attachment and doing depth testing. However, adding a depth buffer for 1M particles might impact performance (though mostly it’s fill rate bound, and they are blending anyway so depth test might not cull many fragments because all particles are translucent or could be drawn anyway).
To keep things simple and avoid the overhead, we can render the wireframe with depth test disabled for now. That means the sphere outline will always be drawn over the volume background, and then the particles will be drawn on top of the lines (since we draw lines first then particles). This will make the sphere appear as a full wireframe outline even if some particles are in front of parts of it. It might not be visually ideal (if a particle is in front, ideally it should obscure the line behind it), but because the particles are alpha blended and not super opaque, you might still see the lines through them anyway. We can refine this after verifying basic functionality.
If you prefer, we can enable depth test for the wireframe lines and introduce a depth buffer. If doing so, we’d need to:
Create a depth image for the swapchain size (e.g., VK_FORMAT_D32_SFLOAT).
Include a VkRenderingInfo.pDepthAttachment in vkCmdBeginRendering.
Clear depth each frame.
Set wireframe and particle pipelines’ depth-stencil state: depthTestEnable = VK_TRUE, depthWriteEnable = appropriate (for lines, we might do write disabled so they don’t occlude particles; for particles, probably write enabled if we want correct particle overlapping? But particles are blended, so sorting issues arise; perhaps better to leave particles blending without depth writes – this is a complex topic: transparent particles typically don’t write depth and you order them back-to-front or use OIT. We are not doing sorted rendering, they just blend in any order which approximates some effect).
For simplicity, I will not introduce a depth buffer in this patch. We will draw wireframe first, then particles. This way, all particles (regardless of depth) will appear on top of the wireframe. Given the nature of a translucent particle cloud, this might be acceptable. We can revisit this if needed (the acceptance criteria doesn’t explicitly demand correct occlusion, just that it’s at the right place/scale).
Color blending: We can use a simple opaque line (blend disabled or enable with pre-multiplied alpha = 1, but since outColor alpha=1, it’s the same either way). To avoid any unintended transparency, we can turn off blending for the wireframe pipeline (colorWriteMask all, blendEnable = VK_FALSE). The lines will then render in the solid color provided. This won’t interfere with the particle blending done later because each pipeline has its own blend state. It’s fine for the lines to be solid.
Dynamic state: We must ensure the wireframe pipeline uses dynamic viewport and scissor, just like the others, to avoid the bug we saw. So add VK_DYNAMIC_STATE_VIEWPORT and SCISSOR in a dynamic state create info and include it in the pipeline create info (just as with the other pipelines
GitHub
GitHub
). If previously we forgot, this is the fix. With dynamic state enabled, we rely on the vkCmdSetViewport/Scissor(cmd,0,1,...) calls we already do at the start of rendering
GitHub
 to apply to this pipeline as well.
Pipeline Layout: The wireframe shaders only need a push constant for the viewProj matrix (16 floats, 64 bytes). We can create a new descriptor set layout for wireframe if we wanted to pass anything via UBO, but we have none. So the simplest is: pipeline layout with no descriptor sets and a push constant range of 64 bytes for vertex stage. Alternatively, we could reuse the existing descriptor set (set0 with pos/vel) in the layout just to keep all pipelines using set0 (even though wireframe vert doesn’t use it). There’s no harm in that, but it’s cleaner to not include unused sets. I’ll opt to not include it (setLayoutCount=0). So:
VkPushConstantRange pcRange{};
pcRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
pcRange.offset = 0;
pcRange.size = sizeof(float)*16;
VkPipelineLayoutCreateInfo plCI{...};
plCI.setLayoutCount = 0;
plCI.pushConstantRangeCount = 1;
plCI.pPushConstantRanges = &pcRange;
VK_CHECK(vkCreatePipelineLayout(device, &plCI, nullptr, &wireframeLayout));
If for some reason we want to reuse the common descriptor set (say, to pass radius via a UBO instead of baking it in vertices), we could set setLayoutCount=1 with setLayout (same as others) and then bind dset. But as decided, it’s not needed.
Pipeline Creation: Similar to others:
VkPipelineShaderStageCreateInfo wfStages[2] = { wfVertStageInfo, wfFragStageInfo };
VkPipelineVertexInputStateCreateInfo vis{...}; // with our binding & attribute
VkPipelineInputAssemblyStateCreateInfo ia{...}; ia.topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
VkPipelineRasterizationStateCreateInfo rs{...}; rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.lineWidth = 1.0f;
VkPipelineDepthStencilStateCreateInfo dsState{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
dsState.depthTestEnable = VK_FALSE;
dsState.depthWriteEnable = VK_FALSE;
// (If we had a depth buffer and wanted depth test, set Enable=VK_TRUE etc.)
VkPipelineColorBlendAttachmentState cbAtt{...}; 
cbAtt.colorWriteMask = 0xF; cbAtt.blendEnable = VK_FALSE;
VkPipelineColorBlendStateCreateInfo cb{...}; cb.attachmentCount = 1; cb.pAttachments = &cbAtt;
VkPipelineViewportStateCreateInfo vp{...}; vp.viewportCount=1; vp.scissorCount=1;
VkDynamicState dynStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
VkPipelineDynamicStateCreateInfo dyn{...}; dyn.dynamicStateCount = 2; dyn.pDynamicStates = dynStates;
VkGraphicsPipelineCreateInfo pipeInfo{...};
pipeInfo.stageCount = 2;
pipeInfo.pStages = wfStages;
pipeInfo.pVertexInputState = &vis;
pipeInfo.pInputAssemblyState = &ia;
pipeInfo.pViewportState = &vp;
pipeInfo.pRasterizationState = &rs;
pipeInfo.pMultisampleState = &ms;           // reuse ms from earlier (1 sample, no MSAA)
pipeInfo.pDepthStencilState = &dsState;
pipeInfo.pColorBlendState = &cb;
pipeInfo.pDynamicState = &dyn;
pipeInfo.layout = wireframeLayout;
pipeInfo.pNext = &renderInfo;               // use same dynamic rendering format info (swapchain format)
VK_CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipeInfo, nullptr, &wireframePipe));
That creates the wireframe pipeline.
Command Buffer Integration: We will insert the wireframe draw calls in the command buffer after drawing the volume (background) but before drawing the particles. The rendering order will be:
BeginRendering (color attachment).
If volume enabled, draw volume fullscreen pass (background plasma).
Bind wireframe pipeline and draw sphere lines.
Bind particle pipeline (mesh or instanced) and draw particles.
End rendering and present.
We do it before particles so that particles (which are alpha-blended) can appear on top of the lines when they overlap. This makes it easier to see particles inside the sphere; if we drew lines last, the lines would always overlay the particles, which might be distracting given the high particle count. By drawing lines first, then particles, nearby particles can slightly obscure the lines (since no depth test, they’ll just visually layer due to order). If we enabled depth testing in the future, the draw order could be swapped (it wouldn’t matter with proper depth test – lines behind particles would be hidden automatically – but with blending and no depth, draw order defines visibility). The actual code:
if (enableWireframe && wireframePipe != VK_NULL_HANDLE) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wireframePipe);
    // If wireframeLayout has no descriptor sets, we skip binding sets.
    // Push camera matrix:
    vkCmdPushConstants(cmd, wireframeLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(glm::mat4), &viewProjMatrix);
    // Bind vertex buffer:
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &wireframeVBO.buf, &offset);
    // Draw each circle:
    vkCmdDraw(cmd, xyCount, 1, xyStartIndex, 0);
    vkCmdDraw(cmd, yzCount, 1, yzStartIndex, 0);
    vkCmdDraw(cmd, xzCount, 1, xzStartIndex, 0);
}
Here xyStartIndex=0, yzStartIndex=xyCount, xzStartIndex=xyCount+yzCount for example. These values correspond to how we laid out the vertices in the buffer. We recorded those counts when generating the geometry. Each vkCmdDraw draws one circle’s worth of line strip. We don’t need to use vkCmdBindDescriptorSets at all for this pipeline (assuming no descriptor set in layout). If we had included the descriptor set, we would bind it (though it’s unused in shader). We do need to push the viewProj matrix (64 bytes) so the shader can transform the vertices. We already computed viewProjMatrix in the camera step (use the same one here to ensure the wireframe aligns perfectly with particle drawing). If we eventually unify and just use one push constant for all (like we might have the same viewProj for particles, we could reuse it, but since particle pipeline has additional stuff in its push constant, it’s easier to just push again for wireframe with its own layout).
Match Wireframe with Volume: We assume the volume being rendered is a sphere of radius R (like the confinement). If in future you switch to torus or cube, you’d likely also update the wireframe geometry to match (or have multiple and choose one). For now, we’ll assume sphere. The wireframe sphere should visually coincide with the bounce boundary. If we use R=1.0 in compute, we must ensure the wireframe vertices were generated with the same R. In the example above, we did use R in generating vertices. So if we set pc.radius = 1.0f for compute, we should also generate the wireframe for R=1.0. If we ever change radius dynamically, we should regenerate or have a way to scale the wireframe (e.g., push constant scale). A simpler approach is to just regenerate if needed, since radius changes are not frequent in a running sim typically.
This wireframe pass will fix the “invisible/linear constraint” visual issue – you will clearly see the spherical boundary. And with the compute changes, particles will actually bounce off that sphere instead of hugging an invisible line. Addressing the “vertical strand” bug: By using dynamic viewport/scissor in the wireframe pipeline and re-setting them (or leaving them from the initial call), we ensure the wireframe draw does not alter the viewport/scissor state for subsequent draws. As an extra safety, we can re-call vkCmdSetViewport and vkCmdSetScissor after binding the wireframe pipeline too (though it’s not strictly necessary if state is dynamic and inherited, it can guard against any mishap). Likewise, before drawing the particle pipeline, we can set viewport/scissor again. Setting the viewport/scissor to full framebuffer is very cheap (just a couple of values) and can be done before each pipeline’s draws to be absolutely sure. This guarantees that the particles won’t collapse into a thin line due to any rogue state. (In summary, the wireframe pipeline introduction involves creating the new pipeline and drawing it. We’ve taken care to ensure dynamic state is consistent to solve the vertical strand issue. We should verify that after these changes, the weird vertical line of particles is gone – it should be, since that was likely scissor state left at width=1 from a misconfigured pipeline. Our pipeline uses dynamic scissor equal to the whole screen, so no such leftover narrow region.)
4. Ensure Descriptor & Pipeline Layout Consistency Across All Passes
To avoid any descriptor-related pitfalls when adding these changes, we will maintain a unified descriptor set layout for all pipelines that need access to the particle buffers, and ensure each pipeline uses the correct pipeline layout at bind time:
Unified Descriptor Set Layout: As noted, set 0 is defined with:
Binding 0: VK_DESCRIPTOR_TYPE_STORAGE_BUFFER for positions (vec4 per particle), with stageFlags = COMPUTE | VERTEX | MESH_EXT | FRAGMENT.
Binding 1: same type for velocities, same stageFlags.
This single VkDescriptorSetLayout is used to create all pipeline layouts that involve particle data. In our new design, the compute, particle (mesh and VS), and volume pipelines all include this set layout in their pipeline layouts. The wireframe pipeline does not need it (and we created its layout without it). This is fine – the wireframe doesn’t access the particle SSBOs.
For clarity, here’s the unified layout for set=0 that we use:
Binding	Descriptor Type	Resource	Stages
0	STORAGE_BUFFER	Particle positions SSBO	COMPUTE, VERTEX, MESH, FRAGMENT
1	STORAGE_BUFFER	Particle velocities SSBO	COMPUTE, VERTEX, MESH, FRAGMENT
All pipeline layouts for the respective passes include this layout at set index 0 (except wireframe as noted). This means we can bind the same descriptor set (dset) containing our two buffers before any of those pipelines and it will be valid.
Push Constant Ranges: We are introducing different push constant structures for different pipelines:
Compute: 16 bytes (dt, radius, restitution, friction).
Particle Graphics: ~100 bytes (viewProj, camRight, camUp, pointSize).
Volume: originally (inverse MVP 16*4 + cameraPos 4 + volumeParams 4 = 24 floats, 96 bytes).
Wireframe: 64 bytes (viewProj).
These cannot all be the same range in one pipeline layout, but since each pipeline has its own VkPipelineLayout, this is okay. We just need to ensure when pushing, we use the correct layout handle and size. We’ve done that by storing separate layouts (compLayout, gfxLayout, meshLayout, volumeLayout, wireframeLayout). The code will push the appropriate data to each before drawing.
Binding Sequences: As part of validation:
After creating each pipeline layout, we print its pointer (we’ll do this in diagnostics).
When binding descriptor sets, use the pipeline layout for that pipeline. For example, vkCmdBindDescriptorSets(..., *gfxLayout*, 0, 1, &dset, ...) right after binding gfxPipe. In the code, this is already done correctly
GitHub
. We will mirror that pattern for the wireframe if needed. (In our plan, wireframeLayout has no sets, so we won’t call vkCmdBindDescriptorSets for it at all. This avoids any possibility of using the wrong layout accidentally.)
No pipeline should try to use a descriptor that its layout doesn’t define. Our wireframe shader doesn’t sample the SSBO, so it doesn’t have those bindings. If we had mistakenly reused the same layout for wireframe, the descriptor set would still be bound but the shader wouldn’t use it – not a functional problem, just not clean. We chose not to reuse it, to avoid confusion and to reduce the chance of error (like forgetting to bind it and tripping a validation warning).
Descriptor Pool and Set: We are currently using one descriptor set for both buffers, allocated once at startup
GitHub
. This is fine since we never change it (no per-frame updates, just the initial write). 1M particles with two buffers – the descriptor pool count of 2 covers it. If we were to move to a single interleaved buffer in future, we’d reduce it to 1.
Memory Aliasing Check: We will double-check that the wireframe’s vertex buffer allocation does not accidentally overlap the SSBOs. Using VMA with distinct allocations as shown ensures it does not. Each make_ssbo call and our new VBO creation get separate VmaAllocation objects. The vertical strand bug being fixed by dynamic state suggests memory was likely fine. We will also ensure we do not free or reuse the particle SSBO memory for something else inadvertently. That’s not happening in this plan.
Stage Flags for Descriptor: One subtlety: we’ve added fragment-stage access to binding0 and binding1 already (it was done in code to allow volume fragment to read positions)
GitHub
. That’s good. If we ever have a need for the fragment shader to access velocity or other data, it’s already permitted. There is no mismatch like “one pipeline expecting a different descriptor layout” because we literally use the same setLayout handle everywhere. This uniformity is what prevents weird descriptor bugs.
If any pipeline doesn’t use a binding (e.g., vertex shader doesn’t use vel currently, fragment doesn’t use vel either), that’s fine – having it bound with no usage is not an error. The validation layers might give a performance warning about “binding 1 not used by pipeline” but that’s benign. We could refine stageFlags to exclude FRAGMENT for vel if we wanted, but it’s not necessary to function.
Future note: If we later unify position and velocity into one struct/buffer (as one of your earlier commits attempted), we’d make a new layout with a single binding. For now, we stick with two-binding layout since everything aligns with it.
5. Fix Synchronization Barriers and Dynamic State Usage
To finalize the implementation, we need to address the subtle issues around synchronization and state:
Memory Barriers (Compute ? Vertex/Mesh/Fragment): We will update the pipeline barrier after the compute dispatch to ensure all subsequent shader stages see the updated particle data. The simplest robust solution is to include both vertex (for instanced VS path) and fragment (for volume) in the dstStageMask, in addition to mesh. We can do this in one barrier by ORing the stage flags, since dstStageMask is a bitmask. For example:
VkMemoryBarrier2 memBarrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
memBarrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
// Ensure availability in whichever stage reads the SSBO next:
memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT 
                          | VK_PIPELINE_STAGE_2_MESH_SHADER_BIT_EXT
                          | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
memBarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
VkDependencyInfo depInfo{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
depInfo.memoryBarrierCount = 1;
depInfo.pMemoryBarriers = &memBarrier;
vkCmdPipelineBarrier2(cmd, &depInfo);
This replaces the old barrier
GitHub
. With this, no matter if we use the mesh pipeline or the fallback vertex pipeline, and whether the volume fragment reads the buffer, we have covered all cases:
Mesh shader will wait for compute writes (as before).
Vertex shader (if used) will also wait (added via VERTEX_SHADER_BIT).
Fragment shader will also wait (added).
We could also separate barriers (one for frag, etc.), but one barrier is enough.
Important: Because we ORed multiple stages in dstStageMask, we are effectively synchronizing compute writes with all those pipeline stages. This is slightly conservative (if mesh is in use, vertex stage doesn’t need it and vice versa), but that’s fine. It ensures correctness without noticeably affecting performance (these are all within the same command buffer sequence).
Re-issuing Viewport/Scissor: We already call vkCmdSetViewport and vkCmdSetScissor once at the start of the rendering (after beginning dynamic rendering) to set the full extents
GitHub
. Those functions set the state for any pipeline with dynamic viewport/scissor until it’s changed or the command buffer ends. Since all our pipelines (particle and wireframe) now use dynamic viewport/scissor, that single set is actually sufficient for all of them. However, to absolutely guarantee no issue:
We will call vkCmdSetViewport and vkCmdSetScissor immediately after binding each pipeline as well. This is often done defensively in case some state gets disturbed. For example:
vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wireframePipe);
VkViewport vp = {0.0f, 0.0f, (float)extent.width, (float)extent.height, 0.0f, 1.0f};
VkRect2D scissorRect = { {0,0}, extent };
vkCmdSetViewport(cmd, 0, 1, &vp);
vkCmdSetScissor(cmd, 0, 1, &scissorRect);
// then push constants, bind VBO, draw...
And similarly after binding the particle pipeline (though in that case we already set it at begin and nothing changed in between since wireframe uses dynamic state too). This is probably overkill, but it costs almost nothing and guarantees that even if, say, the wireframe pipeline had static state or a future change accidentally disables dynamic on one pipeline, we won’t suffer a surprise.
Ensuring the viewport/scissor covers the entire framebuffer for each draw call fixes the vertical line/strand artifact for good.
Volume Barrier (if needed): We added fragment to the barrier, which covers the volume’s SSBO read. The volume shader was reading the first 100 positions without a barrier originally. With our fix, by the time the volume fragment runs, the compute shader’s writes are visible, so the plasma effect will be in sync with particle positions.
Pipeline States Recap: We should ensure that after adding the depth-state (even if depthTest disabled) for wireframe, we haven’t introduced any conflicts. No, each pipeline has its own independent state in dynamic rendering. Particles pipeline we left with no depth (since none created). Volume pipeline had no depth. That’s fine.
VK_NULL_HANDLE layout bug check: There was a mention of a bug with a VK_NULL_HANDLE pipeline layout previously – presumably when volumeLayout wasn’t created due to a mistake. We’ve asserted and printed it
GitHub
. Our changes shouldn’t reintroduce anything like that; we are careful to create all layouts before use. Printing the layout pointers (see Diagnostics) will further assure this.
At this point, we will have a fully functioning system:
The compute pass yields 3D motion with bouncing.
The graphics passes use a real camera transform for both particles and wireframe, properly layered.
The volumetric background uses the updated camera (we should also feed the inverse viewProj to the volume shader now, not identity):
We should modify how we compute volumePC.invMVP in main.cpp. Currently, it’s set to identity
GitHub
, which was a placeholder. Now we have a true viewProj, so:
glm::mat4 invViewProj = glm::inverse(viewProj);
memcpy(volumePC.invMVP, glm::value_ptr(invViewProj), sizeof(volumePC.invMVP));
This way the fragment shader can reconstruct world rays for ray-marching correctly under camera moves. Also set volumePC.cameraPos to the camera position (camPos.x, camPos.y, camPos.z, 1.0) which we have. The rest (density, step, etc.) remains. This makes the plasma volume properly oriented with the camera.
We’ll be sure to push these updated values before vkCmdDraw for volume.
Performance considerations: All these changes (some extra math in shaders, more push constants, and the wireframe draw of ~200 vertices) are negligible relative to the cost of processing 1M particles. The bounce logic adds a branch per particle in the compute shader, but branch divergence is minimal here (most particles are inside sphere, those that go out execute a bit more code). This should not significantly hurt performance on the GPU – and certainly is far better than doing nothing (since correctness demands it). The camera transforms and additional outputs (right/up vectors) add a bit of CPU overhead each frame, but that’s trivial compared to 1M particle updates (which are GPU side anyway). Drawing 192 line vertices is also trivial. So we anticipate meeting the =120 FPS target easily, possibly with only a very minor drop (within a few percent, if that).
C. Additional Diagnostics and Validation Aids
To aid debugging and ensure our fixes work correctly (and help catch future issues early), we will add the following diagnostics:
Name Vulkan Objects: Use vkSetDebugUtilsObjectNameEXT to label key objects with human-readable names for RenderDoc or validation layer messages. For example, after creating each buffer or pipeline:
VkDebugUtilsObjectNameInfoEXT nameInfo{ VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT };
nameInfo.objectType = VK_OBJECT_TYPE_PIPELINE;
nameInfo.objectHandle = reinterpret_cast<uint64_t>(compPipe);
nameInfo.pObjectName = "ComputePipeline(Particles)";
vkSetDebugUtilsObjectNameEXT(device, &nameInfo);
Similarly name gfxPipe as "ParticlesInstancedPipeline", meshPipe as "ParticlesMeshPipeline", volumePipe as "VolumePipeline", wireframePipe as "WireframePipeline", and maybe the descriptor set as "ParticleDescriptorSet", buffers as "PositionSSBO", "VelocitySSBO", "WireframeVBO", etc. This way, in RenderDoc or validation logs, you see useful labels. This has zero runtime cost beyond a call at init.
Log Pipeline Layout Addresses: To detect any possible mix-up or misuse of pipeline layouts, we can print the pointer values of each pipeline layout when we create them and when we bind them:
After vkCreatePipelineLayout, do:
printf("Created compLayout = %p\n", (void*)compLayout);
printf("Created gfxLayout  = %p\n", (void*)gfxLayout);
... etc.
Also print the common setLayout handle (printf("DescriptorSetLayout = %p\n", (void*)setLayout);).
Then, before binding descriptor sets for each pipeline, we can print something like:
printf("Binding descriptor set with layout %p for pipeline %p\n", 
       (void*)compLayout, (void*)compPipe);
Or simpler, print at the start of each pass:
printf("[Debug] Beginning Compute pass (compLayout=%p)\n", (void*)compLayout);
...
printf("[Debug] Beginning Particle pass (gfxLayout=%p or meshLayout=%p)\n", ...);
These debug prints will quickly reveal if, say, we accidentally bound a descriptor with the wrong layout. For instance, if we ever saw a compLayout and gfxPipe mismatch in output, we’d know we made a mistake. Given our current code structure, this is unlikely (each section uses its own layout), but it’s a good sanity check.
Enable GPU-Assisted Validation and Best Practices: During development, it’s wise to enable these Vulkan validation features to catch subtle errors:
GPU-Assisted Validation can detect out-of-bounds access in shaders, etc., by instrumenting them.
Best Practices layer can warn of potential performance or usage issues.
We enable these by using the VkValidationFeaturesEXT struct when creating the Vulkan instance (since you are already enabling validation layers in InstanceBuilder). For example:
VkValidationFeaturesEXT valFeatures{ VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT };
VkValidationFeatureEnableEXT enables[] = { VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_EXT, 
                                          VK_VALIDATION_FEATURE_ENABLE_BEST_PRACTICES_EXT };
valFeatures.enabledValidationFeatureCount = 2;
valFeatures.pEnabledValidationFeatures = enables;
instanceCreateInfo.pNext = &valFeatures;
With VKB (vk-bootstrap), you might need to integrate this differently (perhaps by getting vkb::InstanceBuilder::enable_extension("VK_EXT_validation_features") and then applying pNext manually via InstanceBuilder::set_debug_utils_pNext(&valFeatures)). Once enabled, if there’s an issue like out-of-bounds descriptor array or incorrect barrier, the layers should flag it.
This does incur some performance overhead, so you’d use it in a debug build. It’s extremely useful if, say, our compute shader was indexing past the end of the buffer (which it isn’t, since we dispatch exactly as many as needed, but good in general).
RenderDoc Markers: We will annotate the command buffer with debug markers to delineate passes, which helps when capturing a frame in RenderDoc:
auto beginLabel = [&](VkCommandBuffer cmd, const char* name, glm::vec4 color) {
    VkDebugUtilsLabelEXT label{ VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT };
    label.pLabelName = name;
    label.color[0] = color.r; label.color[1] = color.g; label.color[2] = color.b; label.color[3] = color.a;
    vkCmdBeginDebugUtilsLabelEXT(cmd, &label);
};
auto endLabel = [&](VkCommandBuffer cmd) {
    vkCmdEndDebugUtilsLabelEXT(cmd);
};
...
beginLabel(cmd, "Compute Pass", {1,0,0,1});
// dispatch compute
endLabel(cmd);
beginLabel(cmd, "Volume Pass", {0,1,0,1});
// draw volume
endLabel(cmd);
beginLabel(cmd, "Wireframe Pass", {0,0,1,1});
// draw wireframe
endLabel(cmd);
beginLabel(cmd, "Particle Pass", {1,1,0,1});
// draw particles
endLabel(cmd);
This is optional but when you open RenderDoc, you’ll see those named regions, making it very quick to inspect each. We already set object names, so you can click on a draw and see e.g. “WireframePipeline” etc.
Confinement Toggle & Statistics: To verify that our bounce logic works, we can implement a runtime toggle and a debug statistic:
Toggle confinement: For debugging, it might be useful to turn off the bounce and go back to wrapping or no confinement to see the difference. We can do this by adding a boolean uniform or push constant. For instance, add uint doBounce; to the push constant (set it to 1 for bounce, 0 for no confinement). Then:
if (pc.doBounce == 0) {
    // old behavior (wrap)
    p = mod(p + R, 2*R) - R;
} else {
    if(dot(p,p) > R*R) { ... bounce ... }
}
But since this is purely for testing, we don’t necessarily want to complicate the shader further. Instead, we can simply not set the bounce logic in motion by picking friction/restitution = 0 and see them fly out – but that still wouldn’t wrap, they’d just fly off. So not quite the same.
Perhaps simpler: we can keep the code as-is and just compare results with an earlier run.
Another approach: compile two versions of the compute shader (one with bounce, one with wrap) and be able to switch pipelines. That’s overkill for testing.
We can skip a formal toggle. Our validation can rely on checking particle positions remain bounded.
Percentage of particles outside radius: After each compute dispatch (or every few frames in debug mode), we can read back or analyze how many particles violated the boundary (should be 0 with bounce on). Because our buffers are persistently mapped (we used VMA_ALLOCATION_CREATE_MAPPED_BIT), we can read the memory on the CPU. We should call vmaInvalidateAllocation if the memory is not HOST_COHERENT to fetch latest GPU writes. But we set the allocator with HOST_ACCESS_SEQUENTIAL_WRITE. On integrated memory or systems that allow direct mapping, this might let us read without explicit invalidate (not guaranteed – we should check memory flags).
In a debug build, we could do:
if (frameIndex % 60 == 0) { // check once per 60 frames
    vmaInvalidateAllocation(allocator, posSSBO.alloc, 0, VK_WHOLE_SIZE);
    float* pData = (float*)posSSBO.info.pMappedData;
    size_t countOutside = 0;
    for(uint32_t i=0; i < PARTICLE_COUNT; ++i) {
        float x = pData[4*i], y = pData[4*i+1], z = pData[4*i+2];
        if ((x*x + y*y + z*z) > R*R) {
            ++countOutside;
        }
    }
    printf("Outside particles: %.2f%%\n", 100.f * countOutside / PARTICLE_COUNT);
}
This will print (at most once per second if frame ~60fps) the percentage of particles outside the sphere. With our bounce logic, after initial transients, this should drop to 0%. If you see nonzero, it indicates some escape (or perhaps an error in barrier causing missed update – unlikely now).
If confinement is off (as a test, if you disable the bounce if in shader), that percentage would grow over time as many leave. It’s a good verification that our bounce works.
You don’t need to keep this running in release builds (it does O(N) CPU reading), but for testing the correctness, it’s very useful. We can wrap it in an #ifdef DEBUG or controlled by a key press.
Validation layers clean on new code: After implementing, we will run with Vulkan validation on. We expect no errors or warnings. Particularly watch for:
GPU-assisted errors (none expected if our buffer indexing and push constant sizes are correct).
Any warnings about descriptor use (shouldn’t be any new ones).
Best practices might warn if we have large push constants or if we use instancing vs mesh (not an issue), etc. We’ll handle any meaningful ones accordingly.
These diagnostics will help pinpoint if any part of the pipeline is not operating as intended.
D. Deliverables and Testing Plan
We will provide the changes as a Git patch or branch (call it, e.g., feature/3D-confinement-camera) containing modifications to the following files:
shaders/particles.comp.glsl: Updated to use 3D positions, sphere collision logic, and new push constant layout (dt, radius, restitution, friction). This implements item B1 above. After this change, particles will bounce off a sphere (no more wrapping). Source reference: The mod wrapping code around line 18-21 will be replaced with the bounce code
GitHub
.
shaders/particles_billboard.vert: Updated to apply the view-projection transform and orient quads to the camera. We add push constants for the matrix and possibly camera right/up vectors. The main function uses gl_InstanceIndex to fetch particle position and computes gl_Position = viewProj * vec4(worldPos + offsets, 1.0). This is the core of item B2 (for the VS path). The output should still provide vUV for fragment shader as before. Source reference: The original had gl_Position = vec4(p, 0.0, 1.0)
GitHub
, which will be replaced with the new calculation using the camera matrix.
shaders/particles_billboard.mesh: (If present in the repo) Updated similarly to use viewProj matrix for output positions, ensuring consistency with the VS path. If this mesh shader was not fully implemented or is stubbed, we will implement the quad expansion in it as described. (Essentially, it should mirror the logic of the VS but in mesh shader style: one mesh thread emits 4 vertices for one particle, using the push constant camera data.)
shaders/fullscreen.vert (if we want to adjust volume camera): Possibly not needed to change – the fullscreen vertex shader likely just outputs a screen-space triangle. It doesn’t use camera transforms. The volume fragment shader uses the push constants (invMVP, cameraPos) which we are now populating correctly. So no shader change needed for volume, just host side.
shaders/wireframe.vert & shaders/wireframe.frag: New files. A simple pair of shaders to render the wireframe lines:
wireframe.vert takes inPos (vec3) and multiplies by push constant mat4 viewProj.
wireframe.frag outputs a constant color.
These will be included in the project and compiled to SPV. We’ll update your build system (src/shaders/CMakeLists.txt or equivalent) to include these in the SPIR-V compilation list.
src/main.cpp: This is where the bulk of changes happen:
Particle buffer initialization: Possibly adjust BUF_BYTES if needed (we keep two buffers but just note that we now utilize the z component). Set initial z positions and z velocities as discussed (e.g., random or 0).
Descriptor layout creation: If not already including FRAGMENT stage for pos/vel, ensure it does (but it already did
GitHub
). No change needed here except maybe the count parameter removal (we don’t use pc.count in shader now, but having it in push constant wouldn’t hurt either if left – but we repurposed it, so it’s gone).
Push constant ranges: Change pcCompute.size from 8 to 16 bytes in pipeline layout creation
GitHub
. Change pcGraphics.size from 8 to ~100 bytes in graphics pipeline layout creation
GitHub
. Also for mesh pipeline creation, use a matching push constant size (~100 bytes)
GitHub
.
Pipeline barrier: Modify the barrier after dispatch to include fragment (and vertex) stage
GitHub
 as discussed in B5.
Camera setup: Create and maintain camera state (yaw, pitch, dist, target). Hook up GLFW input callbacks or polling to update these each frame (likely inside the main loop, after glfwPollEvents(), we handle mouse/keyboard). Ensure to call glfwSetInputMode(window, GLFW_CURSOR, ...) as needed (for example, if we hide cursor on right-drag or not – up to you).
Camera matrix calc each frame: Build view, proj, viewProj matrices. Compute camRight and camUp. We can integrate this into the section of code where you were rotating the camera for the mesh shader. In fact, we can replace the custom rotation logic there (the block computing meshRotationAngle, viewMatrix, meshPC.mvp etc.
GitHub
GitHub
GitHub
…) with our proper viewProj. We will remove the hard-coded rotation/scale hack and instead use a true view and projection.
Push constants for volume: Compute invViewProj and set volumePC.invMVP accordingly instead of identity
GitHub
. Set volumePC.cameraPos from camPos. This ensures the ray-march knows where the camera is.
Wireframe pipeline creation: Add code to load wireframeVertSM & wireframeFragSM, create wireframeLayout, create wireframePipe as described in B3. Also allocate and fill the wireframeVBO with sphere vertices (likely right after creating pos/vel buffers).
Drawing commands: Insert the wireframe pass:
After volume pass (inside vkCmdBeginRendering but before particles pass), bind pipeline, set viewport (safe), push constants (viewProj), bind vertex buffer, draw circles (multiple vkCmdDraw calls).
Surround with a conditional if(enableWireframe) so it can be toggled (maybe tie enableWireframe to a key or config; for now, you mentioned it was added, so assume true).
Dynamic state calls: Optionally repeat vkCmdSetViewport/Scissor after binding pipelines to enforce full-screen scissor.
Object naming and markers: Use vkSetDebugUtilsObjectNameEXT to label the new pipeline and buffer (and label existing ones too for completeness). Add vkCmdBeginDebugUtilsLabelEXT markers as described.
Print diagnostics: Add printf debug logs for pipeline layout addresses at creation and binding (guarded by a debug macro or always on if you prefer).
Self-test check (optional): Include the snippet to compute percentage outside sphere every second and print it, wrapped in #ifdef DEBUG or triggered with a key. This helps during development to ensure our bounce is effective.
CMakeLists and Build Scripts: Ensure the new shaders (wireframe.vert/.frag) are compiled to SPV and packaged with the binary. If you have a mechanism (like in src/shaders/CMakeLists.txt you list all .glsl files
GitHub
), we add them there. Also copy the resulting .spv files to the runtime directory if needed, or ensure your code’s load_spirv will find them in the shaders/ directory.
After implementing, we will run tests to satisfy the acceptance criteria: Expected Functional Verification:
3D Particle Motion: Particles should move in all three dimensions now. No particles should leave the sphere. You can test this by running the simulation for an extended time (say 60 seconds) – none of the particles should escape beyond the wireframe sphere. They should bounce off the inside of the sphere convincingly. Observe that there is no wrapping; if a particle hits the boundary, it reverses direction on that axis. Also, the previous left?right drift artifact should be gone – the particle motions should no longer look like a global rotation, but truly chaotic within the volume.
Wireframe Sphere Rendering: The wireframe sphere (the set of circles) should appear, centered at the origin, with the correct radius matching the confinement volume. It should remain stationary in the world (it may rotate relative to the camera as you orbit, which is expected because you’re seeing it from different angles, but it’s not moving on its own). Particles will be seen inside this sphere. Over a long run, no particle should cross outside the wireframe. If you leave it running for a minute, you shouldn’t see “flyaways” beyond the lines – that confirms collisions are working.
Camera Controls: You should be able to hold the right mouse and orbit around the sphere, seeing different sides of the particle cluster, and the particles should stay within the sphere from all angles. Orbiting should not affect the simulation (only your viewpoint). Middle mouse pan should slide the scene around (try panning a bit to ensure it works – the wireframe and particles should shift together, staying aligned). Mouse wheel zoom should move you closer or further; try zooming in very close to the sphere surface and out far. The viewProj matrix should handle all these without distortion (the sphere still looks spherical, etc.).
View-Projection Correctness: The particles should be rendered with perspective. That means if you zoom out, they appear closer together (smaller on screen), and if you zoom in, they appear larger. If you orbit to a side view, the spherical distribution of particles should foreshorten appropriately. Also, their billboards should always face the camera (they should look circular from any angle, not like thin rectangles). You can verify billboard facing by orbiting around a single particle and ensuring it doesn’t appear to rotate – it should always present the same face (since it’s camera-facing).
Volumetric Background Integration: The plasma volume effect should still render behind the particles. Now that we pass the camera matrices to it, as you orbit the camera, the volume rendering should rotate accordingly, giving a correct parallax effect. (Previously it might have been effectively in camera space.) There should be no graphical glitches like the volume overdrawing particles; since we draw volume first and it’s blended, it should appear as a fog/cloud behind the particles. The barrier we added ensures that if the volume effect is influenced by particle positions, it gets the latest data each frame (no more potential one-frame delays or partial updates).
No Validation Errors: Run with validation layers on. We expect zero errors and zero warnings (other than perhaps known benign ones). Specifically:
No complaints about descriptor sets or pipeline layouts.
No complaints about dynamic state usage.
No threading or sync errors.
If any appear, we’ll fix them accordingly (e.g., if it warns about not using a descriptor in wireframe pipeline, we already avoided that by not having one there).
Performance Check: With 1,000,000 particles, measure the frame rate. The target is =120 FPS at 1080p (or 1440p as noted). The new overhead of bounce checks and extra push constants should have minimal impact on a GPU of this class. The wireframe adds maybe ~200-300 microseconds per frame (negligible). We expect to still be primarily bound by particle rendering and memory throughput. After these changes, you should still see around the same FPS as before (maybe slightly lower if the camera matrix math in the shader added a few ALU operations per vertex – but those are tiny compared to memory ops for 1M particles). In testing, ensure it meets the requirement (e.g., if previously you were vsync-bound at 144 FPS, it should remain vsync-bound; if you disable vsync, measure raw FPS and confirm it’s around what’s expected for 1M). If it dropped significantly, we’ll profile – but it shouldn’t.
Stability: No particle NaNs or explosions. Sometimes if reflect math goes wrong (e.g., if a particle gets exactly at center due to multiple reflections, though that’s unlikely since we don’t have forces driving them to center aside from random initial placement), just keep an eye on any strange behavior. The friction and damping ensure energy is bounded, so over time the system might cool (particles slow down a bit). That’s fine and expected.
Torus/Cube potential (for future): While not implemented in this patch, our design makes it easier to add:
For a torus confinement, one would use an SDF check like sdTorus(p) = length(vec2(p.x, p.z)) - Rmajor; then = length(vec2(sd, p.y)) - Rminor; to detect outside. Normal calculation for reflection would need the gradient of that SDF.
For a cube (axis-aligned box) confinement, it’s easier: just check each axis: if abs(p.x) > Xmax then bounce that axis (invert v.x) and clamp p.x to the boundary, and similarly for y, z. That doesn’t even need an SDF.
We would likely add an enum in push constants (e.g., volumeType = 0 sphere, 1 torus, 2 cube) and a few extra parameters (for torus: Rmajor, Rminor, for cube: halfWidths in x,y,z). The compute shader would have an if/else ladder to choose which collision logic to run. As long as all threads take the same branch (they will, because the volume type is uniform for all particles), this is not divergent and is fine.
Our current push constant is 16 bytes; to add more, we might expand it to, say, 32 bytes: float dt; uint volumeType; vec3 volumeParam0; vec3 volumeParam1; where param0/1 store needed shape info (for sphere, param0.x = radius, torus might use param0.x=Rmajor, param0.y=Rminor, cube uses param0 as half-widths x,y,z). This is still small.
Performance-wise, the torus math has a couple extra sqrts – on 1M particles, that’s fine on an RTX 4060. The branch between shapes is a single uniform branch – negligible cost.
We won’t implement this now, but it’s a clear path forward. The wireframe rendering could similarly toggle which shape to draw (sphere vs torus vs box lines) depending on volumeType, and we could pre-generate or generate on the fly the appropriate wireframe model.
RenderDoc Capture Analysis: Finally, using RenderDoc to inspect a frame:
Look at the “Wireframe Pass” marker: verify the pipeline state shows viewport = (0,0,width,height), scissor = full size. If scissor was erroneously small, we’d catch it here. We expect to see it full. Also confirm the vertex buffer is bound and contains the expected values (we can actually see the positions in the mesh viewer – they should form circles).
Look at the “Particle Pass”: inspect one of the particle draw calls (either mesh or instanced). In the mesh viewer, pick a few vertices and confirm their clip-space positions make sense (they shouldn’t all have the same X or Y like before). If you find all vertices have, say, X ˜ 0 for that draw, that would indicate the vertical strand issue persisted, but with our fix it should not be the case. Also check that the bound descriptor set 0 has the correct buffer (RenderDoc will show the buffer ID and maybe contents for storage buffers; make sure it’s the posSSBO with expected data).
Check the push constant values in RenderDoc for each draw. Ensure that for the particle draw, the viewProj matrix looks correct (not identity), and the pointSize is the value we set. For the wireframe draw, ensure the push constant matrix matches (or at least is consistent with) the one in particle pass (they should be the same viewProj).
Check barriers in the API call log: you should see our vkCmdPipelineBarrier2 with compute->vertex/mesh/frag. Verify that it’s in place and there are no hazards reported (if using the validation’s sync layer, it would warn if missing).
The “vertical strand” bug in RenderDoc could also be diagnosed by looking at the scissor and viewport state at the particle draw time in the old version – which presumably would have shown a very narrow scissor. In our new run, it should show full width, confirming the fix.
By following this plan and verifying each step, we will have resolved the symptoms:
Particles move in a true 3D confined space (no more planar motion or wrapping).
The wireframe volume is visible and correctly scaled, with no weird rendering artifacts (the “vertical line” gone).
The camera controls work, giving a proper view of the simulation from any angle.
The volumetric effect continues to function behind the particles.
Performance remains high (target 120+ FPS met).
No validation errors or unaddressed issues remain.

Sources


No file chosenNo file chosen
ChatGPT can make mistakes. Check important info. See .

Particle Simulation Issue Analysis and Solution (PlasmaVK)
A. Root-Cause Analysis of Current Behavior
2D Simulation & Wrapping: The compute shader currently treats particle positions and velocities as 2D (using only x and y components) and confines them by wrapping around in the [-1,1] range. In particles.comp.glsl, each particle’s position is updated with a simple Euler step and then wrapped using mod() instead of bouncing
GitHub
. This means when a particle exits one side of the unit square, it re-enters on the opposite side with no velocity inversion, creating the illusion of continuous orbital motion. In practice, this causes particles to stream left-to-right as if the camera were orbiting, because there is no true 3D confinement or collision – just teleportation across boundaries. All particles lie in the plane z=0 (z is never updated
GitHub
), so the motion is effectively 2D. The lack of a 3D volume collision is why particles appear constrained by an invisible flat region.
Billboard Rendering Lacks Camera Transform: The particle rendering shaders currently do not apply any view or projection matrix to transform particle positions from world space to camera space. The fallback vertex shader simply takes the 2D position from the SSBO and outputs it directly as a clip-space position (with a fixed size quad)
GitHub
. This means the “camera” in the current implementation is not moving at all – any camera orbit logic is effectively being faked by rotating the world in the shader (as done in the mesh shader path). In the mesh shader path, a makeshift MVP matrix is constructed on the CPU (just a rotation + scale) and passed as a push constant, but it’s not a true view-projection; there is no perspective division being applied. The result: particles don’t actually move in 3D or respond to camera position – the rendering makes them appear to drift due to the simulated rotation, not because we have an actual movable camera. This is a root cause of the left?right streaming artifact – the shader’s rotation gives the impression of orbiting, but the simulation itself remains in a fixed 2D frame.
Unified Descriptor Set Layout (No Mix-ups): All compute and rendering pipelines use a single descriptor set layout (set index 0) that binds two storage buffers: binding 0 = positions, binding 1 = velocities. This layout is created once and shared across compute, vertex, mesh, and fragment shaders
GitHub
. The descriptor is updated with the position buffer and velocity buffer, and each pipeline’s VkPipelineLayout includes this same set layout. Importantly, the stageFlags for both bindings include VK_SHADER_STAGE_COMPUTE_BIT, VERTEX_BIT, MESH_BIT_EXT, and FRAGMENT_BIT
GitHub
. This means any shader stage in any pipeline can access those buffers. There is no inherent descriptor layout mismatch among the existing passes – e.g., the volume ray-march fragment shader uses binding 0 for positions and was correctly declared with fragment stage access (we see that stageFlags includes FRAGMENT, which covers the volume pass’s use of the position SSBO)
GitHub
. In short, the descriptor set itself is consistent across pipelines and not the cause of the bugs, assuming each pipeline binds it properly. (We will double-check that binding order below.)
Wireframe Pass Side-Effects: The introduction of the wireframe volume outline seems to have introduced a rendering state issue. The “immobilized vertical strand” of particles suggests that after adding the wireframe pass, a large subset of particles appear clumped in a vertical line on screen and do not move. This is most likely due to a viewport/scissor state misconfiguration when drawing the wireframe, rather than an error in the physics. A likely scenario is that the wireframe pipeline was created with a static scissor or viewport (or an incorrect dynamic state setup), causing subsequent geometry to render only in a thin vertical slice of the screen. In Vulkan, if one pipeline has a fixed scissor rectangle (for example, width=1 pixel) and the code doesn’t re-set the dynamic viewport/scissor afterward, the next draws could still be constrained to that 1-pixel-wide region. This would manifest exactly as a “vertical strand” of particles. (The description of a “skinny 1-pixel column” artifact in your notes aligns with this diagnosis.) In other words, all particles were being drawn but clipped to a narrow vertical region due to leftover scissor state. Another possibility – less likely but worth mentioning – is that the wireframe pass may have inadvertently overwritten part of the particle buffer memory or descriptor by misuse. For example, if the wireframe used the same descriptor set but expected a different layout or accidentally bound the vertex buffer incorrectly, it could corrupt the position/velocity data. We should verify that the wireframe uses its own vertex buffer (for the sphere mesh lines) and does not alias the particle SSBO memory. Assuming the wireframe vertex data was allocated with VMA as a separate buffer and bound properly, memory aliasing shouldn’t happen. There were no indications in the code of reuse of the particle SSBO for the wireframe geometry, but this is something to double-check. The far more common cause for a bunch of points collapsing into a line is a scissor/viewport issue.
Pipeline Layout Binding Sequence: Each rendering pass uses the appropriate pipeline layout and descriptor set binding, but it’s worth verifying to rule out any layout-binding mixups:
Compute Pass: Binds compPipe and its layout compLayout, then binds the descriptor set dset at set=0
GitHub
. This is correct (the compute pipeline layout was created with the one descriptor set layout, and we pass the matching descriptor).
Volume Pass: Binds volumePipe and volumeLayout, then binds the same dset with volumeLayout
GitHub
. This is correct usage – the volume pipeline’s layout expects the same set0 (positions/velocities) which we provide. The fragment shader in volume_raymarch.frag reads the position buffer (binding 0) to sample particle positions for the volumetric effect, so it’s crucial that stageFlags included fragment (it does) and that we issued a memory barrier for compute?fragment (we’ll address the barrier shortly).
Particle Pass (Mesh Shader Path): Binds meshPipe and meshLayout, then binds dset with meshLayout
GitHub
GitHub
. The mesh shader uses the position buffer (and possibly velocity) as well, so this is expected.
Particle Pass (Vertex Shader Fallback): Binds gfxPipe with gfxLayout, then binds dset with gfxLayout
GitHub
. The instanced vertex shader reads pos[id] from the SSBO
GitHub
, so again this is correct.
Wireframe Pass: We need to ensure a similar pattern. If the wireframe pipeline has its own pipeline layout (say wireframeLayout), we must bind the correct descriptor set or none at all, depending on whether the wireframe shader uses the SSBOs. Ideally, the wireframe’s vertex shader should not need the particle SSBO at all (it can have its own vertex buffer for line endpoints), so its pipeline layout could omit the descriptor set entirely. In that case, binding the particle descriptor for the wireframe would be unnecessary (and a no-op or potential validation issue if done). If, however, the wireframe pipeline was (perhaps mistakenly) set up to reuse the existing descriptor set layout, then the code might be binding dset to it as well. That wouldn’t by itself cause a visible bug (unused descriptor binding is harmless), but it’s extra work we don’t need. In summary, no obvious pipeline layout binding errors were found in the provided code – each pass binds the descriptor with the matching pipeline layout. The main concern for the wireframe is ensuring it has the right pipeline layout and that we call the right binds (and dynamic states) around it.
Missing Memory Barrier for Fragment Stage: One oversight in the current command flow is the memory barrier after the compute dispatch. The code inserts a barrier to make compute shader writes (to the SSBOs) available to the mesh shader (storage read)
GitHub
. However, the barrier’s dstStageMask does not include the fragment stage, even though the volume fragment shader also reads the position buffer. Currently it is:
mem.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
mem.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
mem.dstStageMask = VK_PIPELINE_STAGE_2_MESH_SHADER_BIT_EXT;
mem.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
This covers compute ? mesh/vertex, but not compute ? fragment. If the volume pass runs in the same frame, the fragment shader could sample outdated or partially written position data (especially on GPUs with separate compute/graphics queues or with relaxed ordering). In a single-command-buffer scenario, the execution order guarantees the compute dispatch happens before the draws, but without a memory barrier, the compute writes might still reside in caches and not be visible to the fragment stage. This could lead to subtle artifacts in the volumetric effect (e.g. using last frame’s or partial positions). It likely isn’t the cause of the “vertical strand” bug (that’s almost certainly the scissor issue), but it is a correctness issue we need to fix. We’ll update the barrier to include VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT (and also cover the vertex shader when mesh shaders are not used).
Summary: The core problems are that the simulation is confined to 2D with wraparound and no real collision handling, and the rendering doesn’t use a real camera transform. The wireframe pass introduced a new bug, almost certainly due to not resetting dynamic state or using an improper state, leading to the vertical line of particles. Descriptor layouts and binding usage seem consistent across passes, but we will maintain vigilance when adding the wireframe to ensure no misuse. Finally, a missing memory barrier for the fragment stage needs correction to integrate the volumetric pass properly.
B. Implementation Plan and Proposed Changes
1. Implement True 3D Confinement and Bounce in Compute Shader
We will upgrade the particle simulation to three dimensions and replace the wraparound with physically plausible collisions against a containing volume (starting with a sphere of radius R). Key changes in shaders/particles.comp.glsl:
Use vec3 for positions/velocities: Currently each particle’s data is in a vec4 but only xy are used (z is always 0, w may be a dummy). We will treat xyz as the 3D position or velocity, and use w only if needed for padding or an extra property. The compute shader will operate on vec3 positions and velocities (stored in the existing vec4 slots). Initially, we can ignore the w component or use it to store something like an “alive” flag if needed (not required here except to keep 16-byte alignment).
Remove mod() wrapping: Instead of teleporting particles with mod, we detect when a particle goes out of bounds and respond with a bounce. For a spherical volume, this means if length(p) > R (particle is outside the sphere of radius R), we reflect its trajectory.
Sphere collision response: When a particle crosses the sphere boundary:
Project it onto the sphere surface: We find the outward normal n = normalize(p) (pointing from sphere center to the particle). We clamp the particle’s position to the sphere surface by setting p = n * R. This places the particle exactly on the boundary.
Reflect velocity: We reflect the velocity vector v about the normal n. In GLSL, reflect(v, n) gives the reflection of v against a plane with normal n, effectively reversing the component of v along n. This simulates an elastic collision with the sphere surface.
Apply restitution: To make the bounce “lossy” or control elasticity, we multiply the reflected velocity by a restitution coefficient (e.g., 0.9 for a slight bounce energy loss, or 1.0 for a perfectly elastic bounce). We’ll make this a push constant so it’s tunable (pc.restitution).
Apply friction (tangential damping): Optionally, to simulate friction against the surface, we can damp the component of velocity tangent to the surface. One approach: after reflecting, project the velocity into normal and tangential components: v_n = dot(v, n)*n (normal component) and v_t = v - v_n (tangential). We can then reduce the tangential component by a friction factor, e.g. v_t *= (1 - friction), where friction in [0,1] is another parameter (pc.friction). For example, friction=0.2 would retain 80% of tangential speed on each bounce. Then recombine: v = v_n + v_t. This will make particles lose some tangential velocity upon collision, simulating a sliding or sticky bounce. If friction is 0, the bounce is purely elastic with no tangential loss.
(Alternatively, a simpler model is to just scale the entire velocity by a factor on collision to simulate energy loss, but the above gives more control.)
Push constants for volume parameters: We will extend the push constant structure for the compute shader. Currently it has { float dt; uint count; } (8 bytes)
GitHub
. We will replace count with the new parameters (since the shader can derive count from gl_NumWorkGroups * local_size_x or we keep it if needed, but it’s not strictly necessary to pass as push constant). For example:
layout(push_constant) uniform PC {
    float dt;
    float radius;
    float restitution;
    float friction;
} pc;
This is 16 bytes, which is within available push constant limits. We’ll supply radius (R), restitution, and friction from the CPU each frame (these can be constant or even compile-time for now, but push constants make them easy to tweak).
Global damping: We will keep the small damping factor on velocity each step (v *= 0.999 or so) to prevent particles from accelerating indefinitely or to generally stabilize the system. This simulates a tiny drag in the environment. We can leave this as a hardcoded factor or also expose it as a constant if desired.
Time step control: We continue to use pc.dt (delta time) from the CPU. Ensure the host is setting dt each frame (it is – they compute it each loop).
Update host code for push constants: In src/main.cpp, when we prepare the compute push constant data, we now need to send 16 bytes instead of 8. For example:
struct { float dt, radius, restitution, friction; } PCc;
PCc.dt = dt;
PCc.radius = 1.0f;      // example radius
PCc.restitution = 1.0f; // perfectly elastic
PCc.friction = 0.0f;    // no tangential friction
vkCmdPushConstants(cmd, compLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PCc), &PCc);
We will also adjust the pipeline layout creation for compLayout to specify a push constant range of 16 bytes (instead of the old 8 bytes) when creating the compute pipeline layout
GitHub
.
Initialize particles in 3D: We should give particles an initial z-position (and possibly z-velocity) so they occupy a 3D volume, not a flat disk. We can, for example, sample z from a uniform distribution in [-0.9, 0.9] similar to x and y. Another approach is to generate initial positions inside a sphere of radius ~0.9 by rejection sampling or spherical coordinates. A simple strategy: generate x,y,z independently in [-0.9,0.9] and if the point lies outside radius 0.9, discard and re-sample (or clamp it to surface). Given 1M particles, rejection might be mildly expensive at startup, but still fine. Even simpler: set z=0 initially (as it was) for now – that will effectively start them in a thin disk, but as soon as any velocity has a z component (which we can also introduce), they will spread out. Let’s at least initialize velocities with a small random z-component. In main.cpp, where velocities are initialized
GitHub
, set v[4*i+2] = V(rng) (a small random between -0.05 and 0.05, similar to x and y) instead of 0.0f. And for positions, you could initialize z to 0 as before or give it a tiny random offset too. To really fill the volume, you might sample z from the same distribution as x,y. We must be careful that no particle starts outside the radius – if we keep positions in [-0.9,0.9] on each axis, the farthest distance could be ~v3*0.9 ˜ 1.56 which is outside a unit sphere. If we plan R = 1.0, some initial particles would immediately get clamped in. To avoid that, we can initially pick points in a cube of side 1.8 and then clamp any that lie outside R=1.0 onto the sphere surface (or simply ensure R large enough to enclose the initial distribution). Perhaps easier: use R = 1.0 and initialize positions in [-0.8,0.8] for each axis to be well inside. This ensures a margin so the initial state has no collisions. We will document the chosen approach (say, R=1.0, initial positions ~U(-0.8,0.8) for x,y,z).
Sub-stepping for fast particles (optional): If a particle’s velocity is so high that it could cross the boundary between time steps, a single-step collision handling could miss the boundary and not reflect properly (tunneling through). For our scenario (1M particles, presumably moderate velocities), this is likely not a big issue. We can mention that if dt is large or velocities high, one might implement a loop that sub-divides the step or iteratively resolves if length(p) > R+... multiple times. But given the small random velocities (±0.05) and dt on the order of maybe 1/60s, particles won’t travel more than a tiny fraction of the volume per frame. We can skip this complexity unless needed later.
Diff snippet for particles.comp.glsl: Below is how the shader’s main loop will look after modifications (comments indicate new vs old):
// OLD push_constant layout (2D):
// layout(push_constant) uniform PC { float dt; uint count; } pc;

// NEW push_constant layout (3D + volume params):
layout(push_constant) uniform PC {
    float dt;
    float radius;
    float restitution;
    float friction;
} pc;

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= /*pc.count*/ gl_WorkGroupSize.x * gl_NumWorkGroups.x) return; 
    // ^ can remove count and just ensure dispatch covers all particles

    vec3 p = pos[i].xyz;
    vec3 v = vel[i].xyz;

    // Integrate motion
    p += v * pc.dt;

    // Sphere collision detection
    float R = pc.radius;
    if (dot(p, p) > R*R) {              // if outside sphere
        vec3 n = normalize(p);          // surface normal at collision point
        p = n * R;                      // clamp position to sphere surface
        // Reflect velocity on surface
        v = reflect(v, n);
        // Apply restitution (bounce energy loss)
        v *= pc.restitution;
        // Apply friction (damp tangent component)
        vec3 v_n = dot(v, n) * n;       // normal component
        vec3 v_t = v - v_n;             // tangential component
        v = v_n + v_t * (1.0 - pc.friction);
    }

    // Global damping (air drag)
    v *= 0.999f;

    pos[i] = vec4(p, 1.0);
    vel[i] = vec4(v, 0.0);
}
This change will ensure particles remain within a sphere of radius pc.radius (no more escaping or wrapping) and bounce naturally. By tuning pc.restitution and pc.friction, we can control how “bouncy” and “sliding” the collisions are. For initial testing, you might use restitution = 1.0 and friction = 0.0 to simulate perfectly elastic, frictionless billiard-ball-like bounces off the sphere. Later, you can play with values (e.g., restitution 0.9, friction 0.2) to see more dissipative behavior. We will update the host code to set these push constant values each frame (or once if constant). Additionally, update the descriptor or pipeline layout if needed: since we aren’t changing the descriptor bindings, the descriptor set remains as is. Only the push constant size for the compute pipeline layout changes (from 8 to 16 bytes).
2. Introduce a Proper Camera (Orbit/Pan/Zoom) with View-Projection Transform
We will implement a real camera system so we can orbit around the particle volume, pan, and zoom, with the particles and wireframe correctly projected. This involves both input handling and mathematical transforms:
Camera Parameters: We define a camera position, a focal point (target) and an up vector. For an orbit camera, the target is typically the center of the volume (e.g., the origin). We can store spherical coordinates for the camera or angles:
cameraYaw (rotation around the vertical Y axis),
cameraPitch (rotation up/down),
cameraDistance (radius of orbit – how far the camera is from the target).
cameraTarget (a 3D point to look at, initially the origin (0,0,0)).
For example, start with cameraYaw = 0°, cameraPitch = 0° (looking from positive X axis or so), and cameraDistance = 2.5 (so the camera is 2.5 units from the origin – if the sphere radius is 1, this gives a good view).
GLFW Input Controls: We’ll use GLFW to capture mouse and scroll input.
Orbit (RMB drag): When the right mouse button is held, we interpret mouse movement (dx, dy) as changes in yaw and pitch. For instance, cameraYaw += dx * sensitivity, cameraPitch += dy * sensitivity. A small sensitivity (e.g., 0.3 degrees per pixel) will do. Clamp cameraPitch to avoid flipping (e.g., between -89° and +89° so we don’t cross the poles and invert up vector).
Pan (MMB drag): Panning moves the target point within the view plane. This is a bit more involved: one way is to translate the camera target by an amount proportional to mouse movement and distance. We can compute a right vector and up vector for the camera (in world space) and move the target opposite to camera motion. For example, if the user drags right with MMB, we shift the target right relative to the camera by some factor. Specifically: if dx, dy are mouse deltas, define a pan speed (like 0.002 * distance). Then do cameraTarget += -dx * panSpeed * cameraRight + dy * panSpeed * cameraUp. (Note the signs: moving mouse right should move the scene target right relative to camera, which means move the cameraTarget left in world to compensate).
Zoom (Mouse wheel): On scroll, adjust cameraDistance. For example, cameraDistance *= 0.95^scrollDelta or simply cameraDistance -= scrollDelta * zoomSpeed. We must clamp this to some min and max (e.g., min ~0.5 so we don’t go inside the sphere, max maybe 10 or whatever is reasonable for overview).
In code, we can use GLFW callbacks or poll within the loop:
glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED); // if capturing
// In the main loop:
if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS) {
    double xpos, ypos;
    glfwGetCursorPos(window, &xpos, &ypos);
    double dx = xpos - lastMouseX;
    double dy = ypos - lastMouseY;
    cameraYaw   += dx * 0.3f;
    cameraPitch += dy * 0.3f;
    cameraPitch = std::clamp(cameraPitch, -89.0f, 89.0f);
}
if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_MIDDLE) == GLFW_PRESS) {
    // Compute right and up vectors for camera
    glm::vec3 camDir = glm::normalize(cameraTarget - cameraPos);
    glm::vec3 worldUp(0,1,0);
    glm::vec3 camRight = glm::normalize(glm::cross(worldUp, camDir));
    glm::vec3 camUp    = glm::normalize(glm::cross(camDir, camRight));
    cameraTarget += (-dx * panSpeed * camRight) + (dy * panSpeed * camUp);
}
// Scroll callback can update cameraDistance
(We would retrieve dx, dy from cursor position differences; lastMouseX/Y updated each frame when using raw input mode, etc. The exact integration with your loop will depend on how you set up event callbacks or polling.)
Compute View-Projection Matrix: Each frame, after updating the camera parameters from input, we compute a 4×4 view-projection matrix. We can use GLM (since you already include GLM in other parts, if available) or manual math:
Camera Position: Convert spherical coords (yaw, pitch, distance) to Cartesian. Assuming yaw=0 at +X axis, pitch=0 at horizontal plane, for example:
float yawRad   = glm::radians(cameraYaw);
float pitchRad = glm::radians(cameraPitch);
glm::vec3 camPos;
camPos.x = cameraTarget.x + cameraDistance * cos(pitchRad) * cos(yawRad);
camPos.y = cameraTarget.y + cameraDistance * sin(pitchRad);
camPos.z = cameraTarget.z + cameraDistance * cos(pitchRad) * sin(yawRad);
This gives camPos, the camera’s world coordinates.
View Matrix: Use glm::lookAt(camPos, cameraTarget, upVector) where upVector = (0,1,0) if pitch is not ±90. This produces the view matrix (transforms world to camera space). If not using GLM, we can construct it by building the camera basis:
forward = normalize(cameraTarget - camPos) (direction camera looks).
right = normalize(cross(forward, worldUp)).
up = cross(right, forward) (recompute up to ensure orthogonal).
Then form a 4x4 matrix where the rotation part is { right, up, -forward } as columns (or rows depending on convention) and translation part is -camPos·(basis), etc. But using GLM is less error-prone.
Projection Matrix: We choose a perspective projection. For a typical view, 45° field of view, aspect ratio = width/height of the framebuffer, near plane ~0.1, far plane ~ (maybe 100 or whatever covers the distance). Using GLM:
glm::mat4 proj = glm::perspective(glm::radians(45.0f), aspect, 0.1f, 100.0f);
Note: GLM’s perspective gives a matrix that expects a column-vector convention and a depth range of [-1,1]. Since Vulkan’s clip space is also [-1,1] for Z, this is fine. We just need to ensure the Y coordinate isn’t flipped (GLM by default does OpenGL convention where +Y is up in NDC, which matches our usage since we haven’t inverted Y).
Combine ViewProj: glm::mat4 viewProj = proj * view;.
Pass to shaders: We will send this matrix (16 floats) to the particle render shaders (both mesh and vertex pipeline) and the wireframe pipeline via push constants. We already decided on push constant for compute; for graphics, we can have a separate push constant block. Currently, particles_billboard.vert uses a push constant with just float size and uint offset
GitHub
. We will expand that to:
layout(push_constant) uniform PC {
    mat4 viewProj;
    float pointSize;
} pc;
We drop the offset (assuming we always start at 0 index; if needed, we can keep an offset or just always use 0). The pointSize will represent the half-size of the billboard quad in world units. In the old code it was a clip-space half-size, but now we want it in world space (say our particles represent something like 0.02 units in radius in world). We can use the same numeric value as before (e.g., 0.01) but now interpret it as world-space. We will adjust how we apply it below.
Billboard Facing and Sizing: Ensuring the quads face the camera and have consistent size in world units:
In the vertex shader, after we transform the particle’s center to clip space, we cannot simply add a fixed offset to gl_Position as we did in 2D, because that offset needs to be oriented toward camera right/up directions and also respect perspective. The approach:
Option A: Compute the corner offsets in camera space or screen space.
Transform the particle’s world position to view space (multiply by just the view matrix).
In view space, the camera is at origin looking down -Z. So the axes in view space correspond to camera’s left-right (X) and up-down (Y). This means in view space, a billboard quad’s corners offset by (±size, ±size, 0) will be aligned with the camera plane.
So we can take the particle center in view space, add corner.x * pointSize to the view-space X coordinate and corner.y * pointSize to the view-space Y coordinate, then project that to clip.
However, doing this properly in the vertex shader requires us to have both view and projection matrices separate, or an inverse projection to go from clip to view. It might be simpler to do everything in world space using camera basis vectors:
Option B (preferred): Use camera right and up vectors passed from the CPU:
We can compute cameraRight and cameraUp in world space on the CPU (from the view matrix or from the spherical angles).
cameraRight = normalize(cross(camDir, worldUp)) where camDir = normalize(cameraTarget - camPos).
cameraUp = normalize(cross(cameraRight, camDir)) (this ensures orthonormal basis).
Pass these as part of the push constants (two vec3s). If using 16-byte alignment, we’ll pack them as vec4s or pad accordingly:
layout(push_constant) uniform PC {
    mat4 viewProj;
    vec4 camRight;  // .xyz used, .w padding
    vec4 camUp;     // .xyz used, .w padding
    float pointSize;
} pc;
This totals 16 (mat4) + 4+4 (two vec4) + 1 (float) = 25 floats (~100 bytes), which is within Vulkan’s minimum 128-byte push constant limit.
In the vertex shader, we do:
uint id = gl_InstanceIndex;  // particle index
vec3 worldPos = pos[id].xyz;
vec3 right = pc.camRight.xyz;
vec3 up    = pc.camUp.xyz;
// corner from 0/1 bits:
vec2 corner = vec2((gl_VertexIndex & 1u) != 0 ? 1.0 : -1.0,
                   (gl_VertexIndex & 2u) != 0 ? 1.0 : -1.0);
// Compute world-space vertex position of this corner
vec3 worldCornerPos = worldPos 
                     + right * (corner.x * pc.pointSize) 
                     + up    * (corner.y * pc.pointSize);
// Project to clip space
gl_Position = pc.viewProj * vec4(worldCornerPos, 1.0);
pc.vUV = corner * 0.5 + 0.5; // pass UV for fragment (unchanged)
This way, each quad is oriented such that one axis of the quad lies along camera right and the other along camera up, meaning it always faces the camera. The size on screen will vary with distance (perspective correct), because we’re moving the corner in world space by a fixed world length. A particle twice as far away will yield almost the same worldCornerPos difference but when projected it will appear smaller by the perspective division. This fulfills “screen-aligned quads sized in world units.”
We’ll implement the above in the particles_billboard.vert shader. This replaces the old method where corner * pc.size was added directly to clip coords
GitHub
.
Note: We must remove the usage of gl_InstanceIndex + pc.offset (we can just use gl_InstanceIndex since we aren’t implementing an offset for subsets – presumably not needed unless we draw a subset of particles).
Also ensure the pipeline’s input assembly is still triangle strip (it is, unchanged) and vertex input is none (same as before). The shader now uses push constants of ~100 bytes, so we must update the pipeline layout for the graphics pipeline to push constant range = 100 and stageFlags = VERTEX (since we use it in vertex shader).
Apply to Mesh Shader: The mesh shader path can be updated similarly. The mesh shader currently expects a push constant with (mat4 + vec2 viewport)
GitHub
. We will modify it to accept the full viewProj matrix (and possibly camRight/camUp, though we could also calculate right/up in the mesh shader by deriving from the viewProj – but passing them is easier and consistent). We can mirror the approach:
Pass the same viewProj, camRight, camUp, and pointSize to the mesh shader via push constants (adjust pcMesh.size etc. accordingly).
In the mesh shader code (which generates vertices for each particle), for each particle we can compute the four corner positions in clip space similarly: start from world position, offset by ±right/±up * size, then multiply by viewProj to get clip coordinates.
Because mesh shaders allow us to generate the whole quad in one invocation, this is straightforward and similar to the vertex shader logic above, just done in the mesh shader’s task output to vertices.
By doing this, the mesh shader will produce identical results to the vertex shader path, but with potentially better performance at high particle counts (mesh shader can eliminate the instancing overhead).
We will ensure the mesh pipeline’s push constant range is updated (it was defined as sizeof(mat4)+sizeof(vec2) = 68 bytes
GitHub
, we will increase it to, say, 100 bytes as well). The pipeline layout for mesh will be recreated to include the new push constant size.
For now, to keep changes minimal, I will focus on getting the vertex shader path correct (since either path can be used). The mesh shader adjustments are analogous. If mesh shaders are primarily used on your target GPU (RTX 4060 Ti supports them, and your code enables them by default if available), we should definitely apply these changes to the mesh shader as well.
Update Host Code for Push Constants (Graphics): In src/main.cpp, when binding the particle graphics pipeline (whether mesh or vertex), we now need to push the camera matrices. We will compute viewProj as described and also camRight and camUp on the CPU. For example, using glm:
// After updating cameraYaw, cameraPitch, cameraDistance, cameraTarget from input:
glm::vec3 camPos = cameraTarget + // spherical to Cartesian as above
glm::mat4 view = glm::lookAt(camPos, cameraTarget, glm::vec3(0,1,0));
float aspect = float(extent.width) / extent.height;
glm::mat4 proj = glm::perspective(glm::radians(45.0f), aspect, 0.1f, 100.0f);
glm::mat4 viewProj = proj * view;
// Compute camRight and camUp in world space:
glm::vec3 camDir   = glm::normalize(cameraTarget - camPos);
glm::vec3 camRight = glm::normalize(glm::cross(camDir, glm::vec3(0,1,0)));
glm::vec3 camUp    = glm::normalize(glm::cross(camRight, camDir));
// Prepare push constant data for graphics
struct GraphicsPC {
    glm::mat4 viewProj;
    glm::vec4 camRight;
    glm::vec4 camUp;
    float pointSize;
} pcData;
pcData.viewProj = viewProj;
pcData.camRight = glm::vec4(camRight, 0.0f);
pcData.camUp    = glm::vec4(camUp, 0.0f);
pcData.pointSize = 0.01f; // world-space half-size of particle quad
vkCmdPushConstants(cmd, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pcData), &pcData);
The above assumes pipelineLayout is either gfxLayout or meshLayout depending on which pipeline we bound. We’ll do this in both the mesh and fallback cases. The value 0.01 for point size can be adjusted; it’s the radius of the quad in world units. If particles appear too small or large relative to the view, tweak this value. Note: We should remove the old push constant usage where it was just {size, offset}
GitHub
 and the instanced draw call. We will replace it with the new struct as shown and adjust the draw call:
For instanced (vertex shader) path, previously we did vkCmdDraw(cmd, 4, PARTICLE_COUNT, 0, 0) (4 vertices, N instances)
GitHub
. However, in the new approach, we actually use the instance ID in the shader and still draw instanced. That draw call can remain the same (4 vertices per instance, instance count = N). We did not change that fundamental approach in the VS; we only changed how the vertex positions are computed.
We must verify that using gl_InstanceIndex with instancing still works when we push a 100-byte constant – it should. The pipeline still has instancing enabled (set by that draw call).
In the earlier documentation you had, there was an issue noted that the shader expected non-instanced drawing (with 4*N vertices) vs instanced. However, since we reverted to the instanced method, we keep it consistent: we will continue to draw instanced and use gl_InstanceIndex. (This matches the current shader’s expectation). So vkCmdDraw(cmd, 4, PARTICLE_COUNT, 0, 0) remains correct if the vertex shader uses gl_InstanceIndex. Indeed in our modified shader, we still use gl_InstanceIndex. So that’s fine.
With a proper view-projection matrix in place, the particles will actually appear in perspective. You can orbit around the sphere with the right mouse, pan with middle, and zoom with scroll, and the particle cloud and wireframe sphere will respond correctly. Particles will no longer always stream left-right; instead the direction they move on screen will depend on your viewing angle, as expected in 3D. This addresses the camera part of the problem.
3. Add Wireframe Sphere Rendering (Volume Outline)
We will render a wireframe representation of the active volume (sphere) so you can visually confirm particles are confined. The approach:
Geometry Generation: We’ll generate line segments approximating a sphere wireframe. A simple method is to draw three great circles: one in the X-Y plane (equator), one in Y-Z, and one in X-Z. This gives a rough wireframe sphere outline. For a smoother sphere outline, we could draw multiple latitude/longitude lines, but three circles are often sufficient to convey a spherical boundary.
For each circle, choose a resolution (e.g., 64 segments). We create a list of points on the circle.
Circle in X-Y plane: Points: (R*cos?, R*sin?, 0) for ? from 0 to 2p.
Circle in Y-Z plane: (0, R*cos?, R*sin?).
Circle in X-Z plane: (R*cos?, 0, R*sin?).
We will create a CPU array of vertices for these. For example, 64 segments means 65 points (repeating the first at end) if using a line strip. If using line list, it would be 128 points with each adjacent pair making a segment.
We will likely use VK_PRIMITIVE_TOPOLOGY_LINE_STRIP with primitive restart to draw all three circles in one go (using an index buffer with an 0xFFFF restart delimiter between circles), or simply call vkCmdDraw for each circle separately. To keep it simple, we can do separate draws for each circle and avoid needing an index buffer or primitive restart.
The total number of vertices is small (3 * 64 ˜ 192). The memory overhead is trivial. We’ll allocate a small vertex buffer for these line vertices.
For example, in code:
std::vector<glm::vec3> wireframeVertices;
int segments = 64;
// XY circle
for(int i=0;i<=segments;i++){
    float theta = 2 * M_PI * float(i) / segments;
    wireframeVertices.push_back({ R*cos(theta), R*sin(theta), 0.0f });
}
int xyCount = wireframeVertices.size();
// YZ circle
for(int i=0;i<=segments;i++){
    float theta = 2*M_PI*float(i)/segments;
    wireframeVertices.push_back({ 0.0f, R*cos(theta), R*sin(theta) });
}
int yzCount = wireframeVertices.size() - xyCount;
// XZ circle
for(int i=0;i<=segments;i++){
    float theta = 2*M_PI*float(i)/segments;
    wireframeVertices.push_back({ R*cos(theta), 0.0f, R*sin(theta) });
}
int xzCount = wireframeVertices.size() - (xyCount+yzCount);
// Now wireframeVertices contains all points.
We actually might not even need to repeat the first point if we draw with line strip and then break; but repeating ensures closure if drawn alone.
Buffer Allocation: Create a VkBuffer for these vertices with usage VK_BUFFER_USAGE_VERTEX_BUFFER_BIT. Using VMA, something like:
Buffer wireframeVBO;
VkBufferCreateInfo vbInfo{...};
vbInfo.size = wireframeVertices.size() * sizeof(glm::vec3);
vbInfo.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
VmaAllocationCreateInfo allocInfo{};
allocInfo.usage = VMA_MEMORY_USAGE_CPU_TO_GPU; // or GPU only, but CPU_TO_GPU since we'll fill from CPU
vmaCreateBuffer(allocator, &vbInfo, &allocInfo, &wireframeVBO.buf, &wireframeVBO.alloc, &wireframeVBO.info);
// Map and copy data:
void* data;
vmaMapMemory(allocator, wireframeVBO.alloc, &data);
memcpy(data, wireframeVertices.data(), vbInfo.size);
vmaUnmapMemory(allocator, wireframeVBO.alloc);
This allocates and fills the vertex buffer with the sphere line points.
Wireframe Shaders: We need a simple vertex and fragment shader for the wireframe:
Vertex Shader (wireframe.vert): This will take the vertex positions (which are in world space, assuming we generated coordinates centered at origin) and transform them by the view-projection matrix to clip space. If we generated the vertices at radius R already (i.e., positions already scaled by R), we don’t even need to supply R separately – they’re in the buffer. However, if we want to be flexible (e.g., draw other volumes like cube later by regenerating data), we could also pass R as a uniform. But since we likely will regenerate geometry for different shapes, let’s keep it simple: assume the buffer was built for the current volume dimensions.
The vertex shader will have:
#version 460
layout(location=0) in vec3 inPos;        // vertex position in world space
layout(push_constant) uniform PC {
    mat4 viewProj;
} pc;
void main() {
    gl_Position = pc.viewProj * vec4(inPos, 1.0);
}
That’s it – we multiply by the same camera matrix we computed.
Fragment Shader (wireframe.frag): We can output a constant color for the lines, e.g., white or bright green for contrast. Also possibly an alpha < 1 for transparency if desired (blending already enabled for particles/volume, but we might render lines without blending since they’re distinct).
#version 460
layout(location=0) out vec4 outColor;
void main() {
    outColor = vec4(1.0, 1.0, 1.0, 1.0);  // solid white lines
}
We can refine the color (maybe tie it to volume type or something) later.
We will compile these to SPV and include them in the build (update shaders/CMakeLists.txt to add wireframe.vert and wireframe.frag if using a shader build system).
Pipeline Creation for Wireframe: In src/main.cpp, create a graphics pipeline for the wireframe:
Shader stages: load the wireframe.vert.spv and wireframe.frag.spv into shader modules. (Similar to how fullscreenVert and volumeFrag are loaded
GitHub
).
Vertex input: We do have vertex buffer data now (positions), so we need to define a vertex input binding. This is unlike the particle pipeline which had no vertex attributes. For the wireframe:
Binding 0: rate = per-vertex, stride = 3×float = 12 bytes.
Attribute 0: location=0, format = VK_FORMAT_R32G32B32_SFLOAT, offset 0.
We will create a VkPipelineVertexInputStateCreateInfo with these (binding desc and attribute desc).
Input assembly: topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP (or LINE_LIST if we prefer). I will choose LINE_LIST for simplicity of not dealing with closing the loop (we can generate each segment explicitly). Actually, since we already duplicated the first vertex for closure in the data, using LINE_STRIP is straightforward. But if we separate draws per circle, we can use LINE_STRIP for each circle without needing primitive restart. We’ll likely do multiple draws anyway, so LINE_STRIP is fine.
Rasterizer: set polygonMode = VK_POLYGON_MODE_FILL or VK_POLYGON_MODE_LINE? We are drawing lines primitives, so polygonMode can remain FILL (it’s irrelevant for line primitives, polygon mode matters for filled polygons). We do want them rasterized as lines, which is implicit when using line topology. We should set lineWidth = 1.0f (which we do; but note: if we ever wanted thicker lines, we’d need to enable wideLines feature and set lineWidth dynamically. Probably 1px lines are fine).
Cull mode: none (doesn’t matter for lines).
Depth testing: This is an important choice. If we had a depth buffer, enabling depth test for the wireframe would occlude the far side of the sphere by particles or by itself properly. Currently, we have no depth buffer in the pipeline (we never created a depth attachment for the dynamic rendering; we only had color). If we want correct layering of lines and particles, we might consider adding a depth attachment and doing depth testing. However, adding a depth buffer for 1M particles might impact performance (though mostly it’s fill rate bound, and they are blending anyway so depth test might not cull many fragments because all particles are translucent or could be drawn anyway).
To keep things simple and avoid the overhead, we can render the wireframe with depth test disabled for now. That means the sphere outline will always be drawn over the volume background, and then the particles will be drawn on top of the lines (since we draw lines first then particles). This will make the sphere appear as a full wireframe outline even if some particles are in front of parts of it. It might not be visually ideal (if a particle is in front, ideally it should obscure the line behind it), but because the particles are alpha blended and not super opaque, you might still see the lines through them anyway. We can refine this after verifying basic functionality.
If you prefer, we can enable depth test for the wireframe lines and introduce a depth buffer. If doing so, we’d need to:
Create a depth image for the swapchain size (e.g., VK_FORMAT_D32_SFLOAT).
Include a VkRenderingInfo.pDepthAttachment in vkCmdBeginRendering.
Clear depth each frame.
Set wireframe and particle pipelines’ depth-stencil state: depthTestEnable = VK_TRUE, depthWriteEnable = appropriate (for lines, we might do write disabled so they don’t occlude particles; for particles, probably write enabled if we want correct particle overlapping? But particles are blended, so sorting issues arise; perhaps better to leave particles blending without depth writes – this is a complex topic: transparent particles typically don’t write depth and you order them back-to-front or use OIT. We are not doing sorted rendering, they just blend in any order which approximates some effect).
For simplicity, I will not introduce a depth buffer in this patch. We will draw wireframe first, then particles. This way, all particles (regardless of depth) will appear on top of the wireframe. Given the nature of a translucent particle cloud, this might be acceptable. We can revisit this if needed (the acceptance criteria doesn’t explicitly demand correct occlusion, just that it’s at the right place/scale).
Color blending: We can use a simple opaque line (blend disabled or enable with pre-multiplied alpha = 1, but since outColor alpha=1, it’s the same either way). To avoid any unintended transparency, we can turn off blending for the wireframe pipeline (colorWriteMask all, blendEnable = VK_FALSE). The lines will then render in the solid color provided. This won’t interfere with the particle blending done later because each pipeline has its own blend state. It’s fine for the lines to be solid.
Dynamic state: We must ensure the wireframe pipeline uses dynamic viewport and scissor, just like the others, to avoid the bug we saw. So add VK_DYNAMIC_STATE_VIEWPORT and SCISSOR in a dynamic state create info and include it in the pipeline create info (just as with the other pipelines
GitHub
GitHub
). If previously we forgot, this is the fix. With dynamic state enabled, we rely on the vkCmdSetViewport/Scissor(cmd,0,1,...) calls we already do at the start of rendering
GitHub
 to apply to this pipeline as well.
Pipeline Layout: The wireframe shaders only need a push constant for the viewProj matrix (16 floats, 64 bytes). We can create a new descriptor set layout for wireframe if we wanted to pass anything via UBO, but we have none. So the simplest is: pipeline layout with no descriptor sets and a push constant range of 64 bytes for vertex stage. Alternatively, we could reuse the existing descriptor set (set0 with pos/vel) in the layout just to keep all pipelines using set0 (even though wireframe vert doesn’t use it). There’s no harm in that, but it’s cleaner to not include unused sets. I’ll opt to not include it (setLayoutCount=0). So:
VkPushConstantRange pcRange{};
pcRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
pcRange.offset = 0;
pcRange.size = sizeof(float)*16;
VkPipelineLayoutCreateInfo plCI{...};
plCI.setLayoutCount = 0;
plCI.pushConstantRangeCount = 1;
plCI.pPushConstantRanges = &pcRange;
VK_CHECK(vkCreatePipelineLayout(device, &plCI, nullptr, &wireframeLayout));
If for some reason we want to reuse the common descriptor set (say, to pass radius via a UBO instead of baking it in vertices), we could set setLayoutCount=1 with setLayout (same as others) and then bind dset. But as decided, it’s not needed.
Pipeline Creation: Similar to others:
VkPipelineShaderStageCreateInfo wfStages[2] = { wfVertStageInfo, wfFragStageInfo };
VkPipelineVertexInputStateCreateInfo vis{...}; // with our binding & attribute
VkPipelineInputAssemblyStateCreateInfo ia{...}; ia.topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
VkPipelineRasterizationStateCreateInfo rs{...}; rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.lineWidth = 1.0f;
VkPipelineDepthStencilStateCreateInfo dsState{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
dsState.depthTestEnable = VK_FALSE;
dsState.depthWriteEnable = VK_FALSE;
// (If we had a depth buffer and wanted depth test, set Enable=VK_TRUE etc.)
VkPipelineColorBlendAttachmentState cbAtt{...}; 
cbAtt.colorWriteMask = 0xF; cbAtt.blendEnable = VK_FALSE;
VkPipelineColorBlendStateCreateInfo cb{...}; cb.attachmentCount = 1; cb.pAttachments = &cbAtt;
VkPipelineViewportStateCreateInfo vp{...}; vp.viewportCount=1; vp.scissorCount=1;
VkDynamicState dynStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
VkPipelineDynamicStateCreateInfo dyn{...}; dyn.dynamicStateCount = 2; dyn.pDynamicStates = dynStates;
VkGraphicsPipelineCreateInfo pipeInfo{...};
pipeInfo.stageCount = 2;
pipeInfo.pStages = wfStages;
pipeInfo.pVertexInputState = &vis;
pipeInfo.pInputAssemblyState = &ia;
pipeInfo.pViewportState = &vp;
pipeInfo.pRasterizationState = &rs;
pipeInfo.pMultisampleState = &ms;           // reuse ms from earlier (1 sample, no MSAA)
pipeInfo.pDepthStencilState = &dsState;
pipeInfo.pColorBlendState = &cb;
pipeInfo.pDynamicState = &dyn;
pipeInfo.layout = wireframeLayout;
pipeInfo.pNext = &renderInfo;               // use same dynamic rendering format info (swapchain format)
VK_CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipeInfo, nullptr, &wireframePipe));
That creates the wireframe pipeline.
Command Buffer Integration: We will insert the wireframe draw calls in the command buffer after drawing the volume (background) but before drawing the particles. The rendering order will be:
BeginRendering (color attachment).
If volume enabled, draw volume fullscreen pass (background plasma).
Bind wireframe pipeline and draw sphere lines.
Bind particle pipeline (mesh or instanced) and draw particles.
End rendering and present.
We do it before particles so that particles (which are alpha-blended) can appear on top of the lines when they overlap. This makes it easier to see particles inside the sphere; if we drew lines last, the lines would always overlay the particles, which might be distracting given the high particle count. By drawing lines first, then particles, nearby particles can slightly obscure the lines (since no depth test, they’ll just visually layer due to order). If we enabled depth testing in the future, the draw order could be swapped (it wouldn’t matter with proper depth test – lines behind particles would be hidden automatically – but with blending and no depth, draw order defines visibility). The actual code:
if (enableWireframe && wireframePipe != VK_NULL_HANDLE) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wireframePipe);
    // If wireframeLayout has no descriptor sets, we skip binding sets.
    // Push camera matrix:
    vkCmdPushConstants(cmd, wireframeLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(glm::mat4), &viewProjMatrix);
    // Bind vertex buffer:
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &wireframeVBO.buf, &offset);
    // Draw each circle:
    vkCmdDraw(cmd, xyCount, 1, xyStartIndex, 0);
    vkCmdDraw(cmd, yzCount, 1, yzStartIndex, 0);
    vkCmdDraw(cmd, xzCount, 1, xzStartIndex, 0);
}
Here xyStartIndex=0, yzStartIndex=xyCount, xzStartIndex=xyCount+yzCount for example. These values correspond to how we laid out the vertices in the buffer. We recorded those counts when generating the geometry. Each vkCmdDraw draws one circle’s worth of line strip. We don’t need to use vkCmdBindDescriptorSets at all for this pipeline (assuming no descriptor set in layout). If we had included the descriptor set, we would bind it (though it’s unused in shader). We do need to push the viewProj matrix (64 bytes) so the shader can transform the vertices. We already computed viewProjMatrix in the camera step (use the same one here to ensure the wireframe aligns perfectly with particle drawing). If we eventually unify and just use one push constant for all (like we might have the same viewProj for particles, we could reuse it, but since particle pipeline has additional stuff in its push constant, it’s easier to just push again for wireframe with its own layout).
Match Wireframe with Volume: We assume the volume being rendered is a sphere of radius R (like the confinement). If in future you switch to torus or cube, you’d likely also update the wireframe geometry to match (or have multiple and choose one). For now, we’ll assume sphere. The wireframe sphere should visually coincide with the bounce boundary. If we use R=1.0 in compute, we must ensure the wireframe vertices were generated with the same R. In the example above, we did use R in generating vertices. So if we set pc.radius = 1.0f for compute, we should also generate the wireframe for R=1.0. If we ever change radius dynamically, we should regenerate or have a way to scale the wireframe (e.g., push constant scale). A simpler approach is to just regenerate if needed, since radius changes are not frequent in a running sim typically.
This wireframe pass will fix the “invisible/linear constraint” visual issue – you will clearly see the spherical boundary. And with the compute changes, particles will actually bounce off that sphere instead of hugging an invisible line. Addressing the “vertical strand” bug: By using dynamic viewport/scissor in the wireframe pipeline and re-setting them (or leaving them from the initial call), we ensure the wireframe draw does not alter the viewport/scissor state for subsequent draws. As an extra safety, we can re-call vkCmdSetViewport and vkCmdSetScissor after binding the wireframe pipeline too (though it’s not strictly necessary if state is dynamic and inherited, it can guard against any mishap). Likewise, before drawing the particle pipeline, we can set viewport/scissor again. Setting the viewport/scissor to full framebuffer is very cheap (just a couple of values) and can be done before each pipeline’s draws to be absolutely sure. This guarantees that the particles won’t collapse into a thin line due to any rogue state. (In summary, the wireframe pipeline introduction involves creating the new pipeline and drawing it. We’ve taken care to ensure dynamic state is consistent to solve the vertical strand issue. We should verify that after these changes, the weird vertical line of particles is gone – it should be, since that was likely scissor state left at width=1 from a misconfigured pipeline. Our pipeline uses dynamic scissor equal to the whole screen, so no such leftover narrow region.)
4. Ensure Descriptor & Pipeline Layout Consistency Across All Passes
To avoid any descriptor-related pitfalls when adding these changes, we will maintain a unified descriptor set layout for all pipelines that need access to the particle buffers, and ensure each pipeline uses the correct pipeline layout at bind time:
Unified Descriptor Set Layout: As noted, set 0 is defined with:
Binding 0: VK_DESCRIPTOR_TYPE_STORAGE_BUFFER for positions (vec4 per particle), with stageFlags = COMPUTE | VERTEX | MESH_EXT | FRAGMENT.
Binding 1: same type for velocities, same stageFlags.
This single VkDescriptorSetLayout is used to create all pipeline layouts that involve particle data. In our new design, the compute, particle (mesh and VS), and volume pipelines all include this set layout in their pipeline layouts. The wireframe pipeline does not need it (and we created its layout without it). This is fine – the wireframe doesn’t access the particle SSBOs.
For clarity, here’s the unified layout for set=0 that we use:
Binding	Descriptor Type	Resource	Stages
0	STORAGE_BUFFER	Particle positions SSBO	COMPUTE, VERTEX, MESH, FRAGMENT
1	STORAGE_BUFFER	Particle velocities SSBO	COMPUTE, VERTEX, MESH, FRAGMENT
All pipeline layouts for the respective passes include this layout at set index 0 (except wireframe as noted). This means we can bind the same descriptor set (dset) containing our two buffers before any of those pipelines and it will be valid.
Push Constant Ranges: We are introducing different push constant structures for different pipelines:
Compute: 16 bytes (dt, radius, restitution, friction).
Particle Graphics: ~100 bytes (viewProj, camRight, camUp, pointSize).
Volume: originally (inverse MVP 16*4 + cameraPos 4 + volumeParams 4 = 24 floats, 96 bytes).
Wireframe: 64 bytes (viewProj).
These cannot all be the same range in one pipeline layout, but since each pipeline has its own VkPipelineLayout, this is okay. We just need to ensure when pushing, we use the correct layout handle and size. We’ve done that by storing separate layouts (compLayout, gfxLayout, meshLayout, volumeLayout, wireframeLayout). The code will push the appropriate data to each before drawing.
Binding Sequences: As part of validation:
After creating each pipeline layout, we print its pointer (we’ll do this in diagnostics).
When binding descriptor sets, use the pipeline layout for that pipeline. For example, vkCmdBindDescriptorSets(..., *gfxLayout*, 0, 1, &dset, ...) right after binding gfxPipe. In the code, this is already done correctly
GitHub
. We will mirror that pattern for the wireframe if needed. (In our plan, wireframeLayout has no sets, so we won’t call vkCmdBindDescriptorSets for it at all. This avoids any possibility of using the wrong layout accidentally.)
No pipeline should try to use a descriptor that its layout doesn’t define. Our wireframe shader doesn’t sample the SSBO, so it doesn’t have those bindings. If we had mistakenly reused the same layout for wireframe, the descriptor set would still be bound but the shader wouldn’t use it – not a functional problem, just not clean. We chose not to reuse it, to avoid confusion and to reduce the chance of error (like forgetting to bind it and tripping a validation warning).
Descriptor Pool and Set: We are currently using one descriptor set for both buffers, allocated once at startup
GitHub
. This is fine since we never change it (no per-frame updates, just the initial write). 1M particles with two buffers – the descriptor pool count of 2 covers it. If we were to move to a single interleaved buffer in future, we’d reduce it to 1.
Memory Aliasing Check: We will double-check that the wireframe’s vertex buffer allocation does not accidentally overlap the SSBOs. Using VMA with distinct allocations as shown ensures it does not. Each make_ssbo call and our new VBO creation get separate VmaAllocation objects. The vertical strand bug being fixed by dynamic state suggests memory was likely fine. We will also ensure we do not free or reuse the particle SSBO memory for something else inadvertently. That’s not happening in this plan.
Stage Flags for Descriptor: One subtlety: we’ve added fragment-stage access to binding0 and binding1 already (it was done in code to allow volume fragment to read positions)
GitHub
. That’s good. If we ever have a need for the fragment shader to access velocity or other data, it’s already permitted. There is no mismatch like “one pipeline expecting a different descriptor layout” because we literally use the same setLayout handle everywhere. This uniformity is what prevents weird descriptor bugs.
If any pipeline doesn’t use a binding (e.g., vertex shader doesn’t use vel currently, fragment doesn’t use vel either), that’s fine – having it bound with no usage is not an error. The validation layers might give a performance warning about “binding 1 not used by pipeline” but that’s benign. We could refine stageFlags to exclude FRAGMENT for vel if we wanted, but it’s not necessary to function.
Future note: If we later unify position and velocity into one struct/buffer (as one of your earlier commits attempted), we’d make a new layout with a single binding. For now, we stick with two-binding layout since everything aligns with it.
5. Fix Synchronization Barriers and Dynamic State Usage
To finalize the implementation, we need to address the subtle issues around synchronization and state:
Memory Barriers (Compute ? Vertex/Mesh/Fragment): We will update the pipeline barrier after the compute dispatch to ensure all subsequent shader stages see the updated particle data. The simplest robust solution is to include both vertex (for instanced VS path) and fragment (for volume) in the dstStageMask, in addition to mesh. We can do this in one barrier by ORing the stage flags, since dstStageMask is a bitmask. For example:
VkMemoryBarrier2 memBarrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
memBarrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
// Ensure availability in whichever stage reads the SSBO next:
memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT 
                          | VK_PIPELINE_STAGE_2_MESH_SHADER_BIT_EXT
                          | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
memBarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
VkDependencyInfo depInfo{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
depInfo.memoryBarrierCount = 1;
depInfo.pMemoryBarriers = &memBarrier;
vkCmdPipelineBarrier2(cmd, &depInfo);
This replaces the old barrier
GitHub
. With this, no matter if we use the mesh pipeline or the fallback vertex pipeline, and whether the volume fragment reads the buffer, we have covered all cases:
Mesh shader will wait for compute writes (as before).
Vertex shader (if used) will also wait (added via VERTEX_SHADER_BIT).
Fragment shader will also wait (added).
We could also separate barriers (one for frag, etc.), but one barrier is enough.
Important: Because we ORed multiple stages in dstStageMask, we are effectively synchronizing compute writes with all those pipeline stages. This is slightly conservative (if mesh is in use, vertex stage doesn’t need it and vice versa), but that’s fine. It ensures correctness without noticeably affecting performance (these are all within the same command buffer sequence).
Re-issuing Viewport/Scissor: We already call vkCmdSetViewport and vkCmdSetScissor once at the start of the rendering (after beginning dynamic rendering) to set the full extents
GitHub
. Those functions set the state for any pipeline with dynamic viewport/scissor until it’s changed or the command buffer ends. Since all our pipelines (particle and wireframe) now use dynamic viewport/scissor, that single set is actually sufficient for all of them. However, to absolutely guarantee no issue:
We will call vkCmdSetViewport and vkCmdSetScissor immediately after binding each pipeline as well. This is often done defensively in case some state gets disturbed. For example:
vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wireframePipe);
VkViewport vp = {0.0f, 0.0f, (float)extent.width, (float)extent.height, 0.0f, 1.0f};
VkRect2D scissorRect = { {0,0}, extent };
vkCmdSetViewport(cmd, 0, 1, &vp);
vkCmdSetScissor(cmd, 0, 1, &scissorRect);
// then push constants, bind VBO, draw...
And similarly after binding the particle pipeline (though in that case we already set it at begin and nothing changed in between since wireframe uses dynamic state too). This is probably overkill, but it costs almost nothing and guarantees that even if, say, the wireframe pipeline had static state or a future change accidentally disables dynamic on one pipeline, we won’t suffer a surprise.
Ensuring the viewport/scissor covers the entire framebuffer for each draw call fixes the vertical line/strand artifact for good.
Volume Barrier (if needed): We added fragment to the barrier, which covers the volume’s SSBO read. The volume shader was reading the first 100 positions without a barrier originally. With our fix, by the time the volume fragment runs, the compute shader’s writes are visible, so the plasma effect will be in sync with particle positions.
Pipeline States Recap: We should ensure that after adding the depth-state (even if depthTest disabled) for wireframe, we haven’t introduced any conflicts. No, each pipeline has its own independent state in dynamic rendering. Particles pipeline we left with no depth (since none created). Volume pipeline had no depth. That’s fine.
VK_NULL_HANDLE layout bug check: There was a mention of a bug with a VK_NULL_HANDLE pipeline layout previously – presumably when volumeLayout wasn’t created due to a mistake. We’ve asserted and printed it
GitHub
. Our changes shouldn’t reintroduce anything like that; we are careful to create all layouts before use. Printing the layout pointers (see Diagnostics) will further assure this.
At this point, we will have a fully functioning system:
The compute pass yields 3D motion with bouncing.
The graphics passes use a real camera transform for both particles and wireframe, properly layered.
The volumetric background uses the updated camera (we should also feed the inverse viewProj to the volume shader now, not identity):
We should modify how we compute volumePC.invMVP in main.cpp. Currently, it’s set to identity
GitHub
, which was a placeholder. Now we have a true viewProj, so:
glm::mat4 invViewProj = glm::inverse(viewProj);
memcpy(volumePC.invMVP, glm::value_ptr(invViewProj), sizeof(volumePC.invMVP));
This way the fragment shader can reconstruct world rays for ray-marching correctly under camera moves. Also set volumePC.cameraPos to the camera position (camPos.x, camPos.y, camPos.z, 1.0) which we have. The rest (density, step, etc.) remains. This makes the plasma volume properly oriented with the camera.
We’ll be sure to push these updated values before vkCmdDraw for volume.
Performance considerations: All these changes (some extra math in shaders, more push constants, and the wireframe draw of ~200 vertices) are negligible relative to the cost of processing 1M particles. The bounce logic adds a branch per particle in the compute shader, but branch divergence is minimal here (most particles are inside sphere, those that go out execute a bit more code). This should not significantly hurt performance on the GPU – and certainly is far better than doing nothing (since correctness demands it). The camera transforms and additional outputs (right/up vectors) add a bit of CPU overhead each frame, but that’s trivial compared to 1M particle updates (which are GPU side anyway). Drawing 192 line vertices is also trivial. So we anticipate meeting the =120 FPS target easily, possibly with only a very minor drop (within a few percent, if that).
C. Additional Diagnostics and Validation Aids
To aid debugging and ensure our fixes work correctly (and help catch future issues early), we will add the following diagnostics:
Name Vulkan Objects: Use vkSetDebugUtilsObjectNameEXT to label key objects with human-readable names for RenderDoc or validation layer messages. For example, after creating each buffer or pipeline:
VkDebugUtilsObjectNameInfoEXT nameInfo{ VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT };
nameInfo.objectType = VK_OBJECT_TYPE_PIPELINE;
nameInfo.objectHandle = reinterpret_cast<uint64_t>(compPipe);
nameInfo.pObjectName = "ComputePipeline(Particles)";
vkSetDebugUtilsObjectNameEXT(device, &nameInfo);
Similarly name gfxPipe as "ParticlesInstancedPipeline", meshPipe as "ParticlesMeshPipeline", volumePipe as "VolumePipeline", wireframePipe as "WireframePipeline", and maybe the descriptor set as "ParticleDescriptorSet", buffers as "PositionSSBO", "VelocitySSBO", "WireframeVBO", etc. This way, in RenderDoc or validation logs, you see useful labels. This has zero runtime cost beyond a call at init.
Log Pipeline Layout Addresses: To detect any possible mix-up or misuse of pipeline layouts, we can print the pointer values of each pipeline layout when we create them and when we bind them:
After vkCreatePipelineLayout, do:
printf("Created compLayout = %p\n", (void*)compLayout);
printf("Created gfxLayout  = %p\n", (void*)gfxLayout);
... etc.
Also print the common setLayout handle (printf("DescriptorSetLayout = %p\n", (void*)setLayout);).
Then, before binding descriptor sets for each pipeline, we can print something like:
printf("Binding descriptor set with layout %p for pipeline %p\n", 
       (void*)compLayout, (void*)compPipe);
Or simpler, print at the start of each pass:
printf("[Debug] Beginning Compute pass (compLayout=%p)\n", (void*)compLayout);
...
printf("[Debug] Beginning Particle pass (gfxLayout=%p or meshLayout=%p)\n", ...);
These debug prints will quickly reveal if, say, we accidentally bound a descriptor with the wrong layout. For instance, if we ever saw a compLayout and gfxPipe mismatch in output, we’d know we made a mistake. Given our current code structure, this is unlikely (each section uses its own layout), but it’s a good sanity check.
Enable GPU-Assisted Validation and Best Practices: During development, it’s wise to enable these Vulkan validation features to catch subtle errors:
GPU-Assisted Validation can detect out-of-bounds access in shaders, etc., by instrumenting them.
Best Practices layer can warn of potential performance or usage issues.
We enable these by using the VkValidationFeaturesEXT struct when creating the Vulkan instance (since you are already enabling validation layers in InstanceBuilder). For example:
VkValidationFeaturesEXT valFeatures{ VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT };
VkValidationFeatureEnableEXT enables[] = { VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_EXT, 
                                          VK_VALIDATION_FEATURE_ENABLE_BEST_PRACTICES_EXT };
valFeatures.enabledValidationFeatureCount = 2;
valFeatures.pEnabledValidationFeatures = enables;
instanceCreateInfo.pNext = &valFeatures;
With VKB (vk-bootstrap), you might need to integrate this differently (perhaps by getting vkb::InstanceBuilder::enable_extension("VK_EXT_validation_features") and then applying pNext manually via InstanceBuilder::set_debug_utils_pNext(&valFeatures)). Once enabled, if there’s an issue like out-of-bounds descriptor array or incorrect barrier, the layers should flag it.
This does incur some performance overhead, so you’d use it in a debug build. It’s extremely useful if, say, our compute shader was indexing past the end of the buffer (which it isn’t, since we dispatch exactly as many as needed, but good in general).
RenderDoc Markers: We will annotate the command buffer with debug markers to delineate passes, which helps when capturing a frame in RenderDoc:
auto beginLabel = [&](VkCommandBuffer cmd, const char* name, glm::vec4 color) {
    VkDebugUtilsLabelEXT label{ VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT };
    label.pLabelName = name;
    label.color[0] = color.r; label.color[1] = color.g; label.color[2] = color.b; label.color[3] = color.a;
    vkCmdBeginDebugUtilsLabelEXT(cmd, &label);
};
auto endLabel = [&](VkCommandBuffer cmd) {
    vkCmdEndDebugUtilsLabelEXT(cmd);
};
...
beginLabel(cmd, "Compute Pass", {1,0,0,1});
// dispatch compute
endLabel(cmd);
beginLabel(cmd, "Volume Pass", {0,1,0,1});
// draw volume
endLabel(cmd);
beginLabel(cmd, "Wireframe Pass", {0,0,1,1});
// draw wireframe
endLabel(cmd);
beginLabel(cmd, "Particle Pass", {1,1,0,1});
// draw particles
endLabel(cmd);
This is optional but when you open RenderDoc, you’ll see those named regions, making it very quick to inspect each. We already set object names, so you can click on a draw and see e.g. “WireframePipeline” etc.
Confinement Toggle & Statistics: To verify that our bounce logic works, we can implement a runtime toggle and a debug statistic:
Toggle confinement: For debugging, it might be useful to turn off the bounce and go back to wrapping or no confinement to see the difference. We can do this by adding a boolean uniform or push constant. For instance, add uint doBounce; to the push constant (set it to 1 for bounce, 0 for no confinement). Then:
if (pc.doBounce == 0) {
    // old behavior (wrap)
    p = mod(p + R, 2*R) - R;
} else {
    if(dot(p,p) > R*R) { ... bounce ... }
}
But since this is purely for testing, we don’t necessarily want to complicate the shader further. Instead, we can simply not set the bounce logic in motion by picking friction/restitution = 0 and see them fly out – but that still wouldn’t wrap, they’d just fly off. So not quite the same.
Perhaps simpler: we can keep the code as-is and just compare results with an earlier run.
Another approach: compile two versions of the compute shader (one with bounce, one with wrap) and be able to switch pipelines. That’s overkill for testing.
We can skip a formal toggle. Our validation can rely on checking particle positions remain bounded.
Percentage of particles outside radius: After each compute dispatch (or every few frames in debug mode), we can read back or analyze how many particles violated the boundary (should be 0 with bounce on). Because our buffers are persistently mapped (we used VMA_ALLOCATION_CREATE_MAPPED_BIT), we can read the memory on the CPU. We should call vmaInvalidateAllocation if the memory is not HOST_COHERENT to fetch latest GPU writes. But we set the allocator with HOST_ACCESS_SEQUENTIAL_WRITE. On integrated memory or systems that allow direct mapping, this might let us read without explicit invalidate (not guaranteed – we should check memory flags).
In a debug build, we could do:
if (frameIndex % 60 == 0) { // check once per 60 frames
    vmaInvalidateAllocation(allocator, posSSBO.alloc, 0, VK_WHOLE_SIZE);
    float* pData = (float*)posSSBO.info.pMappedData;
    size_t countOutside = 0;
    for(uint32_t i=0; i < PARTICLE_COUNT; ++i) {
        float x = pData[4*i], y = pData[4*i+1], z = pData[4*i+2];
        if ((x*x + y*y + z*z) > R*R) {
            ++countOutside;
        }
    }
    printf("Outside particles: %.2f%%\n", 100.f * countOutside / PARTICLE_COUNT);
}
This will print (at most once per second if frame ~60fps) the percentage of particles outside the sphere. With our bounce logic, after initial transients, this should drop to 0%. If you see nonzero, it indicates some escape (or perhaps an error in barrier causing missed update – unlikely now).
If confinement is off (as a test, if you disable the bounce if in shader), that percentage would grow over time as many leave. It’s a good verification that our bounce works.
You don’t need to keep this running in release builds (it does O(N) CPU reading), but for testing the correctness, it’s very useful. We can wrap it in an #ifdef DEBUG or controlled by a key press.
Validation layers clean on new code: After implementing, we will run with Vulkan validation on. We expect no errors or warnings. Particularly watch for:
GPU-assisted errors (none expected if our buffer indexing and push constant sizes are correct).
Any warnings about descriptor use (shouldn’t be any new ones).
Best practices might warn if we have large push constants or if we use instancing vs mesh (not an issue), etc. We’ll handle any meaningful ones accordingly.
These diagnostics will help pinpoint if any part of the pipeline is not operating as intended.
D. Deliverables and Testing Plan
We will provide the changes as a Git patch or branch (call it, e.g., feature/3D-confinement-camera) containing modifications to the following files:
shaders/particles.comp.glsl: Updated to use 3D positions, sphere collision logic, and new push constant layout (dt, radius, restitution, friction). This implements item B1 above. After this change, particles will bounce off a sphere (no more wrapping). Source reference: The mod wrapping code around line 18-21 will be replaced with the bounce code
GitHub
.
shaders/particles_billboard.vert: Updated to apply the view-projection transform and orient quads to the camera. We add push constants for the matrix and possibly camera right/up vectors. The main function uses gl_InstanceIndex to fetch particle position and computes gl_Position = viewProj * vec4(worldPos + offsets, 1.0). This is the core of item B2 (for the VS path). The output should still provide vUV for fragment shader as before. Source reference: The original had gl_Position = vec4(p, 0.0, 1.0)
GitHub
, which will be replaced with the new calculation using the camera matrix.
shaders/particles_billboard.mesh: (If present in the repo) Updated similarly to use viewProj matrix for output positions, ensuring consistency with the VS path. If this mesh shader was not fully implemented or is stubbed, we will implement the quad expansion in it as described. (Essentially, it should mirror the logic of the VS but in mesh shader style: one mesh thread emits 4 vertices for one particle, using the push constant camera data.)
shaders/fullscreen.vert (if we want to adjust volume camera): Possibly not needed to change – the fullscreen vertex shader likely just outputs a screen-space triangle. It doesn’t use camera transforms. The volume fragment shader uses the push constants (invMVP, cameraPos) which we are now populating correctly. So no shader change needed for volume, just host side.
shaders/wireframe.vert & shaders/wireframe.frag: New files. A simple pair of shaders to render the wireframe lines:
wireframe.vert takes inPos (vec3) and multiplies by push constant mat4 viewProj.
wireframe.frag outputs a constant color.
These will be included in the project and compiled to SPV. We’ll update your build system (src/shaders/CMakeLists.txt or equivalent) to include these in the SPIR-V compilation list.
src/main.cpp: This is where the bulk of changes happen:
Particle buffer initialization: Possibly adjust BUF_BYTES if needed (we keep two buffers but just note that we now utilize the z component). Set initial z positions and z velocities as discussed (e.g., random or 0).
Descriptor layout creation: If not already including FRAGMENT stage for pos/vel, ensure it does (but it already did
GitHub
). No change needed here except maybe the count parameter removal (we don’t use pc.count in shader now, but having it in push constant wouldn’t hurt either if left – but we repurposed it, so it’s gone).
Push constant ranges: Change pcCompute.size from 8 to 16 bytes in pipeline layout creation
GitHub
. Change pcGraphics.size from 8 to ~100 bytes in graphics pipeline layout creation
GitHub
. Also for mesh pipeline creation, use a matching push constant size (~100 bytes)
GitHub
.
Pipeline barrier: Modify the barrier after dispatch to include fragment (and vertex) stage
GitHub
 as discussed in B5.
Camera setup: Create and maintain camera state (yaw, pitch, dist, target). Hook up GLFW input callbacks or polling to update these each frame (likely inside the main loop, after glfwPollEvents(), we handle mouse/keyboard). Ensure to call glfwSetInputMode(window, GLFW_CURSOR, ...) as needed (for example, if we hide cursor on right-drag or not – up to you).
Camera matrix calc each frame: Build view, proj, viewProj matrices. Compute camRight and camUp. We can integrate this into the section of code where you were rotating the camera for the mesh shader. In fact, we can replace the custom rotation logic there (the block computing meshRotationAngle, viewMatrix, meshPC.mvp etc.
GitHub
GitHub
GitHub
…) with our proper viewProj. We will remove the hard-coded rotation/scale hack and instead use a true view and projection.
Push constants for volume: Compute invViewProj and set volumePC.invMVP accordingly instead of identity
GitHub
. Set volumePC.cameraPos from camPos. This ensures the ray-march knows where the camera is.
Wireframe pipeline creation: Add code to load wireframeVertSM & wireframeFragSM, create wireframeLayout, create wireframePipe as described in B3. Also allocate and fill the wireframeVBO with sphere vertices (likely right after creating pos/vel buffers).
Drawing commands: Insert the wireframe pass:
After volume pass (inside vkCmdBeginRendering but before particles pass), bind pipeline, set viewport (safe), push constants (viewProj), bind vertex buffer, draw circles (multiple vkCmdDraw calls).
Surround with a conditional if(enableWireframe) so it can be toggled (maybe tie enableWireframe to a key or config; for now, you mentioned it was added, so assume true).
Dynamic state calls: Optionally repeat vkCmdSetViewport/Scissor after binding pipelines to enforce full-screen scissor.
Object naming and markers: Use vkSetDebugUtilsObjectNameEXT to label the new pipeline and buffer (and label existing ones too for completeness). Add vkCmdBeginDebugUtilsLabelEXT markers as described.
Print diagnostics: Add printf debug logs for pipeline layout addresses at creation and binding (guarded by a debug macro or always on if you prefer).
Self-test check (optional): Include the snippet to compute percentage outside sphere every second and print it, wrapped in #ifdef DEBUG or triggered with a key. This helps during development to ensure our bounce is effective.
CMakeLists and Build Scripts: Ensure the new shaders (wireframe.vert/.frag) are compiled to SPV and packaged with the binary. If you have a mechanism (like in src/shaders/CMakeLists.txt you list all .glsl files
GitHub
), we add them there. Also copy the resulting .spv files to the runtime directory if needed, or ensure your code’s load_spirv will find them in the shaders/ directory.
After implementing, we will run tests to satisfy the acceptance criteria: Expected Functional Verification:
3D Particle Motion: Particles should move in all three dimensions now. No particles should leave the sphere. You can test this by running the simulation for an extended time (say 60 seconds) – none of the particles should escape beyond the wireframe sphere. They should bounce off the inside of the sphere convincingly. Observe that there is no wrapping; if a particle hits the boundary, it reverses direction on that axis. Also, the previous left?right drift artifact should be gone – the particle motions should no longer look like a global rotation, but truly chaotic within the volume.
Wireframe Sphere Rendering: The wireframe sphere (the set of circles) should appear, centered at the origin, with the correct radius matching the confinement volume. It should remain stationary in the world (it may rotate relative to the camera as you orbit, which is expected because you’re seeing it from different angles, but it’s not moving on its own). Particles will be seen inside this sphere. Over a long run, no particle should cross outside the wireframe. If you leave it running for a minute, you shouldn’t see “flyaways” beyond the lines – that confirms collisions are working.
Camera Controls: You should be able to hold the right mouse and orbit around the sphere, seeing different sides of the particle cluster, and the particles should stay within the sphere from all angles. Orbiting should not affect the simulation (only your viewpoint). Middle mouse pan should slide the scene around (try panning a bit to ensure it works – the wireframe and particles should shift together, staying aligned). Mouse wheel zoom should move you closer or further; try zooming in very close to the sphere surface and out far. The viewProj matrix should handle all these without distortion (the sphere still looks spherical, etc.).
View-Projection Correctness: The particles should be rendered with perspective. That means if you zoom out, they appear closer together (smaller on screen), and if you zoom in, they appear larger. If you orbit to a side view, the spherical distribution of particles should foreshorten appropriately. Also, their billboards should always face the camera (they should look circular from any angle, not like thin rectangles). You can verify billboard facing by orbiting around a single particle and ensuring it doesn’t appear to rotate – it should always present the same face (since it’s camera-facing).
Volumetric Background Integration: The plasma volume effect should still render behind the particles. Now that we pass the camera matrices to it, as you orbit the camera, the volume rendering should rotate accordingly, giving a correct parallax effect. (Previously it might have been effectively in camera space.) There should be no graphical glitches like the volume overdrawing particles; since we draw volume first and it’s blended, it should appear as a fog/cloud behind the particles. The barrier we added ensures that if the volume effect is influenced by particle positions, it gets the latest data each frame (no more potential one-frame delays or partial updates).
No Validation Errors: Run with validation layers on. We expect zero errors and zero warnings (other than perhaps known benign ones). Specifically:
No complaints about descriptor sets or pipeline layouts.
No complaints about dynamic state usage.
No threading or sync errors.
If any appear, we’ll fix them accordingly (e.g., if it warns about not using a descriptor in wireframe pipeline, we already avoided that by not having one there).
Performance Check: With 1,000,000 particles, measure the frame rate. The target is =120 FPS at 1080p (or 1440p as noted). The new overhead of bounce checks and extra push constants should have minimal impact on a GPU of this class. The wireframe adds maybe ~200-300 microseconds per frame (negligible). We expect to still be primarily bound by particle rendering and memory throughput. After these changes, you should still see around the same FPS as before (maybe slightly lower if the camera matrix math in the shader added a few ALU operations per vertex – but those are tiny compared to memory ops for 1M particles). In testing, ensure it meets the requirement (e.g., if previously you were vsync-bound at 144 FPS, it should remain vsync-bound; if you disable vsync, measure raw FPS and confirm it’s around what’s expected for 1M). If it dropped significantly, we’ll profile – but it shouldn’t.
Stability: No particle NaNs or explosions. Sometimes if reflect math goes wrong (e.g., if a particle gets exactly at center due to multiple reflections, though that’s unlikely since we don’t have forces driving them to center aside from random initial placement), just keep an eye on any strange behavior. The friction and damping ensure energy is bounded, so over time the system might cool (particles slow down a bit). That’s fine and expected.
Torus/Cube potential (for future): While not implemented in this patch, our design makes it easier to add:
For a torus confinement, one would use an SDF check like sdTorus(p) = length(vec2(p.x, p.z)) - Rmajor; then = length(vec2(sd, p.y)) - Rminor; to detect outside. Normal calculation for reflection would need the gradient of that SDF.
For a cube (axis-aligned box) confinement, it’s easier: just check each axis: if abs(p.x) > Xmax then bounce that axis (invert v.x) and clamp p.x to the boundary, and similarly for y, z. That doesn’t even need an SDF.
We would likely add an enum in push constants (e.g., volumeType = 0 sphere, 1 torus, 2 cube) and a few extra parameters (for torus: Rmajor, Rminor, for cube: halfWidths in x,y,z). The compute shader would have an if/else ladder to choose which collision logic to run. As long as all threads take the same branch (they will, because the volume type is uniform for all particles), this is not divergent and is fine.
Our current push constant is 16 bytes; to add more, we might expand it to, say, 32 bytes: float dt; uint volumeType; vec3 volumeParam0; vec3 volumeParam1; where param0/1 store needed shape info (for sphere, param0.x = radius, torus might use param0.x=Rmajor, param0.y=Rminor, cube uses param0 as half-widths x,y,z). This is still small.
Performance-wise, the torus math has a couple extra sqrts – on 1M particles, that’s fine on an RTX 4060. The branch between shapes is a single uniform branch – negligible cost.
We won’t implement this now, but it’s a clear path forward. The wireframe rendering could similarly toggle which shape to draw (sphere vs torus vs box lines) depending on volumeType, and we could pre-generate or generate on the fly the appropriate wireframe model.
RenderDoc Capture Analysis: Finally, using RenderDoc to inspect a frame:
Look at the “Wireframe Pass” marker: verify the pipeline state shows viewport = (0,0,width,height), scissor = full size. If scissor was erroneously small, we’d catch it here. We expect to see it full. Also confirm the vertex buffer is bound and contains the expected values (we can actually see the positions in the mesh viewer – they should form circles).
Look at the “Particle Pass”: inspect one of the particle draw calls (either mesh or instanced). In the mesh viewer, pick a few vertices and confirm their clip-space positions make sense (they shouldn’t all have the same X or Y like before). If you find all vertices have, say, X ˜ 0 for that draw, that would indicate the vertical strand issue persisted, but with our fix it should not be the case. Also check that the bound descriptor set 0 has the correct buffer (RenderDoc will show the buffer ID and maybe contents for storage buffers; make sure it’s the posSSBO with expected data).
Check the push constant values in RenderDoc for each draw. Ensure that for the particle draw, the viewProj matrix looks correct (not identity), and the pointSize is the value we set. For the wireframe draw, ensure the push constant matrix matches (or at least is consistent with) the one in particle pass (they should be the same viewProj).
Check barriers in the API call log: you should see our vkCmdPipelineBarrier2 with compute->vertex/mesh/frag. Verify that it’s in place and there are no hazards reported (if using the validation’s sync layer, it would warn if missing).
The “vertical strand” bug in RenderDoc could also be diagnosed by looking at the scissor and viewport state at the particle draw time in the old version – which presumably would have shown a very narrow scissor. In our new run, it should show full width, confirming the fix.
By following this plan and verifying each step, we will have resolved the symptoms:
Particles move in a true 3D confined space (no more planar motion or wrapping).
The wireframe volume is visible and correctly scaled, with no weird rendering artifacts (the “vertical line” gone).
The camera controls work, giving a proper view of the simulation from any angle.
The volumetric effect continues to function behind the particles.
Performance remains high (target 120+ FPS met).
No validation errors or unaddressed issues remain.
Citations
GitHub
particles.comp.glsl

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/shaders/particles.comp.glsl#L16-L24
GitHub
particles_billboard.vert

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/shaders/particles_billboard.vert#L15-L21
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L275-L283
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L564-L572
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L608-L616
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L647-L655
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L720-L729
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L731-L739
GitHub
particles_billboard.vert

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/shaders/particles_billboard.vert#L12-L20
GitHub
particles.comp.glsl

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/shaders/particles.comp.glsl#L7-L10
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L302-L310
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L269-L271
GitHub
particles_billboard.vert

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/shaders/particles_billboard.vert#L4-L12
GitHub
particles_billboard.vert

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/shaders/particles_billboard.vert#L16-L20
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L406-L415
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L407-L416
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L733-L737
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L445-L455
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L374-L383
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L427-L436
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L601-L608
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L471-L479
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L624-L632
GitHub
particles.comp.glsl

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/shaders/particles.comp.glsl#L19-L24
GitHub
particles_billboard.vert

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/shaders/particles_billboard.vert#L19-L21
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L276-L284
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L339-L343
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L658-L670
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L675-L684
GitHub
main.cpp

https://github.com/IvanMazeppa/PlasmaVK/blob/a03712dccb64fca79257d3c47d5d9896071992a2/src/main.cpp#L685-L694
GitHub
CMakeLists.txt

https://github.com/artyomd/GPU-Playground/blob/235777598c1be4cb4098703550f460ce32299fbe/src/shaders/CMakeLists.txt#L10-L18
All Sources

github