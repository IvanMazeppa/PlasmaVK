// src/main.cpp
// Vulkan 1.4-first bootstrap + VMA/Volk integration + compute+billboard skeleton.
// Changes:
//  - Try Vulkan 1.4, fall back to 1.3 (logs why if it happens).
//  - Use vmaImportVulkanFunctionsFromVolk() to populate function table (fixes null func assert).
//  - Remove duplicate vmaCreateAllocator() call.
//  - Keep dynamic rendering + sync2 feature chain.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define VK_NO_PROTOTYPES
#include <volk.h>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#include <VkBootstrap.h>

// Header-only VMA (implementation is in vma_impl.cpp)
#include <vma/vk_mem_alloc.h>

// ImGui for UI
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
#include <array>
#include <algorithm>
#include <chrono>
#include <random>
#include <fstream>
#include <string>
#include <cmath>
#include <cstring>

#define VK_CHECK(x) do { VkResult _e=(x); if(_e){std::fprintf(stderr,"VK error %d @ %s:%d\n",_e,__FILE__,__LINE__); std::abort();}} while(0)

static void glfw_err(int code, const char* msg){ std::fprintf(stderr,"[GLFW] %d: %s\n",code,msg?msg:""); }
static bool gFramebufferResized = false;
static void framebuffer_size_cb(GLFWwindow*, int, int){ gFramebufferResized = true; }

static std::vector<uint32_t> load_spirv(const char* path){
    std::ifstream f(path, std::ios::binary);
    if(!f){ std::fprintf(stderr,"Failed to open SPIR-V: %s\n", path); return {}; }
    f.seekg(0, std::ios::end); size_t sz = size_t(f.tellg()); f.seekg(0, std::ios::beg);
    std::vector<uint32_t> out((sz+3)/4);
    f.read(reinterpret_cast<char*>(out.data()), sz);
    return out;
}

