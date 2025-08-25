// src/main.cpp
// Vulkan 1.4-first bootstrap + VMA/Volk integration + compute+billboard skeleton.
// Changes:
//  - Try Vulkan 1.4, fall back to 1.3 (logs why if it happens).
//  - Use vmaImportVulkanFunctionsFromVolk() to populate function table (fixes null func assert).
//  - Remove duplicate vmaCreateAllocator() call.
//  - Keep dynamic rendering + sync2 feature chain.

// Platform-specific includes (Windows vs Linux/WSL compatibility)
#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
#endif

#define VK_NO_PROTOTYPES
#include <volk.h>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#include <VkBootstrap.h>

// Header-only VMA (implementation is in vma_impl.cpp)
#include <vma/vk_mem_alloc.h>

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
#include <array>
#include <algorithm>
#include <chrono>
#include <random>
#include <fstream>
#include <iostream>
#include <string>
#include <cmath>
#include <cstring>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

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

int main(){
    // GLFW + Volk
    glfwSetErrorCallback(glfw_err);
    if(!glfwInit()) return 1;
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    GLFWwindow* win = glfwCreateWindow(1280,720,"plasma_vk (compute+billboards)",nullptr,nullptr);
    if(!win){ std::fprintf(stderr,"GLFW window failed\n"); return 1; }
    glfwSetFramebufferSizeCallback(win, framebuffer_size_cb);
    
    // Global shape switching variables
    static uint32_t* g_shapeType = nullptr;
    static float* g_shapeParams = nullptr;
    
    // Keyboard callback for shape switching
    auto key_callback = [](GLFWwindow* window, int key, int scancode, int action, int mods) {
        if (action == GLFW_PRESS && g_shapeType && g_shapeParams) {
            switch (key) {
                case GLFW_KEY_1:
                    *g_shapeType = 0; // Sphere
                    g_shapeParams[0] = 0.5f; // small radius for testing
                    std::printf("[Shape] Switched to SPHERE (radius=%.1f)\n", g_shapeParams[0]);
                    break;
                case GLFW_KEY_2: 
                    *g_shapeType = 1; // Torus
                    g_shapeParams[0] = 1.5f; // major radius
                    g_shapeParams[1] = 0.5f; // minor radius
                    std::printf("[Shape] Switched to TORUS (major=%.1f, minor=%.1f)\n", g_shapeParams[0], g_shapeParams[1]);
                    break;
                case GLFW_KEY_3:
                    *g_shapeType = 2; // Cube
                    g_shapeParams[0] = 1.8f; // half X
                    g_shapeParams[1] = 1.8f; // half Y  
                    g_shapeParams[2] = 1.8f; // half Z
                    std::printf("[Shape] Switched to CUBE (half-extents=%.1f,%.1f,%.1f)\n", g_shapeParams[0], g_shapeParams[1], g_shapeParams[2]);
                    break;
            }
        }
    };
    
    glfwSetKeyCallback(win, key_callback);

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
    // Request mesh shader extension for Milestone 2
    selector.add_required_extension(VK_EXT_MESH_SHADER_EXTENSION_NAME);
    auto phys_ret = selector.select();
    if(!phys_ret){ std::fprintf(stderr,"PhysicalDevice: %s\n", phys_ret.error().message().c_str()); return 1; }
    vkb::PhysicalDevice phys = phys_ret.value();

    // Milestone 1: Enable descriptor indexing for bindless descriptors
    VkPhysicalDeviceDescriptorIndexingFeatures descIndexing{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES };
    descIndexing.descriptorBindingPartiallyBound = VK_TRUE;
    descIndexing.descriptorBindingVariableDescriptorCount = VK_TRUE; 
    descIndexing.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
    descIndexing.descriptorBindingStorageImageUpdateAfterBind = VK_TRUE;
    descIndexing.descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
    descIndexing.runtimeDescriptorArray = VK_TRUE;
    
    // Milestone 2: Enable mesh shaders for GPU quad generation
    VkPhysicalDeviceMeshShaderFeaturesEXT meshFeatures{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT };
    meshFeatures.meshShader = VK_TRUE;
    meshFeatures.taskShader = VK_TRUE; // Optional task shader for hierarchical culling
    
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES };
    timeline.timelineSemaphore = VK_TRUE;
    timeline.pNext = &descIndexing;
    descIndexing.pNext = &meshFeatures;
    
    VkPhysicalDeviceSynchronization2Features sync2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES };
    sync2.synchronization2 = VK_TRUE;
    sync2.pNext = &timeline;
    
    VkPhysicalDeviceDynamicRenderingFeatures dyn{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES };
    dyn.dynamicRendering = VK_TRUE;
    dyn.pNext = &sync2;
    
    vkb::DeviceBuilder db{ phys };
    db.add_pNext(&dyn);
    
    // TODO: Enable wireframe features later
    // For now, disable line mode to get particles working
    // Mesh shader extension is enabled via features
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

    // Timeline semaphores for graphics and compute domains (Milestone 0)
    VkSemaphoreTypeCreateInfo timelineTypeInfo{ VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO };
    timelineTypeInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    timelineTypeInfo.initialValue = 0;
    
    VkSemaphoreCreateInfo timelineSemCI{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    timelineSemCI.pNext = &timelineTypeInfo;
    
    VkSemaphore gfxTimelineSem, computeTimelineSem;
    VK_CHECK(vkCreateSemaphore(device, &timelineSemCI, nullptr, &gfxTimelineSem));
    VK_CHECK(vkCreateSemaphore(device, &timelineSemCI, nullptr, &computeTimelineSem));
    
    uint64_t gfxTimelineValue = 1;
    uint64_t computeTimelineValue = 1;
    
    // Binary semaphores for swapchain (still needed for present)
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

    // === Milestone 1: Production-grade particle system (1M particles) ===
    const uint32_t PARTICLE_COUNT = 1000000; // 1M particles for 4060 Ti performance target
    const VkDeviceSize BUF_BYTES = PARTICLE_COUNT * sizeof(float) * 4; // vec4 per buffer
    Buffer posSSBO = make_ssbo(allocator, BUF_BYTES);
    Buffer velSSBO = make_ssbo(allocator, BUF_BYTES);

    // Initialize 1M particles with better 3D distribution
    {
        std::mt19937 rng(42);
        std::uniform_real_distribution<float> U(-1.5f, 1.5f);  // Start inside sphere 
        std::uniform_real_distribution<float> V(-1.5f, 1.5f);  // Start inside sphere
        std::uniform_real_distribution<float> W(-1.5f, 1.5f);  // Start inside sphere
        std::uniform_real_distribution<float> Speed(-0.2f, 0.2f); // Velocity range

        float* p = reinterpret_cast<float*>(posSSBO.info.pMappedData);
        float* v = reinterpret_cast<float*>(velSSBO.info.pMappedData);

        for(uint32_t i = 0; i < PARTICLE_COUNT; i++) {
            // Position in 3D space (not just 2D!)
            p[4*i + 0] = U(rng);  // X position
            p[4*i + 1] = V(rng);  // Y position
            p[4*i + 2] = W(rng);  // Z position (was 0.0f before!)
            p[4*i + 3] = 1.0f;    // W component

            // Velocity in 3D space
            v[4*i + 0] = Speed(rng);  // X velocity
            v[4*i + 1] = Speed(rng);  // Y velocity
            v[4*i + 2] = Speed(rng);  // Z velocity (add movement in Z!)
            v[4*i + 3] = 0.0f;       // W component
        }

        vmaFlushAllocation(allocator, posSSBO.alloc, 0, VK_WHOLE_SIZE);
        vmaFlushAllocation(allocator, velSSBO.alloc, 0, VK_WHOLE_SIZE);

        std::printf("Initialized %u particles (%.1f MB total) in 3D space\n",
                   PARTICLE_COUNT, (BUF_BYTES * 2) / (1024.0f * 1024.0f));
    }
    // Descriptors: set 0 => binding 0 pos SSBO, binding 1 vel SSBO
    VkDescriptorSetLayoutBinding b0{}; b0.binding=0; b0.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; b0.descriptorCount=1; 
    b0.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_MESH_BIT_EXT | VK_SHADER_STAGE_FRAGMENT_BIT; // Add fragment shader access for volume rendering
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
    vkUpdateDescriptorSets(device, (uint32_t)writes.size(), writes.data(), 0, nullptr);

    // Pipelines
    auto compBytes = load_spirv("shaders/particles.comp.spv");
    VkShaderModuleCreateInfo smCI{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    smCI.codeSize = compBytes.size()*sizeof(uint32_t); smCI.pCode = compBytes.data();
    VkShaderModule compSM; VK_CHECK(vkCreateShaderModule(device,&smCI,nullptr,&compSM));
    VkPushConstantRange pcCompute{}; pcCompute.offset=0; pcCompute.size=32; pcCompute.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT;
    VkPipelineLayoutCreateInfo plCI{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    plCI.setLayoutCount=1; plCI.pSetLayouts=&setLayout; plCI.pushConstantRangeCount=1; plCI.pPushConstantRanges=&pcCompute;
    VkPipelineLayout compLayout; VK_CHECK(vkCreatePipelineLayout(device,&plCI,nullptr,&compLayout));
    VkPipelineShaderStageCreateInfo cs{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    cs.stage = VK_SHADER_STAGE_COMPUTE_BIT; cs.module = compSM; cs.pName = "main";
    VkComputePipelineCreateInfo cpCI{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    cpCI.stage = cs; cpCI.layout = compLayout;
    VkPipeline compPipe; VK_CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cpCI, nullptr, &compPipe));

    // Create both vertex and mesh shader pipelines for comparison
    bool useMeshShaders = false; // Toggle for testing (will make dynamic later)
    
    // Check if mesh shaders are available
    uint32_t devExtCount = 0;
    vkEnumerateDeviceExtensionProperties(phys.physical_device, nullptr, &devExtCount, nullptr);
    std::vector<VkExtensionProperties> availableExts(devExtCount);
    vkEnumerateDeviceExtensionProperties(phys.physical_device, nullptr, &devExtCount, availableExts.data());
    bool meshShadersAvailable = false;
    for(const auto& ext : availableExts) {
        if(strcmp(ext.extensionName, VK_EXT_MESH_SHADER_EXTENSION_NAME) == 0) {
            meshShadersAvailable = true;
            break;
        }
    }
    
    if(meshShadersAvailable) {
        std::cout << "[Milestone 2] Mesh shaders available! Building mesh shader pipeline...\n";
        useMeshShaders = true; // Enable by default if available
    } else {
        std::cout << "[Milestone 2] Mesh shaders not available, using instanced rendering\n";
    }
    
    auto vertBytes = load_spirv("shaders/particles_billboard.vert.spv");
    auto fragBytes = load_spirv("shaders/particles_billboard.frag.spv");
    VkShaderModule vertSM, fragSM;
    smCI.codeSize = vertBytes.size()*sizeof(uint32_t); smCI.pCode = vertBytes.data(); VK_CHECK(vkCreateShaderModule(device,&smCI,nullptr,&vertSM));
    smCI.codeSize = fragBytes.size()*sizeof(uint32_t); smCI.pCode = fragBytes.data(); VK_CHECK(vkCreateShaderModule(device,&smCI,nullptr,&fragSM));
    VkPushConstantRange pcGraphics{}; pcGraphics.offset=0; pcGraphics.size=8; pcGraphics.stageFlags=VK_SHADER_STAGE_VERTEX_BIT;
    VkPipelineLayoutCreateInfo gplCI{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    gplCI.setLayoutCount=1; gplCI.pSetLayouts=&setLayout; gplCI.pushConstantRangeCount=1; gplCI.pPushConstantRanges=&pcGraphics;
    VkPipelineLayout gfxLayout; VK_CHECK(vkCreatePipelineLayout(device,&gplCI,nullptr,&gfxLayout));
    VkPipelineShaderStageCreateInfo vs{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    vs.stage=VK_SHADER_STAGE_VERTEX_BIT; vs.module=vertSM; vs.pName="main";
    VkPipelineShaderStageCreateInfo fs{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    fs.stage=VK_SHADER_STAGE_FRAGMENT_BIT; fs.module=fragSM; fs.pName="main";
    VkPipelineShaderStageCreateInfo stages[2] = {vs,fs};
    
    // Empty vertex input state (procedural vertex generation in shader)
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
    attBlend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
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
    VkPipeline gfxPipe; VK_CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpCI, nullptr, &gfxPipe));
    
    // Milestone 2: Create mesh shader pipeline
    VkPipeline meshPipe = VK_NULL_HANDLE;
    VkShaderModule meshSM = VK_NULL_HANDLE;
    VkPipelineLayout meshLayout = VK_NULL_HANDLE;
    
    if(meshShadersAvailable && useMeshShaders) {
        // Load mesh shader
        auto meshBytes = load_spirv("shaders/particles_billboard.mesh.spv");
        smCI.codeSize = meshBytes.size()*sizeof(uint32_t); 
        smCI.pCode = meshBytes.data(); 
        VK_CHECK(vkCreateShaderModule(device,&smCI,nullptr,&meshSM));
        
        // Create mesh layout with proper push constant for MVP matrix
        VkPushConstantRange pcMesh{};
        pcMesh.offset = 0;
        pcMesh.size = sizeof(float) * 16 + sizeof(float) * 2; // mat4 mvp + vec2 viewport
        pcMesh.stageFlags = VK_SHADER_STAGE_MESH_BIT_EXT;
        
        VkPipelineLayoutCreateInfo meshLayoutCI{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        meshLayoutCI.setLayoutCount = 1;
        meshLayoutCI.pSetLayouts = &setLayout;
        meshLayoutCI.pushConstantRangeCount = 1;
        meshLayoutCI.pPushConstantRanges = &pcMesh;
        VK_CHECK(vkCreatePipelineLayout(device, &meshLayoutCI, nullptr, &meshLayout));
        
        // Create mesh shader stage
        VkPipelineShaderStageCreateInfo meshStage{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        meshStage.stage = VK_SHADER_STAGE_MESH_BIT_EXT;
        meshStage.module = meshSM;
        meshStage.pName = "main";
        
        VkPipelineShaderStageCreateInfo meshStages[2] = {meshStage, fs}; // Mesh + Fragment
        
        // Create mesh pipeline (no vertex input needed!)
        VkGraphicsPipelineCreateInfo meshPipeCI{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        meshPipeCI.stageCount = 2;
        meshPipeCI.pStages = meshStages;
        meshPipeCI.pVertexInputState = nullptr; // No vertex input for mesh shaders!
        meshPipeCI.pInputAssemblyState = nullptr; // No input assembly for mesh shaders!
        meshPipeCI.pViewportState = &vp;
        meshPipeCI.pRasterizationState = &rs;
        meshPipeCI.pMultisampleState = &ms;
        meshPipeCI.pColorBlendState = &cb;
        meshPipeCI.pDynamicState = &ds;
        meshPipeCI.layout = meshLayout;
        meshPipeCI.pNext = &renderInfo;
        
        VK_CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &meshPipeCI, nullptr, &meshPipe));
        std::cout << "[Milestone 2] Mesh shader pipeline created successfully!\n";
    }
    
    // Volumetric raymarching pipeline (renders behind particles)
    // Enable volume rendering - variable shadowing issue fixed!
    bool enableVolumeRendering = true;
    VkPipeline volumePipe = VK_NULL_HANDLE;
    VkPipelineLayout volumeLayout = VK_NULL_HANDLE;
    VkShaderModule fullscreenVertSM = VK_NULL_HANDLE, volumeFragSM = VK_NULL_HANDLE;
    
    if(enableVolumeRendering) {
        auto fullscreenVertBytes = load_spirv("shaders/fullscreen.vert.spv");
        auto volumeFragBytes = load_spirv("shaders/volume_raymarch.frag.spv");
        smCI.codeSize = fullscreenVertBytes.size()*sizeof(uint32_t); smCI.pCode = fullscreenVertBytes.data(); 
        VK_CHECK(vkCreateShaderModule(device,&smCI,nullptr,&fullscreenVertSM));
        smCI.codeSize = volumeFragBytes.size()*sizeof(uint32_t); smCI.pCode = volumeFragBytes.data(); 
        VK_CHECK(vkCreateShaderModule(device,&smCI,nullptr,&volumeFragSM));
    
    // Volume pipeline layout with larger push constants for camera matrix
    VkPushConstantRange pcVolume{};
    pcVolume.offset = 0;
    pcVolume.size = sizeof(float) * 16 + sizeof(float) * 4 + sizeof(float) * 4; // invMVP + cameraPos + volumeParams
    pcVolume.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    
    VkPipelineLayoutCreateInfo volumeLayoutCI{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    volumeLayoutCI.setLayoutCount = 1;
    volumeLayoutCI.pSetLayouts = &setLayout;
    volumeLayoutCI.pushConstantRangeCount = 1;
    volumeLayoutCI.pPushConstantRanges = &pcVolume;
    VK_CHECK(vkCreatePipelineLayout(device, &volumeLayoutCI, nullptr, &volumeLayout));
    
    // Debug logging as suggested by GPT-5
    assert(volumeLayout != VK_NULL_HANDLE);
    std::printf("[Volumetric] layout=%p (created)\n", (void*)volumeLayout);
    
    // Volume shader stages
    VkPipelineShaderStageCreateInfo volumeVS{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    volumeVS.stage = VK_SHADER_STAGE_VERTEX_BIT; volumeVS.module = fullscreenVertSM; volumeVS.pName = "main";
    VkPipelineShaderStageCreateInfo volumeFS{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    volumeFS.stage = VK_SHADER_STAGE_FRAGMENT_BIT; volumeFS.module = volumeFragSM; volumeFS.pName = "main";
    VkPipelineShaderStageCreateInfo volumeStages[2] = {volumeVS, volumeFS};
    
    // Volume blend state (additive blending for plasma effects)
    VkPipelineColorBlendAttachmentState volumeBlend{};
    volumeBlend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT;
    volumeBlend.blendEnable = VK_TRUE;
    volumeBlend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    volumeBlend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    volumeBlend.colorBlendOp = VK_BLEND_OP_ADD;
    volumeBlend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    volumeBlend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    volumeBlend.alphaBlendOp = VK_BLEND_OP_ADD;
    VkPipelineColorBlendStateCreateInfo volumeCB{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    volumeCB.attachmentCount = 1; volumeCB.pAttachments = &volumeBlend;
    
    // Volume pipeline (no vertex input - fullscreen triangle)
    VkGraphicsPipelineCreateInfo volumePipeCI{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    volumePipeCI.stageCount = 2;
    volumePipeCI.pStages = volumeStages;
    volumePipeCI.pVertexInputState = &vi;
    volumePipeCI.pInputAssemblyState = &ia;
    volumePipeCI.pViewportState = &vp;
    volumePipeCI.pRasterizationState = &rs;
    volumePipeCI.pMultisampleState = &ms;
    volumePipeCI.pColorBlendState = &volumeCB;
    volumePipeCI.pDynamicState = &ds;
    volumePipeCI.layout = volumeLayout;
    volumePipeCI.pNext = &renderInfo;
    
    VK_CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &volumePipeCI, nullptr, &volumePipe));
    std::cout << "[Volumetric] Raymarching pipeline created successfully!\n";
    } // End of volume rendering if block

    // ============ WIREFRAME RENDERING SETUP ============
    // Generate wireframe geometry for sphere, torus, cube
    std::vector<float> sphereVertices;
    std::vector<uint16_t> sphereIndices;
    std::vector<float> torusVertices;
    std::vector<uint16_t> torusIndices;
    std::vector<float> cubeVertices;
    std::vector<uint16_t> cubeIndices;

    // Generate sphere wireframe (3 circles in XY, XZ, YZ planes)
    const int circleSegments = 32;
    for (int plane = 0; plane < 3; plane++) {
        uint16_t baseVertex = sphereVertices.size() / 3;
        for (int i = 0; i < circleSegments; i++) {
            float angle = 2.0f * M_PI * i / circleSegments;
            float x = cos(angle), y = sin(angle), z = 0.0f;
            
            if (plane == 0) sphereVertices.insert(sphereVertices.end(), {x, y, z});      // XY plane
            else if (plane == 1) sphereVertices.insert(sphereVertices.end(), {x, z, y}); // XZ plane  
            else sphereVertices.insert(sphereVertices.end(), {z, x, y});                 // YZ plane
            
            sphereIndices.push_back(baseVertex + i);
            sphereIndices.push_back(baseVertex + (i + 1) % circleSegments);
        }
    }

    // Generate torus wireframe (parametric surface)
    const int torusMajorSegs = 16;
    const int torusMinorSegs = 8;
    for (int i = 0; i < torusMajorSegs; i++) {
        for (int j = 0; j < torusMinorSegs; j++) {
            float u = 2.0f * M_PI * i / torusMajorSegs; // major angle
            float v = 2.0f * M_PI * j / torusMinorSegs; // minor angle
            torusVertices.insert(torusVertices.end(), {u, v, 0.0f}); // Store parametric coords
        }
    }
    // Connect torus vertices in a grid
    for (int i = 0; i < torusMajorSegs; i++) {
        for (int j = 0; j < torusMinorSegs; j++) {
            int curr = i * torusMinorSegs + j;
            int nextI = ((i + 1) % torusMajorSegs) * torusMinorSegs + j;
            int nextJ = i * torusMinorSegs + ((j + 1) % torusMinorSegs);
            
            torusIndices.insert(torusIndices.end(), {(uint16_t)curr, (uint16_t)nextI});
            torusIndices.insert(torusIndices.end(), {(uint16_t)curr, (uint16_t)nextJ});
        }
    }

    // Generate cube wireframe (8 vertices, 12 edges)  
    cubeVertices = {
        -1,-1,-1,  1,-1,-1,  1, 1,-1, -1, 1,-1,  // Bottom face
        -1,-1, 1,  1,-1, 1,  1, 1, 1, -1, 1, 1   // Top face
    };
    cubeIndices = {
        0u,1u, 1u,2u, 2u,3u, 3u,0u,  // Bottom edges
        4u,5u, 5u,6u, 6u,7u, 7u,4u,  // Top edges  
        0u,4u, 1u,5u, 2u,6u, 3u,7u   // Vertical edges
    };

    // Create wireframe vertex buffers
    VmaAllocation sphereVBO_alloc, sphereIBO_alloc, torusVBO_alloc, torusIBO_alloc, cubeVBO_alloc, cubeIBO_alloc;
    VkBuffer sphereVBO, sphereIBO, torusVBO, torusIBO, cubeVBO, cubeIBO;
    
    auto createWireframeBuffers = [&](const std::vector<float>& vertices, const std::vector<uint16_t>& indices,
                                      VkBuffer& vbo, VmaAllocation& vbo_alloc, VkBuffer& ibo, VmaAllocation& ibo_alloc) {
        VkBufferCreateInfo vbCI{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        vbCI.size = vertices.size() * sizeof(float);
        vbCI.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        
        VmaAllocationCreateInfo vmaCI{};
        vmaCI.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
        
        VK_CHECK(vmaCreateBuffer(allocator, &vbCI, &vmaCI, &vbo, &vbo_alloc, nullptr));
        
        void* data;
        vmaMapMemory(allocator, vbo_alloc, &data);
        memcpy(data, vertices.data(), vbCI.size);
        vmaUnmapMemory(allocator, vbo_alloc);
        
        VkBufferCreateInfo ibCI{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        ibCI.size = indices.size() * sizeof(uint16_t);
        ibCI.usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
        
        VK_CHECK(vmaCreateBuffer(allocator, &ibCI, &vmaCI, &ibo, &ibo_alloc, nullptr));
        
        vmaMapMemory(allocator, ibo_alloc, &data);
        memcpy(data, indices.data(), ibCI.size);
        vmaUnmapMemory(allocator, ibo_alloc);
    };
    
    createWireframeBuffers(sphereVertices, sphereIndices, sphereVBO, sphereVBO_alloc, sphereIBO, sphereIBO_alloc);
    createWireframeBuffers(torusVertices, torusIndices, torusVBO, torusVBO_alloc, torusIBO, torusIBO_alloc);  
    createWireframeBuffers(cubeVertices, cubeIndices, cubeVBO, cubeVBO_alloc, cubeIBO, cubeIBO_alloc);

    // Create wireframe pipeline
    auto wireVert = load_spirv("shaders/wireframe.vert.spv");
    auto wireFrag = load_spirv("shaders/wireframe.frag.spv");
    
    VkShaderModuleCreateInfo wireVertSMCI{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    wireVertSMCI.codeSize = wireVert.size() * sizeof(uint32_t);
    wireVertSMCI.pCode = wireVert.data();
    VkShaderModule wireVertSM;
    VK_CHECK(vkCreateShaderModule(device, &wireVertSMCI, nullptr, &wireVertSM));
    
    VkShaderModuleCreateInfo wireFragSMCI{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    wireFragSMCI.codeSize = wireFrag.size() * sizeof(uint32_t);
    wireFragSMCI.pCode = wireFrag.data();
    VkShaderModule wireFragSM;
    VK_CHECK(vkCreateShaderModule(device, &wireFragSMCI, nullptr, &wireFragSM));
    
    VkPipelineShaderStageCreateInfo wireStages[2];
    wireStages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    wireStages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    wireStages[0].module = wireVertSM;
    wireStages[0].pName = "main";
    wireStages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    wireStages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    wireStages[1].module = wireFragSM;
    wireStages[1].pName = "main";
    
    // Wireframe vertex input (position only)
    VkVertexInputBindingDescription wireBinding{};
    wireBinding.binding = 0;
    wireBinding.stride = 3 * sizeof(float);
    wireBinding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    
    VkVertexInputAttributeDescription wireAttr{};
    wireAttr.location = 0;
    wireAttr.binding = 0;
    wireAttr.format = VK_FORMAT_R32G32B32_SFLOAT;
    wireAttr.offset = 0;
    
    VkPipelineVertexInputStateCreateInfo wireVI{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    wireVI.vertexBindingDescriptionCount = 1;
    wireVI.pVertexBindingDescriptions = &wireBinding;
    wireVI.vertexAttributeDescriptionCount = 1;
    wireVI.pVertexAttributeDescriptions = &wireAttr;
    
    // Wireframe assembly (line list)
    VkPipelineInputAssemblyStateCreateInfo wireIA{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    wireIA.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    
    // Wireframe rasterization (fill mode temporarily - TODO: fix features)
    VkPipelineRasterizationStateCreateInfo wireRS{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    wireRS.polygonMode = VK_POLYGON_MODE_FILL; // Temporarily use fill instead of line
    wireRS.cullMode = VK_CULL_MODE_NONE;
    wireRS.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    wireRS.lineWidth = 1.0f; // Standard line width
    
    // Wireframe blend (alpha blending)
    VkPipelineColorBlendAttachmentState wireBlend{};
    wireBlend.blendEnable = VK_TRUE;
    wireBlend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    wireBlend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    wireBlend.colorBlendOp = VK_BLEND_OP_ADD;
    wireBlend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    wireBlend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    wireBlend.alphaBlendOp = VK_BLEND_OP_ADD;
    wireBlend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    
    VkPipelineColorBlendStateCreateInfo wireCB{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    wireCB.attachmentCount = 1;
    wireCB.pAttachments = &wireBlend;
    
    // Wireframe pipeline layout (same MVP push constant as mesh shader)
    VkPushConstantRange wirePCRange{};
    wirePCRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    wirePCRange.offset = 0;
    wirePCRange.size = sizeof(float) * 16 + sizeof(uint32_t) + sizeof(float) * 4; // mvp + shapeType + shapeParams
    
    VkPipelineLayoutCreateInfo wirePLCI{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    wirePLCI.pushConstantRangeCount = 1;
    wirePLCI.pPushConstantRanges = &wirePCRange;
    
    VkPipelineLayout wireLayout;
    VK_CHECK(vkCreatePipelineLayout(device, &wirePLCI, nullptr, &wireLayout));
    
    // Create wireframe graphics pipeline
    VkGraphicsPipelineCreateInfo wirePipeCI{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    wirePipeCI.stageCount = 2;
    wirePipeCI.pStages = wireStages;
    wirePipeCI.pVertexInputState = &wireVI;
    wirePipeCI.pInputAssemblyState = &wireIA;
    wirePipeCI.pViewportState = &vp;
    wirePipeCI.pRasterizationState = &wireRS;
    wirePipeCI.pMultisampleState = &ms;
    wirePipeCI.pColorBlendState = &wireCB;
    wirePipeCI.pDynamicState = &ds;
    wirePipeCI.layout = wireLayout;
    wirePipeCI.pNext = &renderInfo;
    
    VkPipeline wirePipe;
    VK_CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &wirePipeCI, nullptr, &wirePipe));
    std::cout << "[Wireframe] Pipeline created successfully!\n";
    // ============ END WIREFRAME SETUP ============

    auto t0 = std::chrono::steady_clock::now();
    
    // FPS counter for Milestone 2 performance comparison
    auto lastFPSTime = std::chrono::high_resolution_clock::now();
    int frameCount = 0;
    float currentFPS = 0.0f;

    while(!glfwWindowShouldClose(win)){
        glfwPollEvents();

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

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compPipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compLayout, 0, 1, &dset, 0, nullptr);
        // Shape confinement parameters
        static uint32_t shapeType = 0; // 0=sphere, 1=torus, 2=cube  
        static float shapeParams[4] = {2.5f, 0.8f, 2.0f, 2.0f}; // sphere: radius=2.5 (larger than particle init range)
        
        static bool printedParams = false;
        if (!printedParams) {
            std::printf("[Volume] Shape=%u, Params=[%.1f,%.1f,%.1f,%.1f]\n", 
                       shapeType, shapeParams[0], shapeParams[1], shapeParams[2], shapeParams[3]);
            printedParams = true;
        }
        
        // Connect to global keyboard callback pointers
        g_shapeType = &shapeType;
        g_shapeParams = shapeParams;
        
        struct { 
            float dt; 
            uint32_t count; 
            uint32_t shapeType;
            float shapeParams[4];
        } PCc{ dt, PARTICLE_COUNT, shapeType, {shapeParams[0], shapeParams[1], shapeParams[2], shapeParams[3]} };
        vkCmdPushConstants(cmd, compLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PCc), &PCc);
        uint32_t groups = (PARTICLE_COUNT + 256 - 1)/256;
        static bool loggedOnceCompute = false;
        if (!loggedOnceCompute) {
            std::printf("[Compute] Dispatching %u groups, dt=%f\n", groups, dt);
            loggedOnceCompute = true;
        }
        vkCmdDispatch(cmd, groups, 1, 1);

        // SSBO write -> mesh shader read (FIXED!)
        VkMemoryBarrier2 mem{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        mem.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mem.srcAccessMask= VK_ACCESS_2_SHADER_WRITE_BIT;
        mem.dstStageMask = VK_PIPELINE_STAGE_2_MESH_SHADER_BIT_EXT;  // Use mesh shader, not vertex!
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

        // Render volumetric effects first (background layer)
        if(enableVolumeRendering && volumePipe != VK_NULL_HANDLE && volumeLayout != VK_NULL_HANDLE) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, volumePipe);
            
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, volumeLayout, 0, 1, &dset, 0, nullptr);
        
        // Push constants for volume rendering
        struct {
            float invMVP[16];     // Inverse MVP for ray generation
            float cameraPos[4];   // Camera position
            float volumeParams[4]; // density, stepSize, maxSteps, time
        } volumePC;
        
        // Calculate time for animation
        auto volumeCurrentTime = std::chrono::steady_clock::now();
        float volumeTime = std::chrono::duration<float>(volumeCurrentTime - t0).count();
        
        // Create inverse MVP matrix (simplified)
        memset(volumePC.invMVP, 0, sizeof(volumePC.invMVP));
        volumePC.invMVP[0] = volumePC.invMVP[5] = volumePC.invMVP[10] = volumePC.invMVP[15] = 1.0f; // Identity for now
        
        // Camera position (matching the mesh shader rotation)
        float volumeRotationAngle = volumeTime * 0.5f;
        float volumeRadius = 2.0f;
        volumePC.cameraPos[0] = volumeRadius * cos(volumeRotationAngle);
        volumePC.cameraPos[1] = 0.5f;
        volumePC.cameraPos[2] = volumeRadius * sin(volumeRotationAngle);
        volumePC.cameraPos[3] = 1.0f;
        
        // Volume parameters
        volumePC.volumeParams[0] = 0.8f;  // density multiplier
        volumePC.volumeParams[1] = 0.05f; // step size
        volumePC.volumeParams[2] = 32.0f; // max steps
        volumePC.volumeParams[3] = volumeTime;  // animation time
        
        vkCmdPushConstants(cmd, volumeLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(volumePC), &volumePC);
        vkCmdDraw(cmd, 3, 1, 0, 0); // Draw fullscreen triangle
        } // End volume rendering
        
         // Use mesh shader pipeline if available
        if(useMeshShaders && meshPipe != VK_NULL_HANDLE) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, meshPipe);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, meshLayout, 0, 1, &dset, 0, nullptr);

            // Push MVP matrix and viewport for mesh shader
            struct {
                float mvp[16]; // Proper MVP matrix with projection
                float viewport[2];
            } meshPC;

            // Create rotating 3D camera for better visualization
            auto meshCurrentTime = std::chrono::steady_clock::now();
            float meshTime = std::chrono::duration<float>(meshCurrentTime - t0).count();
            float meshRotationAngle = meshTime * 0.5f; // Rotate slowly

            // Camera position rotating around origin
            float meshRadius = 3.0f; // Move camera further back
            float camX = meshRadius * cos(meshRotationAngle);
            float camZ = meshRadius * sin(meshRotationAngle);
            float camY = 1.0f; // Slight elevation

            // Create VIEW matrix (look-at)
            float viewMatrix[16];
            memset(viewMatrix, 0, sizeof(viewMatrix));

            // Forward vector (camera to origin)
            float fwdX = -camX / meshRadius;
            float fwdY = -camY / meshRadius;
            float fwdZ = -camZ / meshRadius;

            // Right vector (cross product of forward and world up)
            float rightX = -fwdZ;
            float rightY = 0;
            float rightZ = fwdX;
            float rightLen = sqrt(rightX*rightX + rightZ*rightZ);
            rightX /= rightLen;
            rightZ /= rightLen;

            // Up vector (cross product of right and forward)
            float upX = rightY * fwdZ - rightZ * fwdY;
            float upY = rightZ * fwdX - rightX * fwdZ;
            float upZ = rightX * fwdY - rightY * fwdX;

            // Fill view matrix
            viewMatrix[0] = rightX;  viewMatrix[1] = upX;  viewMatrix[2] = -fwdX;  viewMatrix[3] = 0;
            viewMatrix[4] = rightY;  viewMatrix[5] = upY;  viewMatrix[6] = -fwdY;  viewMatrix[7] = 0;
            viewMatrix[8] = rightZ;  viewMatrix[9] = upZ;  viewMatrix[10] = -fwdZ; viewMatrix[11] = 0;
            viewMatrix[12] = -(rightX*camX + rightY*camY + rightZ*camZ);
            viewMatrix[13] = -(upX*camX + upY*camY + upZ*camZ);
            viewMatrix[14] = -(-fwdX*camX + -fwdY*camY + -fwdZ*camZ);
            viewMatrix[15] = 1;

            // Create PROJECTION matrix (perspective)
            float projMatrix[16];
            memset(projMatrix, 0, sizeof(projMatrix));

            float aspect = (float)extent.width / (float)extent.height;
            float fovY = 60.0f * (float)M_PI / 180.0f; // 60 degree FOV
            float nearPlane = 0.1f;
            float farPlane = 100.0f;

            float tanHalfFov = tan(fovY * 0.5f);
            float range = farPlane - nearPlane;

            projMatrix[0] = 1.0f / (aspect * tanHalfFov);  // X scale
            projMatrix[5] = 1.0f / tanHalfFov;             // Y scale
            projMatrix[10] = -(farPlane + nearPlane) / range;
            projMatrix[11] = -1.0f;                        // Perspective divide
            projMatrix[14] = -(2.0f * farPlane * nearPlane) / range;
            projMatrix[15] = 0.0f;

            // Multiply projection * view to get final MVP
            // MVP = Projection * View (view already includes model transform via camera position)
            for(int i = 0; i < 4; i++) {
                for(int j = 0; j < 4; j++) {
                    meshPC.mvp[i*4 + j] = 0;
                    for(int k = 0; k < 4; k++) {
                        meshPC.mvp[i*4 + j] += projMatrix[i*4 + k] * viewMatrix[k*4 + j];
                    }
                }
            }

            meshPC.viewport[0] = (float)extent.width;
            meshPC.viewport[1] = (float)extent.height;

            // Render wireframe confinement volume
            {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wirePipe);
                
                struct {
                    float mvp[16];
                    uint32_t shapeType;
                    float shapeParams[4];
                } wirePC;
                
                // Copy MVP matrix
                memcpy(wirePC.mvp, meshPC.mvp, sizeof(float) * 16);
                wirePC.shapeType = shapeType;
                memcpy(wirePC.shapeParams, shapeParams, sizeof(float) * 4);
                
                vkCmdPushConstants(cmd, wireLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(wirePC), &wirePC);
                
                VkBuffer currentVBO;
                VkBuffer currentIBO;
                uint32_t indexCount;
                
                if (shapeType == 0) {
                    currentVBO = sphereVBO;
                    currentIBO = sphereIBO;
                    indexCount = sphereIndices.size();
                } else if (shapeType == 1) {
                    currentVBO = torusVBO;
                    currentIBO = torusIBO;
                    indexCount = torusIndices.size();
                } else {
                    currentVBO = cubeVBO;
                    currentIBO = cubeIBO;
                    indexCount = cubeIndices.size();
                }
                
                VkDeviceSize offset = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &currentVBO, &offset);
                vkCmdBindIndexBuffer(cmd, currentIBO, 0, VK_INDEX_TYPE_UINT16);
                vkCmdDrawIndexed(cmd, indexCount, 1, 0, 0, 0);
            }

            // NOW bind mesh shader pipeline and draw particles
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, meshPipe);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, meshLayout, 0, 1, &dset, 0, nullptr);
            vkCmdPushConstants(cmd, meshLayout, VK_SHADER_STAGE_MESH_BIT_EXT, 0, sizeof(meshPC), &meshPC);

            // Dispatch mesh shader workgroups (32 particles per workgroup)
            uint32_t workgroupCount = (PARTICLE_COUNT + 31) / 32;
            static bool loggedOnce = false;
            if (!loggedOnce) {
                std::printf("[Mesh] Dispatching %u workgroups for %u particles\n", workgroupCount, PARTICLE_COUNT);
                loggedOnce = true;
            }
            vkCmdDrawMeshTasksEXT(cmd, workgroupCount, 1, 1);
        } else {
            // Fallback to vertex shader pipeline
            VkPipeline gfxPipeLocal = gfxPipe;
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gfxPipeLocal);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gfxLayout, 0, 1, &dset, 0, nullptr);
            struct { float size; uint32_t offset; } PCg{ 0.01f, 0 };
            vkCmdPushConstants(cmd, gfxLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(PCg), &PCg);
            vkCmdDraw(cmd, 4, PARTICLE_COUNT, 0, 0);
        }

        vkCmdEndRendering(cmd);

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

        // Modern VkSubmitInfo2 with timeline semaphores (Milestone 0)
        VkSemaphore renderSem = renderDonePerImage[idx];
        
        VkSemaphoreSubmitInfo waitSemInfo{ VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
        waitSemInfo.semaphore = acquireSem;
        waitSemInfo.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        
        VkCommandBufferSubmitInfo cmdSubmitInfo{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO };
        cmdSubmitInfo.commandBuffer = cmd;
        
        VkSemaphoreSubmitInfo signalSemInfo[2] = {};
        signalSemInfo[0] = { VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
        signalSemInfo[0].semaphore = renderSem;
        signalSemInfo[0].stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        
        signalSemInfo[1] = { VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
        signalSemInfo[1].semaphore = gfxTimelineSem;
        signalSemInfo[1].value = gfxTimelineValue;
        signalSemInfo[1].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        
        VkSubmitInfo2 submit2{ VK_STRUCTURE_TYPE_SUBMIT_INFO_2 };
        submit2.waitSemaphoreInfoCount = 1;
        submit2.pWaitSemaphoreInfos = &waitSemInfo;
        submit2.commandBufferInfoCount = 1;
        submit2.pCommandBufferInfos = &cmdSubmitInfo;
        submit2.signalSemaphoreInfoCount = 2;
        submit2.pSignalSemaphoreInfos = signalSemInfo;
        
        VK_CHECK(vkQueueSubmit2(gfxQ, 1, &submit2, inFlight));
        gfxTimelineValue++;

        VkPresentInfoKHR present{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
        present.waitSemaphoreCount=1; present.pWaitSemaphores=&renderSem;
        present.swapchainCount=1; present.pSwapchains=&vksc.swapchain; present.pImageIndices=&idx;
        VkResult pr = vkQueuePresentKHR(presentQ,&present);
        if(pr==VK_ERROR_OUT_OF_DATE_KHR || pr==VK_SUBOPTIMAL_KHR){ gFramebufferResized = true; } else { VK_CHECK(pr); }
        
        // Update FPS counter
        frameCount++;
        auto currentTime = std::chrono::high_resolution_clock::now();
        float deltaTime = std::chrono::duration<float>(currentTime - lastFPSTime).count();
        if(deltaTime >= 1.0f) { // Update every second
            currentFPS = frameCount / deltaTime;
            const char* pipelineType = (useMeshShaders && meshPipe != VK_NULL_HANDLE) ? "Mesh Shaders" : "Instanced";
            std::cout << "[Milestone 2] FPS: " << currentFPS 
                      << " | Pipeline: " << pipelineType 
                      << " | Particles: " << PARTICLE_COUNT << std::endl;
            frameCount = 0;
            lastFPSTime = currentTime;
        }
    }

    // Cleanup
    vkDeviceWaitIdle(device);
    
    // Clean up timeline semaphores
    vkDestroySemaphore(device, gfxTimelineSem, nullptr);
    vkDestroySemaphore(device, computeTimelineSem, nullptr);
    
    // Clean up mesh shader resources (Milestone 2)
    if(meshPipe != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, meshPipe, nullptr);
        vkDestroyPipelineLayout(device, meshLayout, nullptr);
        vkDestroyShaderModule(device, meshSM, nullptr);
    }
    
    // Clean up volumetric rendering resources
    if(volumePipe != VK_NULL_HANDLE) vkDestroyPipeline(device, volumePipe, nullptr);
    if(volumeLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, volumeLayout, nullptr);
    if(fullscreenVertSM != VK_NULL_HANDLE) vkDestroyShaderModule(device, fullscreenVertSM, nullptr);
    if(volumeFragSM != VK_NULL_HANDLE) vkDestroyShaderModule(device, volumeFragSM, nullptr);
    
    destroy_buffer(allocator, posSSBO);
    destroy_buffer(allocator, velSSBO);
    vmaDestroyAllocator(allocator);

    // (destroy pipelines/layouts/shaders/descriptors/semaphores/cmdpool/swapchain/instance as in your previous file)
    // ... same as before ...
    return 0;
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