struct Buffer {
    VkBuffer buf = VK_NULL_HANDLE;
    VmaAllocation alloc = VK_NULL_HANDLE;
    VmaAllocationInfo info{};
};
static void destroy_buffer(VmaAllocator alloc, Buffer& b){
    if(b.buf) vmaDestroyBuffer(alloc, b.buf, b.alloc);
    b = {};
}
static Buffer make_ssbo(VmaAllocator allocator, VkDeviceSize bytes){
    Buffer B;
    VkBufferCreateInfo bi{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = bytes;
    bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VmaAllocationCreateInfo aci{}; aci.usage = VMA_MEMORY_USAGE_AUTO;
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VK_CHECK(vmaCreateBuffer(allocator, &bi, &aci, &B.buf, &B.alloc, &B.info));
    return B;
}

// Forward declarations
static void recreate_swapchain(GLFWwindow* win,
                               VkDevice device,
                               vkb::PhysicalDevice phys,
                               VkSurfaceKHR surface,
                               vkb::Device /*vkdev*/,
                               vkb::Swapchain& vksc,
                               std::vector<VkImage>& images,
                               std::vector<VkImageView>& imageViews,
                               std::vector<VkSemaphore>& renderDonePerImage,
                               std::vector<uint8_t>& firstUsePerImage,
                               VkExtent2D& extent);

// Forward declarations
struct UIState {
    uint32_t particleCount = 50000;
    float particleSize = 0.005f;
    float gravityStrength = 0.1f;
    float simulationSpeed = 1.0f;
    float colorHue = 0.15f;        // Yellow-ish
    float colorSaturation = 0.95f;
    float colorBrightness = 1.0f;
    bool needsReset = false;
    bool showUI = true;
};
static void resetParticles(VmaAllocator allocator, Buffer& posSSBO, Buffer& velSSBO, const UIState& ui);
static void renderUI(UIState& ui, float dt, uint32_t maxParticles);

int main(){
    // GLFW + Volk
    glfwSetErrorCallback(glfw_err);
    if(!glfwInit()) return 1;
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    GLFWwindow* win = glfwCreateWindow(1280,720,"plasma_vk (compute+billboards)",nullptr,nullptr);
    if(!win){ std::fprintf(stderr,"GLFW window failed\n"); return 1; }
    glfwSetFramebufferSizeCallback(win, framebuffer_size_cb);

    VK_CHECK(volkInitialize()); // loader + global funcs
    // WSI extensions from GLFW
    uint32_t extCount=0; const char** exts = glfwGetRequiredInstanceExtensions(&extCount);
    if(!exts || extCount==0){ std::fprintf(stderr,"No WSI exts from GLFW\n"); return 1; }

    // Instance: try 1.4 then fall back to 1.3
    vkb::Instance vkinst{};
    bool using14 = false;
    {
        vkb::InstanceBuilder ib14;
        auto r14 = ib14.set_app_name("plasma_vk")
                      .require_api_version(1,4,0)
                      .request_validation_layers(true)
                      .enable_validation_layers(true)
                      .enable_layer("VK_LAYER_KHRONOS_validation")
                      .use_default_debug_messenger()
                      .enable_extensions(extCount, exts)
                      .build();
        if(r14){
            vkinst = r14.value();
            using14 = true;
        } else {
            std::fprintf(stderr, "[info] Vulkan 1.4 not available here, falling back to 1.3: %s\n",
                         r14.error().message().c_str());
            vkb::InstanceBuilder ib13;
            auto r13 = ib13.set_app_name("plasma_vk")
                          .require_api_version(1,3,0)
                          .request_validation_layers(true)
                          .enable_validation_layers(true)
                          .enable_layer("VK_LAYER_KHRONOS_validation")
                          .use_default_debug_messenger()
                          .enable_extensions(extCount, exts)
                          .build();
            if(!r13){ std::fprintf(stderr,"Instance: %s\n", r13.error().message().c_str()); return 1; }
            vkinst = r13.value();
        }
    }
    VkInstance instance = vkinst.instance;
    VkDebugUtilsMessengerEXT debugMessenger = vkinst.debug_messenger;
    volkLoadInstance(instance); // load instance-level funcs. :contentReference[oaicite:3]{index=3}

    // Surface
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VK_CHECK(glfwCreateWindowSurface(instance, win, nullptr, &surface));

    // Physical + device (dynamic rendering + sync2)
    vkb::PhysicalDeviceSelector selector{ vkinst };
    selector.set_surface(surface);
    if(using14) selector.set_minimum_version(1,4); else selector.set_minimum_version(1,3);
    auto phys_ret = selector.select();
    if(!phys_ret){ std::fprintf(stderr,"PhysicalDevice: %s\n", phys_ret.error().message().c_str()); return 1; }
    vkb::PhysicalDevice phys = phys_ret.value();

    VkPhysicalDeviceSynchronization2Features sync2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES };
    sync2.synchronization2 = VK_TRUE;
    VkPhysicalDeviceDynamicRenderingFeatures dyn{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES };
    dyn.dynamicRendering = VK_TRUE;
    dyn.pNext = &sync2;

    vkb::DeviceBuilder db{ phys };
    db.add_pNext(&dyn);
    auto dev_ret = db.build();
    if(!dev_ret){ std::fprintf(stderr,"Device: %s\n", dev_ret.error().message().c_str()); return 1; }
    vkb::Device vkdev = dev_ret.value();
    VkDevice device = vkdev.device;
    volkLoadDevice(device); // load device-level funcs before creating VMA allocator. :contentReference[oaicite:4]{index=4}

    VkQueue gfxQ = vkdev.get_queue(vkb::QueueType::graphics).value();
    uint32_t gfxFamily = vkdev.get_queue_index(vkb::QueueType::graphics).value();
    VkQueue presentQ = vkdev.get_queue(vkb::QueueType::present).value();

    // Swapchain
    vkb::SwapchainBuilder scb{ phys, device, surface };
    auto sc_ret = scb.use_default_format_selection()
        .add_image_usage_flags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
        .set_desired_present_mode(VK_PRESENT_MODE_MAILBOX_KHR)
        .build();
    if(!sc_ret){ std::fprintf(stderr,"Swapchain: %s\n", sc_ret.error().message().c_str()); return 1; }
    vkb::Swapchain vksc = sc_ret.value();
    VkExtent2D extent = vksc.extent;
    VkFormat swapFormat = vksc.image_format;
    std::vector<VkImage> images     = vksc.get_images().value();
    std::vector<VkImageView> imageViews = vksc.get_image_views().value();

    // Per-image semaphores (fixes present semaphore reuse warning)
    std::vector<VkSemaphore> renderDonePerImage(images.size(), VK_NULL_HANDLE);
    { VkSemaphoreCreateInfo ci{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
      for(size_t i=0;i<renderDonePerImage.size();++i) VK_CHECK(vkCreateSemaphore(device,&ci,nullptr,&renderDonePerImage[i])); }
    std::vector<uint8_t> firstUsePerImage(images.size(), 1);

    // Command pool/buffer
    VkCommandPoolCreateInfo poolCI{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    poolCI.queueFamilyIndex = gfxFamily;
    poolCI.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    VkCommandPool cmdPool; VK_CHECK(vkCreateCommandPool(device,&poolCI,nullptr,&cmdPool));
    VkCommandBufferAllocateInfo cbAI{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    cbAI.commandPool = cmdPool; cbAI.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cbAI.commandBufferCount = 1;
    VkCommandBuffer cmd; VK_CHECK(vkAllocateCommandBuffers(device, &cbAI, &cmd));

    // Sync
    VkSemaphoreCreateInfo semCI{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    VkSemaphore acquireSem; VK_CHECK(vkCreateSemaphore(device, &semCI, nullptr, &acquireSem));
    VkFenceCreateInfo fenceCI{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO }; fenceCI.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VkFence inFlight; VK_CHECK(vkCreateFence(device, &fenceCI, nullptr, &inFlight));

    // === VMA allocator (with Volk helper) ===
    VmaAllocator allocator = VK_NULL_HANDLE;
    VmaAllocatorCreateInfo vmai{};
    vmai.instance         = instance;
    vmai.physicalDevice   = phys.physical_device;
    vmai.device           = device;
    vmai.vulkanApiVersion = using14 ? VK_API_VERSION_1_4 : VK_API_VERSION_1_3;

    VmaVulkanFunctions vfunc{};
    // Fill function table from Volk (requires volkLoadInstance/Device already called).
    VK_CHECK(vmaImportVulkanFunctionsFromVolk(&vmai, &vfunc)); // populates vfunc
    vmai.pVulkanFunctions = &vfunc;                             // use it for allocator
    VK_CHECK(vmaCreateAllocator(&vmai, &allocator));            // one call only
    // (VMA helper + flow: see docs) :contentReference[oaicite:5]{index=5}

    // === UI State Variables ===
    UIState ui;

    // === Particle buffers (SSBOs) ===
    const uint32_t MAX_PARTICLE_COUNT = 1000000;  // 1M max particles
    const VkDeviceSize BUF_BYTES  = MAX_PARTICLE_COUNT * sizeof(float) * 4; // vec4 per particle
    Buffer posSSBO = make_ssbo(allocator, BUF_BYTES);
    Buffer velSSBO = make_ssbo(allocator, BUF_BYTES);

    // Seed data - create an interesting initial distribution
    {
        std::mt19937 rng(42);
        std::uniform_real_distribution<float> posRange(-0.5f, 0.5f);  // Start particles in center area
        std::uniform_real_distribution<float> velRange(-0.2f, 0.2f);   // More energetic initial velocities
        std::uniform_real_distribution<float> velUp(0.1f, 0.5f);       // Some upward velocity
        
        float* p = reinterpret_cast<float*>(posSSBO.info.pMappedData);
        float* v = reinterpret_cast<float*>(velSSBO.info.pMappedData);
        
        for(uint32_t i=0;i<ui.particleCount;i++){ 
            // Position: concentrated in center with some spread
            p[4*i+0]=posRange(rng); 
            p[4*i+1]=posRange(rng) - 0.3f; // Start lower in screen
            p[4*i+2]=0.0f; 
            p[4*i+3]=1.0f; 
            
            // Velocity: radial outward with upward bias (fountain effect)
            float angle = (float(i) / float(ui.particleCount)) * 6.28318f; // Spread around circle
            v[4*i+0]=velRange(rng) + 0.1f * cos(angle);
            v[4*i+1]=velUp(rng);  // Upward velocity
            v[4*i+2]=0.0f; 
            v[4*i+3]=0.0f;
        }
        vmaFlushAllocation(allocator, posSSBO.alloc, 0, VK_WHOLE_SIZE);
        vmaFlushAllocation(allocator, velSSBO.alloc, 0, VK_WHOLE_SIZE);
    }

    // Descriptors: set 0 => binding 0 pos SSBO, binding 1 vel SSBO
    VkDescriptorSetLayoutBinding b0{}; b0.binding=0; b0.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; b0.descriptorCount=1; b0.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT;
    VkDescriptorSetLayoutBinding b1=b0; b1.binding=1;
    std::array<VkDescriptorSetLayoutBinding,2> binds{b0,b1};
    VkDescriptorSetLayoutCreateInfo dslCI{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    dslCI.bindingCount = (uint32_t)binds.size(); dslCI.pBindings = binds.data();
    VkDescriptorSetLayout setLayout; VK_CHECK(vkCreateDescriptorSetLayout(device, &dslCI, nullptr, &setLayout));
    VkDescriptorPoolSize ps{}; ps.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; ps.descriptorCount = 2;
    VkDescriptorPoolCreateInfo dpCI{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpCI.maxSets = 1; dpCI.poolSizeCount=1; dpCI.pPoolSizes=&ps;
    VkDescriptorPool dpool; VK_CHECK(vkCreateDescriptorPool(device, &dpCI, nullptr, &dpool));
    VkDescriptorSetAllocateInfo dsAI{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    dsAI.descriptorPool = dpool; dsAI.descriptorSetCount=1; dsAI.pSetLayouts=&setLayout;
    VkDescriptorSet dset; VK_CHECK(vkAllocateDescriptorSets(device, &dsAI, &dset));
    VkDescriptorBufferInfo posInfo{ posSSBO.buf, 0, BUF_BYTES };
    VkDescriptorBufferInfo velInfo{ velSSBO.buf, 0, BUF_BYTES };
    std::array<VkWriteDescriptorSet,2> writes{};
    writes[0] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dset, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &posInfo, nullptr };
    writes[1] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dset, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &velInfo, nullptr };
    vkUpdateDescriptorSets(device, (uint32_t)writes.size(), writes.data(), 0, nullptr); // 5 args; copies=0. :contentReference[oaicite:6]{index=6}

    // === ImGui Descriptor Pool ===
    VkDescriptorPoolSize imguiPoolSizes[] = {
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1000 },
        { VK_DESCRIPTOR_TYPE_SAMPLER, 1000 },
        { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1000 },
        { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1000 },
        { VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1000 },
        { VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 1000 },
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1000 },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1000 },
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1000 },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1000 },
        { VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1000 }
    };
    VkDescriptorPoolCreateInfo imguiPoolCI{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    imguiPoolCI.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    imguiPoolCI.maxSets = 1000;
    imguiPoolCI.poolSizeCount = (uint32_t)std::size(imguiPoolSizes);
    imguiPoolCI.pPoolSizes = imguiPoolSizes;
    VkDescriptorPool imguiPool; VK_CHECK(vkCreateDescriptorPool(device, &imguiPoolCI, nullptr, &imguiPool));

    // Pipelines
    auto compBytes = load_spirv("../shaders/particles.comp.spv");
    std::fprintf(stderr, "[INFO] Compute shader size: %zu bytes\n", compBytes.size() * sizeof(uint32_t));
    if (compBytes.empty()) {
        std::fprintf(stderr, "[ERROR] Failed to load compute shader SPIR-V\n");
        return 1;
    }
    std::fprintf(stderr, "[INFO] Creating compute shader module...\n");
    VkShaderModuleCreateInfo smCI{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    smCI.codeSize = compBytes.size()*sizeof(uint32_t); smCI.pCode = compBytes.data();
    VkShaderModule compSM; VK_CHECK(vkCreateShaderModule(device,&smCI,nullptr,&compSM));
    std::fprintf(stderr, "[INFO] Compute shader module created successfully\n");
    VkPushConstantRange pcCompute{}; pcCompute.offset=0; pcCompute.size=12; pcCompute.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT; // dt(4) + count(4) + gravity(4)
    VkPipelineLayoutCreateInfo plCI{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    plCI.setLayoutCount=1; plCI.pSetLayouts=&setLayout; plCI.pushConstantRangeCount=1; plCI.pPushConstantRanges=&pcCompute;
    VkPipelineLayout compLayout; VK_CHECK(vkCreatePipelineLayout(device,&plCI,nullptr,&compLayout));
    std::fprintf(stderr, "[INFO] Compute pipeline layout created\n");
    VkPipelineShaderStageCreateInfo cs{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    cs.stage = VK_SHADER_STAGE_COMPUTE_BIT; cs.module = compSM; cs.pName = "main";
    VkComputePipelineCreateInfo cpCI{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    cpCI.stage = cs; cpCI.layout = compLayout;
    std::fprintf(stderr, "[INFO] Creating compute pipeline...\n");
    VkPipeline compPipe; VK_CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cpCI, nullptr, &compPipe));
    std::fprintf(stderr, "[INFO] Compute pipeline created successfully\n");

    auto vertBytes = load_spirv("../shaders/particles_billboard.vert.spv");
    auto fragBytes = load_spirv("../shaders/particles_billboard.frag.spv");
    std::fprintf(stderr, "[INFO] Vertex shader size: %zu bytes\n", vertBytes.size() * sizeof(uint32_t));
    std::fprintf(stderr, "[INFO] Fragment shader size: %zu bytes\n", fragBytes.size() * sizeof(uint32_t));
    if (vertBytes.empty() || fragBytes.empty()) {
        std::fprintf(stderr, "[ERROR] Failed to load vertex/fragment shader SPIR-V\n");
        return 1;
    }
    std::fprintf(stderr, "[INFO] Creating vertex/fragment shader modules...\n");
    VkShaderModule vertSM, fragSM;
    smCI.codeSize = vertBytes.size()*sizeof(uint32_t); smCI.pCode = vertBytes.data(); VK_CHECK(vkCreateShaderModule(device,&smCI,nullptr,&vertSM));
    smCI.codeSize = fragBytes.size()*sizeof(uint32_t); smCI.pCode = fragBytes.data(); VK_CHECK(vkCreateShaderModule(device,&smCI,nullptr,&fragSM));
    std::fprintf(stderr, "[INFO] Vertex/fragment shader modules created successfully\n");
    VkPushConstantRange pcGraphics{}; pcGraphics.offset=0; pcGraphics.size=8; pcGraphics.stageFlags=VK_SHADER_STAGE_VERTEX_BIT;
    VkPipelineLayoutCreateInfo gplCI{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    gplCI.setLayoutCount=1; gplCI.pSetLayouts=&setLayout; gplCI.pushConstantRangeCount=1; gplCI.pPushConstantRanges=&pcGraphics;
    VkPipelineLayout gfxLayout; VK_CHECK(vkCreatePipelineLayout(device,&gplCI,nullptr,&gfxLayout));
    VkPipelineShaderStageCreateInfo vs{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    vs.stage=VK_SHADER_STAGE_VERTEX_BIT; vs.module=vertSM; vs.pName="main";
    VkPipelineShaderStageCreateInfo fs{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    fs.stage=VK_SHADER_STAGE_FRAGMENT_BIT; fs.module=fragSM; fs.pName="main";
    VkPipelineShaderStageCreateInfo stages[2] = {vs,fs};
    
    // Empty vertex input state (we generate vertices in shader)
    VkPipelineVertexInputStateCreateInfo vi{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    vi.vertexBindingDescriptionCount = 0;
    vi.pVertexBindingDescriptions = nullptr;
    vi.vertexAttributeDescriptionCount = 0;
    vi.pVertexAttributeDescriptions = nullptr;
    
    VkPipelineInputAssemblyStateCreateInfo ia{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    VkPipelineViewportStateCreateInfo vp{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vp.viewportCount = 1; vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState attBlend{};
    attBlend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT;
    attBlend.blendEnable = VK_TRUE;
    // Premultiplied alpha blending: src = ONE, dst = ONE_MINUS_SRC_ALPHA
    attBlend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    attBlend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    attBlend.colorBlendOp = VK_BLEND_OP_ADD;
    attBlend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    attBlend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    attBlend.alphaBlendOp = VK_BLEND_OP_ADD;
    VkPipelineColorBlendStateCreateInfo cb{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    cb.attachmentCount = 1; cb.pAttachments = &attBlend;
    VkDynamicState dynStates[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo ds{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    ds.dynamicStateCount = 2; ds.pDynamicStates = dynStates;
    VkPipelineRenderingCreateInfo renderInfo{ VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
    renderInfo.colorAttachmentCount = 1; renderInfo.pColorAttachmentFormats = &swapFormat;
    VkGraphicsPipelineCreateInfo gpCI{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    gpCI.stageCount = 2; gpCI.pStages = stages;
    gpCI.pVertexInputState = &vi;
    gpCI.pInputAssemblyState = &ia;
    gpCI.pViewportState = &vp;
    gpCI.pRasterizationState = &rs;
    gpCI.pMultisampleState = &ms;
    gpCI.pColorBlendState = &cb;
    gpCI.pDynamicState = &ds;
    gpCI.layout = gfxLayout;
    gpCI.pNext = &renderInfo;
    std::fprintf(stderr, "[INFO] Creating graphics pipeline...\n");
    VkPipeline gfxPipe; VK_CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpCI, nullptr, &gfxPipe));
    std::fprintf(stderr, "[INFO] Graphics pipeline created successfully\n");

    // === ImGui Render Pass (compatibility for ImGui with dynamic rendering) ===
    VkAttachmentDescription imguiAttachment{};
    imguiAttachment.format = swapFormat;
    imguiAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    imguiAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;  // Preserve existing content
    imguiAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    imguiAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    imguiAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    imguiAttachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    imguiAttachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    
    VkAttachmentReference imguiColorRef{};
    imguiColorRef.attachment = 0;
    imguiColorRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    
    VkSubpassDescription imguiSubpass{};
    imguiSubpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    imguiSubpass.colorAttachmentCount = 1;
    imguiSubpass.pColorAttachments = &imguiColorRef;
    
    VkSubpassDependency imguiDependency{};
    imguiDependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    imguiDependency.dstSubpass = 0;
    imguiDependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    imguiDependency.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    imguiDependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    imguiDependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    
    VkRenderPassCreateInfo imguiRenderPassCI{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    imguiRenderPassCI.attachmentCount = 1;
    imguiRenderPassCI.pAttachments = &imguiAttachment;
    imguiRenderPassCI.subpassCount = 1;
    imguiRenderPassCI.pSubpasses = &imguiSubpass;
    imguiRenderPassCI.dependencyCount = 1;
    imguiRenderPassCI.pDependencies = &imguiDependency;
    
    VkRenderPass imguiRenderPass;
    VK_CHECK(vkCreateRenderPass(device, &imguiRenderPassCI, nullptr, &imguiRenderPass));
    
    // Create framebuffers for ImGui (one per swapchain image)
    std::vector<VkFramebuffer> imguiFramebuffers(images.size());
    for (size_t i = 0; i < images.size(); i++) {
        VkFramebufferCreateInfo fbCI{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        fbCI.renderPass = imguiRenderPass;
        fbCI.attachmentCount = 1;
        fbCI.pAttachments = &imageViews[i];
        fbCI.width = extent.width;
        fbCI.height = extent.height;
        fbCI.layers = 1;
        VK_CHECK(vkCreateFramebuffer(device, &fbCI, nullptr, &imguiFramebuffers[i]));
    }

    // === ImGui Setup ===
    // Setup Dear ImGui context
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); (void)io;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    
    // Setup Dear ImGui style
    ImGui::StyleColorsDark();
    
    // Setup Platform/Renderer backends
    std::fprintf(stderr, "[INFO] Initializing ImGui GLFW backend...\n");
    ImGui_ImplGlfw_InitForVulkan(win, true);
    std::fprintf(stderr, "[INFO] Setting up ImGui Vulkan init info...\n");
    ImGui_ImplVulkan_InitInfo init_info = {};
    init_info.Instance = instance;
    init_info.PhysicalDevice = phys.physical_device;
    init_info.Device = device;
    init_info.QueueFamily = gfxFamily;
    init_info.Queue = gfxQ;
    init_info.PipelineCache = VK_NULL_HANDLE;
    init_info.DescriptorPool = imguiPool; // Use dedicated ImGui pool
    init_info.Subpass = 0;
    init_info.MinImageCount = (uint32_t)images.size();
    init_info.ImageCount = (uint32_t)images.size();
    init_info.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    init_info.Allocator = nullptr;
    init_info.CheckVkResultFn = nullptr;
    init_info.RenderPass = imguiRenderPass;  // Provide the render pass for ImGui
    std::fprintf(stderr, "[INFO] Initializing ImGui Vulkan backend...\n");
    ImGui_ImplVulkan_Init(&init_info);
    std::fprintf(stderr, "[INFO] ImGui Vulkan backend initialized successfully\n");
    
    // Upload ImGui fonts
    VK_CHECK(vkResetCommandBuffer(cmd,0));
    VkCommandBufferBeginInfo beginInfo{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    beginInfo.flags |= VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cmd, &beginInfo));
    ImGui_ImplVulkan_CreateFontsTexture();
    VK_CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submitInfo{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &cmd;
    VK_CHECK(vkQueueSubmit(gfxQ, 1, &submitInfo, VK_NULL_HANDLE));
    VK_CHECK(vkDeviceWaitIdle(device));
    // Font objects are destroyed automatically

    auto t0 = std::chrono::steady_clock::now();

    while(!glfwWindowShouldClose(win)){
        glfwPollEvents();
        
        // Handle keyboard input
        static bool hKeyPressed = false;
        if (glfwGetKey(win, GLFW_KEY_H) == GLFW_PRESS) {
            if (!hKeyPressed) {
                ui.showUI = !ui.showUI;
                hKeyPressed = true;
            }
        } else {
            hKeyPressed = false;
        }
        
        // Start the Dear ImGui frame
        ImGui_ImplVulkan_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        int fbW=0, fbH=0; glfwGetFramebufferSize(win,&fbW,&fbH);
        if(fbW==0||fbH==0){
            while(fbW==0||fbH==0){ glfwWaitEvents(); if(glfwWindowShouldClose(win)) break; glfwGetFramebufferSize(win,&fbW,&fbH); }
            gFramebufferResized = true;
        }
        if(gFramebufferResized){
            recreate_swapchain(win, device, phys, surface, vkdev, vksc, images, imageViews, renderDonePerImage, firstUsePerImage, extent);
            swapFormat = vksc.image_format;
            gFramebufferResized = false;
        }

        VK_CHECK(vkWaitForFences(device,1,&inFlight,VK_TRUE,UINT64_MAX));
        VK_CHECK(vkResetFences(device,1,&inFlight));

        uint32_t idx=0;
        VkResult ar = vkAcquireNextImageKHR(device, vksc.swapchain, UINT64_MAX, acquireSem, VK_NULL_HANDLE, &idx);
        if(ar==VK_ERROR_OUT_OF_DATE_KHR){ gFramebufferResized = true; continue; }
        VK_CHECK(ar);

        VK_CHECK(vkResetCommandBuffer(cmd,0));
        VkCommandBufferBeginInfo bi{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        VK_CHECK(vkBeginCommandBuffer(cmd,&bi));

        // COMPUTE
        float t = std::chrono::duration<float>(std::chrono::steady_clock::now()-t0).count();
        static float last_t = t; float dt = std::max(0.0f, t - last_t); last_t = t;
        
        // UI controls
        renderUI(ui, dt, MAX_PARTICLE_COUNT);
        if (ui.needsReset) {
            resetParticles(allocator, posSSBO, velSSBO, ui);
            ui.needsReset = false;
        }

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compPipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compLayout, 0, 1, &dset, 0, nullptr);
        struct { float dt; uint32_t count; float gravity; } PCc{ dt * ui.simulationSpeed, ui.particleCount, ui.gravityStrength };
        vkCmdPushConstants(cmd, compLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PCc), &PCc);
        uint32_t groups = (ui.particleCount + 256 - 1)/256;
        vkCmdDispatch(cmd, groups, 1, 1);

        // SSBO write -> vertex read
        VkMemoryBarrier2 mem{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        mem.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mem.srcAccessMask= VK_ACCESS_2_SHADER_WRITE_BIT;
        mem.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
        mem.dstAccessMask= VK_ACCESS_2_SHADER_READ_BIT;
        VkDependencyInfo depC{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        depC.memoryBarrierCount=1; depC.pMemoryBarriers=&mem;
        vkCmdPipelineBarrier2(cmd,&depC);

        // RENDER (dynamic rendering)
        VkImageLayout oldLayout = firstUsePerImage[idx] ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        firstUsePerImage[idx] = 0;
        VkImageMemoryBarrier2 toColor{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
        toColor.srcStageMask  = VK_PIPELINE_STAGE_2_NONE; toColor.srcAccessMask=0;
        toColor.dstStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        toColor.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        toColor.oldLayout = oldLayout; toColor.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        toColor.image = images[idx]; toColor.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1 };
        VkDependencyInfo dep1{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO }; dep1.imageMemoryBarrierCount=1; dep1.pImageMemoryBarriers=&toColor;
        vkCmdPipelineBarrier2(cmd,&dep1);

        float r = 0.08f + 0.06f*std::sin(t*0.9f);
        float g = 0.07f + 0.06f*std::sin(t*1.3f+1.3f);
        float b = 0.10f + 0.06f*std::sin(t*1.7f+2.1f);

        VkRenderingAttachmentInfo colorAtt{ VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
        colorAtt.imageView   = imageViews[idx];
        colorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorAtt.loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
        colorAtt.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
        colorAtt.clearValue.color = { {r,g,b,1.0f} };

        VkRenderingInfo ri{ VK_STRUCTURE_TYPE_RENDERING_INFO };
        ri.renderArea = { {0,0}, {extent.width, extent.height} };
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1; ri.pColorAttachments = &colorAtt;
        vkCmdBeginRendering(cmd,&ri);

        VkViewport vpDyn{ 0,0,(float)extent.width,(float)extent.height, 0.0f,1.0f };
        VkRect2D scDyn{ {0,0}, extent };
        vkCmdSetViewport(cmd,0,1,&vpDyn);
        vkCmdSetScissor(cmd,0,1,&scDyn);

        VkPipeline gfxPipeLocal = gfxPipe;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gfxPipeLocal);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gfxLayout, 0, 1, &dset, 0, nullptr);
        struct { float size; uint32_t offset; } PCg{ ui.particleSize, 0 };
        vkCmdPushConstants(cmd, gfxLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(PCg), &PCg);
        vkCmdDraw(cmd, 4 * ui.particleCount, 1, 0, 0);  // 4 vertices per particle, no instancing

        vkCmdEndRendering(cmd);
        
        // Render ImGui UI using render pass
        if (ui.showUI) {
            ImGui::Render();
            
            // Begin ImGui render pass
            VkRenderPassBeginInfo rpBegin{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
            rpBegin.renderPass = imguiRenderPass;
            rpBegin.framebuffer = imguiFramebuffers[idx];
            rpBegin.renderArea.extent = extent;
            rpBegin.clearValueCount = 0;  // We're loading existing content
            rpBegin.pClearValues = nullptr;
            
            vkCmdBeginRenderPass(cmd, &rpBegin, VK_SUBPASS_CONTENTS_INLINE);
            ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
            vkCmdEndRenderPass(cmd);
        }

        VkImageMemoryBarrier2 toPresent{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
        toPresent.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        toPresent.srcAccessMask= VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        toPresent.dstStageMask = VK_PIPELINE_STAGE_2_NONE; toPresent.dstAccessMask=0;
        toPresent.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        toPresent.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        toPresent.image = images[idx]; toPresent.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1 };
        VkDependencyInfo dep2{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO }; dep2.imageMemoryBarrierCount=1; dep2.pImageMemoryBarriers=&toPresent;
        vkCmdPipelineBarrier2(cmd,&dep2);

        VK_CHECK(vkEndCommandBuffer(cmd));

        VkSemaphore renderSem = renderDonePerImage[idx];
        VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
        submit.waitSemaphoreCount=1; submit.pWaitSemaphores=&acquireSem; submit.pWaitDstStageMask=&waitStage;
        submit.commandBufferCount=1; submit.pCommandBuffers=&cmd;
        submit.signalSemaphoreCount=1; submit.pSignalSemaphores=&renderSem;
        VK_CHECK(vkQueueSubmit(gfxQ,1,&submit,inFlight));

        VkPresentInfoKHR present{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
        present.waitSemaphoreCount=1; present.pWaitSemaphores=&renderSem;
        present.swapchainCount=1; present.pSwapchains=&vksc.swapchain; present.pImageIndices=&idx;
        VkResult pr = vkQueuePresentKHR(presentQ,&present);
        if(pr==VK_ERROR_OUT_OF_DATE_KHR || pr==VK_SUBOPTIMAL_KHR){ gFramebufferResized = true; } else { VK_CHECK(pr); }
    }

    // Cleanup
    vkDeviceWaitIdle(device);
    destroy_buffer(allocator, posSSBO);
    destroy_buffer(allocator, velSSBO);
    vmaDestroyAllocator(allocator);

    // (destroy pipelines/layouts/shaders/descriptors/semaphores/cmdpool/swapchain/instance as in your previous file)
    // ... same as before ...
    return 0;
}

// Helper function to reset particle positions and velocities
static void resetParticles(VmaAllocator allocator, Buffer& posSSBO, Buffer& velSSBO, const UIState& ui) {
    std::mt19937 rng(42);
    std::uniform_real_distribution<float> posRange(-0.5f, 0.5f);
    std::uniform_real_distribution<float> velRange(-0.2f, 0.2f);
    std::uniform_real_distribution<float> velUp(0.1f, 0.5f);
    
    float* p = reinterpret_cast<float*>(posSSBO.info.pMappedData);
    float* v = reinterpret_cast<float*>(velSSBO.info.pMappedData);
    
    for(uint32_t i = 0; i < ui.particleCount; i++){ 
        // Position: concentrated in center with some spread
        p[4*i+0] = posRange(rng); 
        p[4*i+1] = posRange(rng) - 0.3f; // Start lower in screen
        p[4*i+2] = 0.0f; 
        p[4*i+3] = 1.0f; 
        
        // Velocity: radial outward with upward bias (fountain effect)
        float angle = (float(i) / float(ui.particleCount)) * 6.28318f;
        v[4*i+0] = velRange(rng) + 0.1f * cos(angle);
        v[4*i+1] = velUp(rng);  // Upward velocity
        v[4*i+2] = 0.0f; 
        v[4*i+3] = 0.0f;
    }
    vmaFlushAllocation(allocator, posSSBO.alloc, 0, VK_WHOLE_SIZE);
    vmaFlushAllocation(allocator, velSSBO.alloc, 0, VK_WHOLE_SIZE);
}

// UI rendering function
static void renderUI(UIState& ui, float dt, uint32_t maxParticles) {
    if (!ui.showUI) return;
    
    ImGui::Begin("Plasma Particle Controls", &ui.showUI, ImGuiWindowFlags_AlwaysAutoResize);
    
    // Performance info
    ImGui::Text("FPS: %.1f", 1.0f / dt);
    ImGui::Text("Frame time: %.3f ms", dt * 1000.0f);
    ImGui::Separator();
    
    // Particle controls
    ImGui::Text("Particles: %u", ui.particleCount);
    int particleCountInt = (int)ui.particleCount;
    if (ImGui::SliderInt("Count", &particleCountInt, 1000, (int)maxParticles, "%d", ImGuiSliderFlags_Logarithmic)) {
        ui.particleCount = (uint32_t)particleCountInt;
    }
    
    ImGui::SliderFloat("Size", &ui.particleSize, 0.001f, 0.02f, "%.4f");
    ImGui::SliderFloat("Simulation Speed", &ui.simulationSpeed, 0.0f, 5.0f, "%.2fx");
    ImGui::SliderFloat("Gravity", &ui.gravityStrength, 0.0f, 1.0f, "%.3f");
    
    ImGui::Separator();
    
    // Color controls (using first component as red for simplicity)
    float colorArray[3] = {ui.colorHue, ui.colorSaturation, ui.colorBrightness};
    if (ImGui::ColorEdit3("Particle Color", colorArray)) {
        ui.colorHue = colorArray[0];
        ui.colorSaturation = colorArray[1]; 
        ui.colorBrightness = colorArray[2];
    }
    
    ImGui::Separator();
    
    // Reset button
    if (ImGui::Button("Reset Particles")) {
        ui.needsReset = true;
    }
    
    // Help
    ImGui::Separator();
    ImGui::Text("Press 'H' to toggle this UI");
    
    ImGui::End();
}

static void recreate_swapchain(GLFWwindow* win,
                               VkDevice device,
                               vkb::PhysicalDevice phys,
                               VkSurfaceKHR surface,
                               vkb::Device /*vkdev*/,
                               vkb::Swapchain& vksc,
                               std::vector<VkImage>& images,
                               std::vector<VkImageView>& imageViews,
                               std::vector<VkSemaphore>& renderDonePerImage,
                               std::vector<uint8_t>& firstUsePerImage,
                               VkExtent2D& extent)
{
    int fbW=0, fbH=0;
    do { glfwGetFramebufferSize(win, &fbW, &fbH); if(fbW==0||fbH==0) glfwWaitEvents(); } while(fbW==0||fbH==0);
    vkDeviceWaitIdle(device);
    for(VkSemaphore s: renderDonePerImage) if(s) vkDestroySemaphore(device,s,nullptr);
    renderDonePerImage.clear();
    if(!imageViews.empty()){ vksc.destroy_image_views(imageViews); imageViews.clear(); }

    vkb::SwapchainBuilder scb{ phys, device, surface };
    auto new_sc = scb.use_default_format_selection()
        .add_image_usage_flags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
        .set_desired_present_mode(VK_PRESENT_MODE_MAILBOX_KHR)
        .set_old_swapchain(vksc)
        .build();
    if(!new_sc){ vksc.swapchain = VK_NULL_HANDLE; std::fprintf(stderr,"Swapchain recreate failed: %s\n", new_sc.error().message().c_str()); return; }

    vkb::destroy_swapchain(vksc);
    vksc = new_sc.value();
    images = vksc.get_images().value();
    imageViews = vksc.get_image_views().value();
    extent = vksc.extent;

    renderDonePerImage.resize(images.size(), VK_NULL_HANDLE);
    VkSemaphoreCreateInfo ci{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    for(size_t i=0;i<renderDonePerImage.size();++i) VK_CHECK(vkCreateSemaphore(device,&ci,nullptr,&renderDonePerImage[i]));
    firstUsePerImage.assign(images.size(), 1);
}
