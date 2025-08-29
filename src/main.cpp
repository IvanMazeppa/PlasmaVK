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

// GLM for matrix/vector math
#define GLM_FORCE_DEPTH_ZERO_TO_ONE // Vulkan NDC
#define GLM_FORCE_LEFT_HANDED       // Vulkan coordinate system
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

// Simple on-screen text overlay (no external UI dependencies)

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
#include <cstddef>

// Minimal half->float converter for R16F readback
static float half_to_float(uint16_t h){
    uint32_t s = (h >> 15) & 0x00000001u;
    uint32_t e = (h >> 10) & 0x0000001fu;
    uint32_t f = (h & 0x03ffu);
    uint32_t out;
    if (e == 0) {
        if (f == 0) {
            out = s << 31; // zero
        } else {
            // subnormal
            while ((f & 0x0400u) == 0) { f <<= 1; e--; }
            f &= 0x03ffu; e++;
            e = e + (127 - 15);
            out = (s << 31) | (e << 23) | (f << 13);
        }
    } else if (e == 31) {
        // Inf/NaN
        out = (s << 31) | (0xffu << 23) | (f ? 0x1u : 0x0u);
    } else {
        e = e + (127 - 15);
        out = (s << 31) | (e << 23) | (f << 13);
    }
    float r; std::memcpy(&r, &out, sizeof(r));
    return r;
}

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
    
    // Global control variables
    static uint32_t* g_shapeType = nullptr;
    static float* g_shapeParams = nullptr;
    static float* g_particleSize = nullptr;
    static float* g_restitution = nullptr;
    static uint32_t* g_particleCount = nullptr;
    
    // Global camera variables
    static float g_camYaw = 0.0f;
    static float g_camPitch = 0.0f; 
    static float g_camDist = 8.0f;
    static glm::vec3 g_camTarget(0.0f, 0.0f, 0.0f);
    // Volumetric debug mode: 0=INTERSECT,1=SLICE,2=UV,3=PROC,4=VOLUME
    static int g_volumeMode = 4;
    static float g_densityBoost = 1000.0f; // visibility scaler for density
    // Free-fly camera
    static bool g_freeFly = false;
    static glm::vec3 g_camPos(0.0f, 0.0f, 8.0f);
    
    // Keyboard callback for shape switching
    auto key_callback = [](GLFWwindow* window, int key, int scancode, int action, int mods) {
        if (action == GLFW_PRESS && g_shapeType && g_shapeParams && g_particleSize && g_restitution && g_particleCount) {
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
                case GLFW_KEY_EQUAL: // + key - increase shape size
                    if (*g_shapeType == 0) { // Sphere
                        g_shapeParams[0] = std::min(g_shapeParams[0] + 0.5f, 15.0f);
                        std::printf("[Size] Sphere radius: %.1f\n", g_shapeParams[0]);
                    }
                    break;
                case GLFW_KEY_MINUS: // - key - decrease shape size
                    if (*g_shapeType == 0) { // Sphere
                        g_shapeParams[0] = std::max(g_shapeParams[0] - 0.5f, 1.0f);
                        std::printf("[Size] Sphere radius: %.1f\n", g_shapeParams[0]);
                    }
                    break;
                case GLFW_KEY_Q: // Increase particle size
                    *g_particleSize = std::min(*g_particleSize + 0.2f, 5.0f);
                    std::printf("[Particle] Size: %.1f\n", *g_particleSize);
                    break;
                case GLFW_KEY_A: // Decrease particle size
                    *g_particleSize = std::max(*g_particleSize - 0.2f, 0.1f);
                    std::printf("[Particle] Size: %.1f\n", *g_particleSize);
                    break;
                case GLFW_KEY_W: // Increase restitution
                    *g_restitution = std::min(*g_restitution + 0.1f, 1.0f);
                    std::printf("[Restitution] %.2f\n", *g_restitution);
                    break;
                case GLFW_KEY_S: // Decrease restitution
                    *g_restitution = std::max(*g_restitution - 0.1f, 0.1f);
                    std::printf("[Restitution] %.2f\n", *g_restitution);
                    break;
                case GLFW_KEY_E: // Increase particle count
                    *g_particleCount = std::min(*g_particleCount + 1000u, 1000000u); // Max 1M particles
                    std::printf("[Particles] Count: %u\n", *g_particleCount);
                    break;
                case GLFW_KEY_D: // Decrease particle count  
                    *g_particleCount = std::max(*g_particleCount - 1000u, 100u); // Min 100 particles
                    std::printf("[Particles] Count: %u\n", *g_particleCount);
                    break;
                case GLFW_KEY_R: // Reset camera
                    g_camYaw = 0.0f;
                    g_camPitch = 0.0f;
                    g_camDist = 8.0f;
                    g_camTarget = glm::vec3(0.0f, 0.0f, 0.0f);
                    g_camPos = glm::vec3(0.0f, 0.0f, 8.0f);
                    std::printf("[Camera] Reset to defaults\n");
                    break;
                case GLFW_KEY_ESCAPE:
                    glfwSetWindowShouldClose(window, GLFW_TRUE);
                    break;
                case GLFW_KEY_F: // Toggle free-fly camera
                    g_freeFly = !g_freeFly;
                    std::printf("[Camera] Free-fly: %s (Arrows move, PgUp/PgDn vertical, Shift=boost)\n", g_freeFly?"ON":"OFF");
                    break;
                case GLFW_KEY_M: // Cycle volumetric debug mode
                {
                    g_volumeMode = (g_volumeMode + 1) % 5; // 0..4
                    const char* names[] = {"INTERSECT","SLICE","UV","PROC","VOLUME"};
                    std::printf("[Volume] Mode: %s (press M to cycle)\n", names[g_volumeMode]);
                    char title[256];
                    std::snprintf(title, sizeof(title), "plasma_vk - Mode:%s", names[g_volumeMode]);
                    glfwSetWindowTitle(window, title);
                }
                break;
                case GLFW_KEY_LEFT_BRACKET: // decrease density boost
                case GLFW_KEY_RIGHT_BRACKET: // increase density boost
                {
                    if (key == GLFW_KEY_LEFT_BRACKET) g_densityBoost = std::max(1.0f, g_densityBoost * 0.5f);
                    else g_densityBoost = std::min(1e6f, g_densityBoost * 2.0f);
                    std::printf("[Volume] densityBoost: %.2f (use [ / ] to adjust)\n", g_densityBoost);
                }
                break;
            }
        }
    };
    
    glfwSetKeyCallback(win, key_callback);
    
    // Camera control variables
    static double lastMouseX = 0.0, lastMouseY = 0.0;
    static bool firstMouse = true;
    static bool mouseRightDown = false, mouseMiddleDown = false;
    
    // Mouse button callback for camera controls
    glfwSetMouseButtonCallback(win, [](GLFWwindow* window, int button, int action, int mods) {
        if (button == GLFW_MOUSE_BUTTON_RIGHT) {
            mouseRightDown = (action == GLFW_PRESS);
            firstMouse = true;
        }
        if (button == GLFW_MOUSE_BUTTON_MIDDLE) {
            mouseMiddleDown = (action == GLFW_PRESS);
            firstMouse = true;
        }
    });
    
    // Scroll callback for zoom
    glfwSetScrollCallback(win, [](GLFWwindow* window, double xoffset, double yoffset) {
        g_camDist = std::max(0.5f, g_camDist - (float)yoffset * 0.5f);
        std::printf("[Camera] Distance: %.2f\n", g_camDist);
    });
    
    // Mouse movement callback for orbit/pan
    glfwSetCursorPosCallback(win, [](GLFWwindow* window, double xpos, double ypos) {
        
        if (firstMouse) {
            lastMouseX = xpos;
            lastMouseY = ypos;
            firstMouse = false;
            return;
        }
        
        double deltaX = xpos - lastMouseX;
        double deltaY = ypos - lastMouseY;
        lastMouseX = xpos;
        lastMouseY = ypos;
        
        const float sensitivity = 0.005f;
        
        if (mouseRightDown) {
            // Orbit camera around target
            g_camYaw += (float)deltaX * sensitivity;
            g_camPitch = std::clamp(g_camPitch - (float)deltaY * sensitivity, -1.5f, 1.5f);
        }
        else if (mouseMiddleDown) {
            // Pan camera target
            float moveSpeed = g_camDist * 0.001f;
            glm::vec3 right = glm::vec3(cos(g_camYaw), 0, -sin(g_camYaw));
            glm::vec3 up = glm::vec3(0, 1, 0);
            g_camTarget -= right * (float)deltaX * moveSpeed;
            g_camTarget += up * (float)deltaY * moveSpeed;
        }
    });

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
    // Robustness2 is present per vulkaninfo on your driver; require it for strong OOB checks
    selector.add_required_extension(VK_EXT_ROBUSTNESS_2_EXTENSION_NAME);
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
    
    // F) Robustness2 to catch OOB reads/writes (helps triage device loss)
    VkPhysicalDeviceRobustness2FeaturesEXT robust2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT };
    robust2.robustBufferAccess2 = VK_TRUE;     // strong bounds checks on buffers
    robust2.robustImageAccess2  = VK_TRUE;     // strong bounds checks on images
    robust2.nullDescriptor      = VK_FALSE;

    // Milestone 2: Enable mesh shaders for GPU quad generation
    VkPhysicalDeviceMeshShaderFeaturesEXT meshFeatures{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT };
    meshFeatures.meshShader = VK_TRUE;
    meshFeatures.taskShader = VK_TRUE; // Optional task shader for hierarchical culling
    
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES };
    timeline.timelineSemaphore = VK_TRUE;
    timeline.pNext = &descIndexing;
    // Chain: timeline -> descIndexing -> robust2 -> meshFeatures
    descIndexing.pNext = &robust2;
    robust2.pNext = &meshFeatures;
    
    VkPhysicalDeviceSynchronization2Features sync2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES };
    sync2.synchronization2 = VK_TRUE;
    sync2.pNext = &timeline;
    
    VkPhysicalDeviceDynamicRenderingFeatures dyn{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES };
    dyn.dynamicRendering = VK_TRUE;
    dyn.pNext = &sync2;
    
    vkb::DeviceBuilder db{ phys };
    db.add_pNext(&dyn);
    // Core feature required when enabling Robustness2 per spec VUID 04000
    VkPhysicalDeviceFeatures coreFeats{};
    coreFeats.robustBufferAccess = VK_TRUE;
   // db.add_required_features(coreFeats);
    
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

    // === Milestone 1: Production-grade particle system (dynamic count) ===
    uint32_t PARTICLE_COUNT = 1000; // Current particle count - controllable via UI
    const uint32_t MAX_PARTICLES = 1000000; // Maximum particle capacity (1M particles)
    const VkDeviceSize BUF_BYTES = MAX_PARTICLES * sizeof(float) * 4; // Allocate for max particles
    Buffer posSSBO = make_ssbo(allocator, BUF_BYTES);
    Buffer velSSBO = make_ssbo(allocator, BUF_BYTES);

    // Initialize particles in proper 3D distribution
    {
        std::mt19937 rng(42);
        const float sphereRadius = 4.0f; // Match simulation parameter
        std::uniform_real_distribution<float> U(-2.5f, 2.5f);  // Spread throughout most of sphere (radius=3.0)
        std::uniform_real_distribution<float> Speed(-0.5f, 2.5f); // Increased velocity for more visible bouncing

        float* p = reinterpret_cast<float*>(posSSBO.info.pMappedData);
        float* v = reinterpret_cast<float*>(velSSBO.info.pMappedData);

        // Initialize all particles (even inactive ones) to prevent undefined behavior
        for(uint32_t i = 0; i < MAX_PARTICLES; i++) {
            // Position in 3D space
            glm::vec3 pos(U(rng), U(rng), U(rng));
            
            // Clamp any positions outside sphere radius to surface (GPT-5 recommendation)
            float len = glm::length(pos);
            if (len > sphereRadius) {
                pos = glm::normalize(pos) * sphereRadius;
            }
            
            p[4*i + 0] = pos.x;
            p[4*i + 1] = pos.y;
            p[4*i + 2] = pos.z;
            p[4*i + 3] = 1.0f;

            // Velocity in 3D space
            v[4*i + 0] = Speed(rng);
            v[4*i + 1] = Speed(rng);
            v[4*i + 2] = Speed(rng);
            v[4*i + 3] = 0.0f;
        }

        vmaFlushAllocation(allocator, posSSBO.alloc, 0, VK_WHOLE_SIZE);
        vmaFlushAllocation(allocator, velSSBO.alloc, 0, VK_WHOLE_SIZE);

        std::printf("Initialized %u particles (%.1f MB allocated for %u max) in 3D space\n",
                   PARTICLE_COUNT, (BUF_BYTES * 2) / (1024.0f * 1024.0f), MAX_PARTICLES);
    }

    // ---- Milestone 1: 3D Volume Resources (rho, temp, brick occupancy) ----
    const uint32_t VOL_RES = 256;                  // 256³ volume resolution
    const uint32_t BRICK_SIZE = 64;               // 64³ voxels per brick
    const uint32_t BRICKS_PER_AXIS = VOL_RES / BRICK_SIZE;  // 4 bricks per axis
    const uint32_t TOTAL_BRICKS = BRICKS_PER_AXIS * BRICKS_PER_AXIS * BRICKS_PER_AXIS; // 64 bricks total
    const uint32_t BRICK_OCCUPANCY_UINTS = (TOTAL_BRICKS + 31) / 32;  // 2 uints for 64 bits
    
    // Create 3D density texture (rho)
    VkImage rhoImage = VK_NULL_HANDLE;
    VmaAllocation rhoImageAlloc = VK_NULL_HANDLE;
    VkImageView rhoImageView = VK_NULL_HANDLE;
    
    VkImageCreateInfo rhoImageCI{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    rhoImageCI.imageType = VK_IMAGE_TYPE_3D;
    rhoImageCI.format = VK_FORMAT_R16_SFLOAT;
    rhoImageCI.extent = { VOL_RES, VOL_RES, VOL_RES };
    rhoImageCI.mipLevels = 1;
    rhoImageCI.arrayLayers = 1;
    rhoImageCI.samples = VK_SAMPLE_COUNT_1_BIT;
    rhoImageCI.tiling = VK_IMAGE_TILING_OPTIMAL;
    rhoImageCI.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    rhoImageCI.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    
    VmaAllocationCreateInfo volumeAllocCI{};
    volumeAllocCI.usage = VMA_MEMORY_USAGE_AUTO;
    volumeAllocCI.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    
    VK_CHECK(vmaCreateImage(allocator, &rhoImageCI, &volumeAllocCI, &rhoImage, &rhoImageAlloc, nullptr));
    
    VkImageViewCreateInfo rhoViewCI{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    rhoViewCI.image = rhoImage;
    rhoViewCI.viewType = VK_IMAGE_VIEW_TYPE_3D;
    rhoViewCI.format = VK_FORMAT_R16_SFLOAT;
    rhoViewCI.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    VK_CHECK(vkCreateImageView(device, &rhoViewCI, nullptr, &rhoImageView));
    
    // Create 3D temperature texture (temp)
    VkImage tempImage = VK_NULL_HANDLE;
    VmaAllocation tempImageAlloc = VK_NULL_HANDLE;
    VkImageView tempImageView = VK_NULL_HANDLE;
    
    VkImageCreateInfo tempImageCI = rhoImageCI;  // Same parameters as rho
    VK_CHECK(vmaCreateImage(allocator, &tempImageCI, &volumeAllocCI, &tempImage, &tempImageAlloc, nullptr));
    
    VkImageViewCreateInfo tempViewCI = rhoViewCI;
    tempViewCI.image = tempImage;
    VK_CHECK(vkCreateImageView(device, &tempViewCI, nullptr, &tempImageView));
    
    // Create volume sampler (linear, clamp)
    VkSampler volumeSampler = VK_NULL_HANDLE;
    VkSamplerCreateInfo samplerCI{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    samplerCI.magFilter = VK_FILTER_LINEAR;
    samplerCI.minFilter = VK_FILTER_LINEAR;
    samplerCI.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST; // no mips on 3D volumes
    samplerCI.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerCI.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerCI.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerCI.minLod = 0.0f;
    samplerCI.maxLod = 0.0f; // force LOD 0
    samplerCI.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    VK_CHECK(vkCreateSampler(device, &samplerCI, nullptr, &volumeSampler));
    
    // Create brick occupancy SSBO
    const VkDeviceSize BRICK_OCCUPANCY_BYTES = BRICK_OCCUPANCY_UINTS * sizeof(uint32_t);
    Buffer brickOccupancySSBO = make_ssbo(allocator, BRICK_OCCUPANCY_BYTES);

    // Readback buffer for a single mid Z slice of rho (R16F)
    const uint32_t SLICE_W = VOL_RES, SLICE_H = VOL_RES;
    const VkDeviceSize RHO_SLICE_BYTES = SLICE_W * (VkDeviceSize)SLICE_H * sizeof(uint16_t);
    Buffer rhoSliceReadback = make_ssbo(allocator, RHO_SLICE_BYTES);
    
    // Initialize brick occupancy to zero
    {
        uint32_t* occupancy = reinterpret_cast<uint32_t*>(brickOccupancySSBO.info.pMappedData);
        memset(occupancy, 0, BRICK_OCCUPANCY_BYTES);
        vmaFlushAllocation(allocator, brickOccupancySSBO.alloc, 0, VK_WHOLE_SIZE);
    }
    
    std::printf("[M1] Created volume resources: %dx%dx%d, %d bricks (%d bits), %.1f MB\n", 
               VOL_RES, VOL_RES, VOL_RES, TOTAL_BRICKS, TOTAL_BRICKS,
               (2 * VOL_RES * VOL_RES * VOL_RES * 2 + BRICK_OCCUPANCY_BYTES) / (1024.0f * 1024.0f));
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

    // ---- Milestone 1: Descriptor Set=1 for Volume Rendering ----
    // set=1: b0=rho storage image, b1=temp storage image, b2=brick occupancy SSBO
    VkDescriptorSetLayoutBinding vb0{}, vb1{}, vb2{};
    
    // b0: rho texture (storage image for compute write)
    vb0.binding = 0;
    vb0.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    vb0.descriptorCount = 1;
    vb0.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    
    // b1: temp texture (storage image for compute write)
    vb1.binding = 1;
    vb1.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    vb1.descriptorCount = 1;
    vb1.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    
    // b2: brick occupancy SSBO
    vb2.binding = 2;
    vb2.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    vb2.descriptorCount = 1;
    vb2.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    
    std::array<VkDescriptorSetLayoutBinding, 3> volumeBinds{ vb0, vb1, vb2 };
    VkDescriptorSetLayoutCreateInfo volumeDslCI{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    volumeDslCI.bindingCount = (uint32_t)volumeBinds.size();
    volumeDslCI.pBindings = volumeBinds.data();
    VkDescriptorSetLayout volumeSetLayout;
    VK_CHECK(vkCreateDescriptorSetLayout(device, &volumeDslCI, nullptr, &volumeSetLayout));
    
    // Create volume descriptor pool
    std::array<VkDescriptorPoolSize, 2> volumePoolSizes{};
    volumePoolSizes[0].type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    volumePoolSizes[0].descriptorCount = 2;  // rho + temp
    volumePoolSizes[1].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    volumePoolSizes[1].descriptorCount = 1;  // brick occupancy
    
    VkDescriptorPoolCreateInfo volumeDpCI{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    volumeDpCI.maxSets = 1;
    volumeDpCI.poolSizeCount = (uint32_t)volumePoolSizes.size();
    volumeDpCI.pPoolSizes = volumePoolSizes.data();
    VkDescriptorPool volumeDpool;
    VK_CHECK(vkCreateDescriptorPool(device, &volumeDpCI, nullptr, &volumeDpool));
    
    // Allocate volume descriptor set
    VkDescriptorSetAllocateInfo volumeDsAI{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    volumeDsAI.descriptorPool = volumeDpool;
    volumeDsAI.descriptorSetCount = 1;
    volumeDsAI.pSetLayouts = &volumeSetLayout;
    VkDescriptorSet volumeDset;
    VK_CHECK(vkAllocateDescriptorSets(device, &volumeDsAI, &volumeDset));
    
    // Update volume descriptors
    VkDescriptorImageInfo rhoImageInfo{};
    rhoImageInfo.sampler = VK_NULL_HANDLE;  // Storage images don't use samplers
    rhoImageInfo.imageView = rhoImageView;
    rhoImageInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    
    VkDescriptorImageInfo tempImageInfo{};
    tempImageInfo.sampler = VK_NULL_HANDLE;  // Storage images don't use samplers
    tempImageInfo.imageView = tempImageView;
    tempImageInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    
    VkDescriptorBufferInfo brickInfo{ brickOccupancySSBO.buf, 0, BRICK_OCCUPANCY_BYTES };
    
    std::array<VkWriteDescriptorSet, 3> volumeWrites{};
    volumeWrites[0] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, volumeDset, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &rhoImageInfo, nullptr, nullptr };
    volumeWrites[1] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, volumeDset, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &tempImageInfo, nullptr, nullptr };
    volumeWrites[2] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, volumeDset, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &brickInfo, nullptr };
    vkUpdateDescriptorSets(device, (uint32_t)volumeWrites.size(), volumeWrites.data(), 0, nullptr);

    std::printf("[M1] Created volume descriptor set=1 with rho/temp storage images + brick occupancy\n");
    
    // ---- M2: Create set=2 sampled layout and descriptor set ----
    
    // set=2 sampled layout (for fragment shader)
    VkDescriptorSetLayoutBinding s0{};
    s0.binding = 0;
    s0.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    s0.descriptorCount = 1;
    s0.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    
    VkDescriptorSetLayoutBinding s1 = s0;
    s1.binding = 1;
    
    std::array<VkDescriptorSetLayoutBinding, 2> sampledBinds{ s0, s1 };
    VkDescriptorSetLayoutCreateInfo sampCI{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    sampCI.bindingCount = (uint32_t)sampledBinds.size();
    sampCI.pBindings = sampledBinds.data();
    VkDescriptorSetLayout set2SampledLayout;
    VK_CHECK(vkCreateDescriptorSetLayout(device, &sampCI, nullptr, &set2SampledLayout));
    
    // pool + allocate set=2
    VkDescriptorPoolSize poolSz[1] = {{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 }};
    VkDescriptorPoolCreateInfo dp{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dp.maxSets = 1;
    dp.poolSizeCount = 1;
    dp.pPoolSizes = poolSz;
    VkDescriptorPool sampPool;
    VK_CHECK(vkCreateDescriptorPool(device, &dp, nullptr, &sampPool));
    
    VkDescriptorSetAllocateInfo ai{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = sampPool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &set2SampledLayout;
    VkDescriptorSet set2Sampled;
    VK_CHECK(vkAllocateDescriptorSets(device, &ai, &set2Sampled));
    
    // write descriptors (reuse existing views + sampler)
    VkDescriptorImageInfo rhoS{ volumeSampler, rhoImageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorImageInfo tmpS{ volumeSampler, tempImageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet w[2]{};
    w[0] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set2Sampled, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &rhoS, nullptr, nullptr };
    w[1] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set2Sampled, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &tmpS, nullptr, nullptr };
    vkUpdateDescriptorSets(device, 2, w, 0, nullptr);
    
    std::printf("[M2] Created set=2 sampled descriptor layout and descriptors\n");

    // Pipelines
    auto compBytes = load_spirv("shaders/particles.comp.spv");
    VkShaderModuleCreateInfo smCI{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    smCI.codeSize = compBytes.size()*sizeof(uint32_t); smCI.pCode = compBytes.data();
    VkShaderModule compSM; VK_CHECK(vkCreateShaderModule(device,&smCI,nullptr,&compSM));
    VkPushConstantRange pcCompute{}; pcCompute.offset=0; pcCompute.size=20; pcCompute.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT; // dt, shapeType, radius, restitution, particleSize
    VkPipelineLayoutCreateInfo plCI{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    plCI.setLayoutCount=1; plCI.pSetLayouts=&setLayout; plCI.pushConstantRangeCount=1; plCI.pPushConstantRanges=&pcCompute;
    VkPipelineLayout compLayout; VK_CHECK(vkCreatePipelineLayout(device,&plCI,nullptr,&compLayout));
    VkPipelineShaderStageCreateInfo cs{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    cs.stage = VK_SHADER_STAGE_COMPUTE_BIT; cs.module = compSM; cs.pName = "main";
    VkComputePipelineCreateInfo cpCI{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    cpCI.stage = cs; cpCI.layout = compLayout;
    VkPipeline compPipe; VK_CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cpCI, nullptr, &compPipe));

    // ---- Milestone 1: Create M1 Volume Compute Pipelines ----
    
    // 1) Splat Particles Pipeline (set=0 + set=1, worldToTex matrix push constants)
    auto splatBytes = load_spirv("shaders/splat_particles.comp.spv");
    VkShaderModuleCreateInfo splatSmCI{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    splatSmCI.codeSize = splatBytes.size() * sizeof(uint32_t);
    splatSmCI.pCode = splatBytes.data();
    VkShaderModule splatSM;
    VK_CHECK(vkCreateShaderModule(device, &splatSmCI, nullptr, &splatSM));
    
    // Splat pipeline layout: set=0 (particles) + set=1 (volume) + push constants
    std::array<VkDescriptorSetLayout, 2> splatSetLayouts{ setLayout, volumeSetLayout };
    // sizes rounded up for safety across compilers
    VkPushConstantRange splatPushRange{};
    splatPushRange.offset = 0;
    splatPushRange.size = 84;  // mat4 (64) + 5 scalars (20)
    splatPushRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    
    VkPipelineLayoutCreateInfo splatPlCI{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    splatPlCI.setLayoutCount = (uint32_t)splatSetLayouts.size();
    splatPlCI.pSetLayouts = splatSetLayouts.data();
    splatPlCI.pushConstantRangeCount = 1;
    splatPlCI.pPushConstantRanges = &splatPushRange;
    VkPipelineLayout splatLayout;
    VK_CHECK(vkCreatePipelineLayout(device, &splatPlCI, nullptr, &splatLayout));
    
    VkPipelineShaderStageCreateInfo splatCs{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    splatCs.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    splatCs.module = splatSM;
    splatCs.pName = "main";
    
    VkComputePipelineCreateInfo splatCpCI{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    splatCpCI.stage = splatCs;
    splatCpCI.layout = splatLayout;
    VkPipeline splatPipeline;
    VK_CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &splatCpCI, nullptr, &splatPipeline));
    
    // 2) Blur Pipeline (set=1 only, blur parameters push constants)
    auto blurBytes = load_spirv("shaders/blur_1d.comp.spv");
    VkShaderModuleCreateInfo blurSmCI{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    blurSmCI.codeSize = blurBytes.size() * sizeof(uint32_t);
    blurSmCI.pCode = blurBytes.data();
    VkShaderModule blurSM;
    VK_CHECK(vkCreateShaderModule(device, &blurSmCI, nullptr, &blurSM));
    
    VkPushConstantRange blurPushRange{};
    blurPushRange.offset = 0;
    blurPushRange.size = 16;  // axis,kernel,strength (+pad)
    blurPushRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    
    // BLUR uses set=1, so we need a 2-set layout: [empty, volumeSetLayout]
    // Create empty descriptor set layout for set=0
    VkDescriptorSetLayoutCreateInfo emptyLayoutCI{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    emptyLayoutCI.bindingCount = 0;
    emptyLayoutCI.pBindings = nullptr;
    VkDescriptorSetLayout emptySetLayout;
    VK_CHECK(vkCreateDescriptorSetLayout(device, &emptyLayoutCI, nullptr, &emptySetLayout));
    
    VkDescriptorSetLayout blurSets[] = { emptySetLayout, volumeSetLayout };
    VkPipelineLayoutCreateInfo blurPlCI{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    blurPlCI.setLayoutCount = 2;
    blurPlCI.pSetLayouts = blurSets;
    blurPlCI.pushConstantRangeCount = 1;
    blurPlCI.pPushConstantRanges = &blurPushRange;
    VkPipelineLayout blurLayout;
    VK_CHECK(vkCreatePipelineLayout(device, &blurPlCI, nullptr, &blurLayout));
    
    VkPipelineShaderStageCreateInfo blurCs{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    blurCs.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    blurCs.module = blurSM;
    blurCs.pName = "main";
    
    VkComputePipelineCreateInfo blurCpCI{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    blurCpCI.stage = blurCs;
    blurCpCI.layout = blurLayout;
    VkPipeline blurPipeline;
    VK_CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &blurCpCI, nullptr, &blurPipeline));
    
    // 3) Build Occupancy Pipeline (set=1 only, occupancy parameters push constants)
    auto occupancyBytes = load_spirv("shaders/build_occupancy.comp.spv");
    VkShaderModuleCreateInfo occupancySmCI{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    occupancySmCI.codeSize = occupancyBytes.size() * sizeof(uint32_t);
    occupancySmCI.pCode = occupancyBytes.data();
    VkShaderModule occupancySM;
    VK_CHECK(vkCreateShaderModule(device, &occupancySmCI, nullptr, &occupancySM));
    
    VkPushConstantRange occupancyPushRange{};
    occupancyPushRange.offset = 0;
    occupancyPushRange.size = 48;  // ivec3 + ivec3 + float (+pad)
    occupancyPushRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    
    // OCCUPANCY uses set=1, so we reuse the empty layout: [empty, volumeSetLayout]
    VkDescriptorSetLayout occupancySets[] = { emptySetLayout, volumeSetLayout };
    VkPipelineLayoutCreateInfo occupancyPlCI{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    occupancyPlCI.setLayoutCount = 2;
    occupancyPlCI.pSetLayouts = occupancySets;
    occupancyPlCI.pushConstantRangeCount = 1;
    occupancyPlCI.pPushConstantRanges = &occupancyPushRange;
    VkPipelineLayout occupancyLayout;
    VK_CHECK(vkCreatePipelineLayout(device, &occupancyPlCI, nullptr, &occupancyLayout));
    
    VkPipelineShaderStageCreateInfo occupancyCs{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    occupancyCs.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    occupancyCs.module = occupancySM;
    occupancyCs.pName = "main";
    
    VkComputePipelineCreateInfo occupancyCpCI{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    occupancyCpCI.stage = occupancyCs;
    occupancyCpCI.layout = occupancyLayout;
    VkPipeline occupancyPipeline;
    VK_CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &occupancyCpCI, nullptr, &occupancyPipeline));
    
    std::printf("[M1] Created 3 volume compute pipelines: splat, blur, occupancy\n");

    // Create both vertex and mesh shader pipelines for comparison
    bool useMeshShaders = false; // Toggle for testing (will make dynamic later)
    
    // Check if mesh shaders and robustness2 are available (log)
    uint32_t devExtCount = 0;
    vkEnumerateDeviceExtensionProperties(phys.physical_device, nullptr, &devExtCount, nullptr);
    std::vector<VkExtensionProperties> availableExts(devExtCount);
    vkEnumerateDeviceExtensionProperties(phys.physical_device, nullptr, &devExtCount, availableExts.data());
    bool meshShadersAvailable = false;
    bool robustness2Available = false;
    for(const auto& ext : availableExts) {
        if(strcmp(ext.extensionName, VK_EXT_MESH_SHADER_EXTENSION_NAME) == 0) {
            meshShadersAvailable = true;
        }
        if(strcmp(ext.extensionName, VK_EXT_ROBUSTNESS_2_EXTENSION_NAME) == 0) {
            robustness2Available = true;
        }
    }
    std::cout << "[Extensions] VK_EXT_mesh_shader=" << (meshShadersAvailable?"yes":"no")
              << ", VK_EXT_robustness2=" << (robustness2Available?"yes":"no") << "\n";

    if(meshShadersAvailable) {
        std::cout << "[Milestone 2] Mesh shaders available! Building mesh shader pipeline...\n";
        useMeshShaders = true; // Re-enable mesh shaders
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
        pcMesh.size = sizeof(float) * 16 + sizeof(float) * 2 + sizeof(float); // mat4 mvp + vec2 viewport + float particleSize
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
    
    // ---- M2: Volume Graphics Pipeline ----
    
    // Enable M2 volume rendering with complete layout cycle management
    bool enableVolumeRendering = true;  // Re-enabled with GPT-5 optimizations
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
    
    // 2-set volume pipeline layout - set=0 (brick SSBO), set=1 (samplers)
    VkPushConstantRange pcVol{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, 144 }; // match shader usage exactly
    VkDescriptorSetLayout volSets[] = { volumeSetLayout, set2SampledLayout }; // indices: 0=SSBO, 1=samplers
    VkPipelineLayoutCreateInfo volumeLayoutCI{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    volumeLayoutCI.setLayoutCount = 2;
    volumeLayoutCI.pSetLayouts = volSets;
    volumeLayoutCI.pushConstantRangeCount = 1;
    volumeLayoutCI.pPushConstantRanges = &pcVol;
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
    
    // M2: Volume blend state (premultiplied alpha as per GPT-5)
    VkPipelineColorBlendAttachmentState volumeBlend{};
    volumeBlend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT;
    volumeBlend.blendEnable = VK_TRUE; // Re-enable blending with corrected shader
    // Premultiplied alpha blending: srcColor=ONE, dstColor=ONE_MINUS_SRC_ALPHA
    volumeBlend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    volumeBlend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    volumeBlend.colorBlendOp = VK_BLEND_OP_ADD;
    volumeBlend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    volumeBlend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    volumeBlend.alphaBlendOp = VK_BLEND_OP_ADD;
    VkPipelineColorBlendStateCreateInfo volumeCB{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    volumeCB.attachmentCount = 1; volumeCB.pAttachments = &volumeBlend;
    
    // Volume pipeline depth state: DISABLE depth test for overlay rendering
    VkPipelineDepthStencilStateCreateInfo volumeDS{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    volumeDS.depthTestEnable = VK_FALSE;        // Disable depth test - overlay should always pass
    volumeDS.depthWriteEnable = VK_FALSE;       // Don't write depth
    volumeDS.stencilTestEnable = VK_FALSE;      // No stencil test needed
    volumeDS.depthCompareOp = VK_COMPARE_OP_ALWAYS; // Not used when test disabled
    
    // Volume pipeline (no vertex input - fullscreen triangle)
    VkGraphicsPipelineCreateInfo volumePipeCI{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    volumePipeCI.stageCount = 2;
    volumePipeCI.pStages = volumeStages;
    volumePipeCI.pVertexInputState = &vi;
    volumePipeCI.pInputAssemblyState = &ia;
    volumePipeCI.pViewportState = &vp;
    volumePipeCI.pRasterizationState = &rs;
    volumePipeCI.pMultisampleState = &ms;
    volumePipeCI.pDepthStencilState = &volumeDS;  // ADD MISSING DEPTH STATE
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

    // Generate sphere wireframe (latitude/longitude grid for better sphere appearance)
    const int latSegments = 16;   // Number of latitude lines
    const int lonSegments = 24;   // Number of longitude lines
    
    // Generate vertices for latitude/longitude grid
    for (int lat = 0; lat <= latSegments; lat++) {
        float theta = M_PI * lat / latSegments; // 0 to PI
        float sinTheta = sin(theta);
        float cosTheta = cos(theta);
        
        for (int lon = 0; lon <= lonSegments; lon++) {
            float phi = 2.0f * M_PI * lon / lonSegments; // 0 to 2PI
            float sinPhi = sin(phi);
            float cosPhi = cos(phi);
            
            float x = sinTheta * cosPhi;
            float y = cosTheta;
            float z = sinTheta * sinPhi;
            
            sphereVertices.insert(sphereVertices.end(), {x, y, z});
        }
    }
    
    // Generate line indices for latitude lines
    for (int lat = 0; lat <= latSegments; lat++) {
        for (int lon = 0; lon < lonSegments; lon++) {
            uint16_t current = lat * (lonSegments + 1) + lon;
            uint16_t next = lat * (lonSegments + 1) + (lon + 1);
            sphereIndices.push_back(current);
            sphereIndices.push_back(next);
        }
    }
    
    // Generate line indices for longitude lines  
    for (int lon = 0; lon <= lonSegments; lon++) {
        for (int lat = 0; lat < latSegments; lat++) {
            uint16_t current = lat * (lonSegments + 1) + lon;
            uint16_t next = (lat + 1) * (lonSegments + 1) + lon;
            sphereIndices.push_back(current);
            sphereIndices.push_back(next);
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
    
    // ImGui removed - was causing white screen

    auto t0 = std::chrono::steady_clock::now();
    
    // FPS counter for Milestone 2 performance comparison
    auto lastFPSTime = std::chrono::high_resolution_clock::now();
    int frameCount = 0;
    float currentFPS = 0.0f;

    // Camera state - using global variables defined above
    
    // Simulation parameters - now UI-controlled
    static int currentShape = 0;        // Use sphere for simplicity
    static float shapeRadius = 4.0f;    // Reasonable sphere size
    static float particleSize = 1.0f;   // Increased default size for new smaller particles
    static float restitution = 0.9f;    // Good bounce factor
    // Use the dynamic PARTICLE_COUNT variable instead of static
    static float maxSpeed = 2.5f;       // Maximum particle speed
    
    // Connect global pointers for keyboard controls
    g_shapeType = (uint32_t*)&currentShape;
    g_shapeParams = &shapeRadius;
    g_particleSize = &particleSize;
    g_restitution = &restitution;
    g_particleCount = &PARTICLE_COUNT;
    
    while(!glfwWindowShouldClose(win)){
        glfwPollEvents();
        // Per-frame delta time for input-based movement
        static auto lastFrame = std::chrono::high_resolution_clock::now();
        auto now = std::chrono::high_resolution_clock::now();
        float frameDt = std::chrono::duration<float>(now - lastFrame).count();
        lastFrame = now;
        // Free-fly WASD/EQ controls
        if (g_freeFly) {
            float speed = (glfwGetKey(win, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS || glfwGetKey(win, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS) ? 10.0f : 3.0f;
            float step = speed * frameDt;
            // Build basis from yaw/pitch
            glm::vec3 forward{
                std::sin(g_camYaw) * std::cos(g_camPitch),
                std::sin(g_camPitch),
                std::cos(g_camYaw) * std::cos(g_camPitch)
            };
            glm::vec3 right{ std::cos(g_camYaw), 0.0f, -std::sin(g_camYaw) };
            glm::vec3 up{ 0.0f, 1.0f, 0.0f };
            if (glfwGetKey(win, GLFW_KEY_UP) == GLFW_PRESS)    g_camPos += forward * step;
            if (glfwGetKey(win, GLFW_KEY_DOWN) == GLFW_PRESS)  g_camPos -= forward * step;
            if (glfwGetKey(win, GLFW_KEY_LEFT) == GLFW_PRESS)  g_camPos -= right * step;
            if (glfwGetKey(win, GLFW_KEY_RIGHT) == GLFW_PRESS) g_camPos += right * step;
            if (glfwGetKey(win, GLFW_KEY_PAGE_UP) == GLFW_PRESS)   g_camPos += up * step;
            if (glfwGetKey(win, GLFW_KEY_PAGE_DOWN) == GLFW_PRESS) g_camPos -= up * step;
        }
        
        // Simple UI: Print current values periodically
        static auto lastUIUpdate = std::chrono::steady_clock::now();
        auto nowUI = std::chrono::steady_clock::now();
        if (std::chrono::duration<float>(nowUI - lastUIUpdate).count() > 2.0f) {
            system("cls"); // Clear screen on Windows (use "clear" on Linux)
            std::printf("╔══════════════════════════════════════════════════════════╗\n");
            std::printf("║                    PLASMA PARTICLE SYSTEM                ║\n");
            std::printf("╠══════════════════════════════════════════════════════════╣\n");
            std::printf("║ PERFORMANCE                                              ║\n");
            std::printf("║   FPS: %.1f                                             ║\n", currentFPS);
            std::printf("║   Particles: %u / %u max                              ║\n", PARTICLE_COUNT, MAX_PARTICLES);
            std::printf("║                                                          ║\n");
            std::printf("║ PHYSICS                                                  ║\n");
            std::printf("║   Shape: %s (radius: %.1f)                             ║\n", 
                       currentShape == 0 ? "Sphere" : (currentShape == 1 ? "Torus" : "Cube"), 
                       shapeRadius);
            std::printf("║   Particle Size: %.1f                                   ║\n", particleSize);
            std::printf("║   Restitution: %.1f                                     ║\n", restitution);
            std::printf("║                                                          ║\n");
            std::printf("║ CAMERA                                                   ║\n");
            std::printf("║   Distance: %.1f  Yaw: %.2f  Pitch: %.2f               ║\n", g_camDist, g_camYaw, g_camPitch);
            std::printf("║   Target: (%.1f, %.1f, %.1f)                          ║\n", g_camTarget.x, g_camTarget.y, g_camTarget.z);
            std::printf("║                                                          ║\n");
            std::printf("║ CONTROLS                                                 ║\n");
            std::printf("║   Mouse: RMB=Orbit | MMB=Pan | Wheel=Zoom              ║\n");
            std::printf("║   Keyboard: 1/2/3=Shape | +/-=Size | Q/A=Particle      ║\n");
            std::printf("║             W/S=Bounce | E/D=Count | R=Reset | ESC=Exit ║\n");
            std::printf("╚══════════════════════════════════════════════════════════╝\n");
            lastUIUpdate = nowUI;
        }
        
        // Simple automatic camera rotation for now (TODO: add mouse controls)
        auto currentTime = std::chrono::steady_clock::now();
        float time = std::chrono::duration<float>(currentTime - t0).count();
        g_camYaw = time * 0.3f;  // Slow rotation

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

        // Debug: read back mid-slice of rho copied last frame and print a simple sum
        {
            // Ensure visibility of GPU writes to host
            vmaInvalidateAllocation(allocator, rhoSliceReadback.alloc, 0, VK_WHOLE_SIZE);
            const uint16_t* data = reinterpret_cast<const uint16_t*>(rhoSliceReadback.info.pMappedData);
            const size_t N = size_t(SLICE_W) * size_t(SLICE_H);
            double sum = 0.0; float vmax = 0.0f;
            for (size_t i = 0; i < N; ++i) {
                float v = half_to_float(data[i]);
                sum += (double)v;
                if (v > vmax) vmax = v;
            }
            static int dbgFrame = 0; dbgFrame++;
            if ((dbgFrame % 60) == 0) {
                std::printf("[VolDebug] rho mid-slice sum=%.3e, max=%.4f\n", sum, vmax);
            }
        }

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
        struct { 
            float dt;
            uint32_t shapeType;
            float shapeRadius; 
            float restitution;
            float particleSize;
        } PCc{ dt, (uint32_t)currentShape, shapeRadius, restitution, particleSize };
        vkCmdPushConstants(cmd, compLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PCc), &PCc);
        uint32_t groups = (PARTICLE_COUNT + 256 - 1)/256;
        static bool loggedOnceCompute = false;
        if (!loggedOnceCompute) {
            std::printf("[Compute] Dispatching %u groups, dt=%f\n", groups, dt);
            loggedOnceCompute = true;
        }
        vkCmdDispatch(cmd, groups, 1, 1);

        // SSBO write -> render stage read (compute->vertex/mesh/fragment)
        VkMemoryBarrier2 mem{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        mem.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mem.srcAccessMask= VK_ACCESS_2_SHADER_WRITE_BIT;
        mem.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_MESH_SHADER_BIT_EXT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        mem.dstAccessMask= VK_ACCESS_2_SHADER_READ_BIT;
        VkDependencyInfo depC{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        depC.memoryBarrierCount=1; depC.pMemoryBarriers=&mem;
        vkCmdPipelineBarrier2(cmd,&depC);

        // ---- Milestone 1: Volume Compute Dispatches ----

        // Transition volume images for compute writes
        static bool firstVolumeUse = true;
        if (firstVolumeUse) {
            VkImageMemoryBarrier2 initBarrier{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
            initBarrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
            initBarrier.srcAccessMask = 0;
            initBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            initBarrier.dstAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
            initBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            initBarrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            initBarrier.image = rhoImage;
            initBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            
            VkImageMemoryBarrier2 initBarrier2 = initBarrier;
            initBarrier2.image = tempImage;
            
            std::array<VkImageMemoryBarrier2, 2> initBarriers{ initBarrier, initBarrier2 };
            VkDependencyInfo initDep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
            initDep.imageMemoryBarrierCount = (uint32_t)initBarriers.size();
            initDep.pImageMemoryBarriers = initBarriers.data();
            vkCmdPipelineBarrier2(cmd, &initDep);
            
            // Clear volumes to zero
            VkClearColorValue clearValue = { {0.0f, 0.0f, 0.0f, 0.0f} };
            VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vkCmdClearColorImage(cmd, rhoImage, VK_IMAGE_LAYOUT_GENERAL, &clearValue, 1, &range);
            vkCmdClearColorImage(cmd, tempImage, VK_IMAGE_LAYOUT_GENERAL, &clearValue, 1, &range);
            
            firstVolumeUse = false;
        } else {
            // Per-frame: transition sampled images back to GENERAL for compute writes
            VkImageMemoryBarrier2 toGeneral[2]{};
            for (int i = 0; i < 2; ++i) {
                toGeneral[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                toGeneral[i].srcStageMask  = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                toGeneral[i].srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
                toGeneral[i].dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                toGeneral[i].dstAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
                toGeneral[i].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                toGeneral[i].newLayout = VK_IMAGE_LAYOUT_GENERAL;
                toGeneral[i].image = (i == 0) ? rhoImage : tempImage;
                toGeneral[i].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            }
            VkDependencyInfo depVolToGeneral{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
            depVolToGeneral.imageMemoryBarrierCount = 2;
            depVolToGeneral.pImageMemoryBarriers = toGeneral;
            vkCmdPipelineBarrier2(cmd, &depVolToGeneral);
        }
        
        // Calculate worldToTex matrix (transform sphere AABB [-shapeRadius,+shapeRadius]³ to [0,1]³)
        float texScale = 1.0f / (2.0f * shapeRadius);
        float texOffset = 0.5f;
        glm::mat4 worldToTex = glm::mat4(1.0f);
        worldToTex = glm::scale(worldToTex, glm::vec3(texScale));
        worldToTex = glm::translate(worldToTex, glm::vec3(texOffset / texScale));
        
        // 1) Splat Particles: particles → density/temperature volume
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, splatPipeline);
        std::array<VkDescriptorSet, 2> splatDescSets{ dset, volumeDset };
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, splatLayout, 0, 
                               (uint32_t)splatDescSets.size(), splatDescSets.data(), 0, nullptr);
        
        struct SplatPC {
            glm::mat4 worldToTex;
            float temp0;
            float tempPow;
            float splatRadius;
            uint32_t particleCount;
            float massNorm;
        } splatPc{ worldToTex, 5000.0f, -0.75f, 2.0f, PARTICLE_COUNT, 10.0f / float(PARTICLE_COUNT) };
        
        vkCmdPushConstants(cmd, splatLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(splatPc), &splatPc);
        uint32_t splatGroups = (PARTICLE_COUNT + 128 - 1) / 128;
        vkCmdDispatch(cmd, splatGroups, 1, 1);
        
        // Barrier: splat writes → blur reads (image storage → image storage)
        VkImageMemoryBarrier2 volBarrier1{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
        volBarrier1.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        volBarrier1.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
        volBarrier1.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        volBarrier1.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
        volBarrier1.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        volBarrier1.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        volBarrier1.image = rhoImage;
        volBarrier1.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        
        VkImageMemoryBarrier2 volBarrier2 = volBarrier1;
        volBarrier2.image = tempImage;
        
        VkDependencyInfo depVol1{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        std::array<VkImageMemoryBarrier2, 2> volBarriers1{ volBarrier1, volBarrier2 };
        depVol1.imageMemoryBarrierCount = (uint32_t)volBarriers1.size();
        depVol1.pImageMemoryBarriers = volBarriers1.data();
        vkCmdPipelineBarrier2(cmd, &depVol1);
        
        // 2) Blur passes: 3-pass separable blur (X, Y, Z)
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, blurPipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, blurLayout, 1, 1, &volumeDset, 0, nullptr);
        
        // Note: For proper blur, we'd need ping-pong textures. For now, apply blur in-place (simpler but less correct)
        for (int axis = 0; axis < 3; axis++) {
            struct BlurPC {
                int axis;
                int kernelSize;
                float strength;
                int _pad;  // 16-byte alignment
            } blurPc{ axis, 3, 0.5f, 0 };
            
            vkCmdPushConstants(cmd, blurLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(blurPc), &blurPc);
            uint32_t blurGroups = (VOL_RES + 8 - 1) / 8;  // 8x8x8 workgroup size
            vkCmdDispatch(cmd, blurGroups, blurGroups, blurGroups);
            
            // Barrier between blur passes
            if (axis < 2) {
                vkCmdPipelineBarrier2(cmd, &depVol1);
            }
        }
        
        // 3) Build occupancy: analyze volume → brick occupancy
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, occupancyPipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, occupancyLayout, 1, 1, &volumeDset, 0, nullptr);
        
        struct OccupancyPC {
            glm::ivec3 volumeSize; int _pad0;   // 16
            glm::ivec3 brickSize; float threshold; // next 16 + 16 (packed with pad)
        } occupancyPc{ {VOL_RES, VOL_RES, VOL_RES}, 0, {BRICK_SIZE, BRICK_SIZE, BRICK_SIZE}, 0.01f };
        
        vkCmdPushConstants(cmd, occupancyLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(occupancyPc), &occupancyPc);
        // Dispatch one workgroup per brick: 4x4x4 workgroups for 4³ bricks
        vkCmdDispatch(cmd, BRICKS_PER_AXIS, BRICKS_PER_AXIS, BRICKS_PER_AXIS);

        // Barrier: brick occupancy SSBO (compute write) → fragment read
        {
            VkBufferMemoryBarrier2 ssboBarrier{ VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2 };
            ssboBarrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            ssboBarrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
            ssboBarrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            ssboBarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
            ssboBarrier.buffer = brickOccupancySSBO.buf;
            ssboBarrier.offset = 0;
            ssboBarrier.size = VK_WHOLE_SIZE;
            VkDependencyInfo depSSBO{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
            depSSBO.bufferMemoryBarrierCount = 1;
            depSSBO.pBufferMemoryBarriers = &ssboBarrier;
            vkCmdPipelineBarrier2(cmd, &depSSBO);
        }
        
        // One-off debug: copy mid-Z slice of rho to a host-visible buffer (for CPU sum)
        {
            VkImageMemoryBarrier2 imgToXfer{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
            imgToXfer.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            imgToXfer.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
            imgToXfer.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            imgToXfer.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
            imgToXfer.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
            imgToXfer.newLayout = VK_IMAGE_LAYOUT_GENERAL; // no change, just a dependency
            imgToXfer.image = rhoImage;
            imgToXfer.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
            dep.imageMemoryBarrierCount = 1; dep.pImageMemoryBarriers = &imgToXfer;
            vkCmdPipelineBarrier2(cmd, &dep);

            VkBufferImageCopy reg{};
            reg.bufferOffset = 0;
            reg.bufferRowLength = 0;      // tightly packed
            reg.bufferImageHeight = 0;    // tightly packed
            reg.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            reg.imageSubresource.mipLevel = 0;
            reg.imageSubresource.baseArrayLayer = 0;
            reg.imageSubresource.layerCount = 1;
            reg.imageOffset = { 0, 0, int32_t(VOL_RES/2) };
            reg.imageExtent = { SLICE_W, SLICE_H, 1 };
            vkCmdCopyImageToBuffer(cmd, rhoImage, VK_IMAGE_LAYOUT_GENERAL, rhoSliceReadback.buf, 1, &reg);
        }

        // M2: Barrier compute → fragment with layout transitions
        VkImageMemoryBarrier2 imgs[2]{};
        for(int i = 0; i < 2; i++) {
            imgs[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            // Account for both compute writes and the debug transfer read we issued
            imgs[i].srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            imgs[i].srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
            imgs[i].dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            imgs[i].dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            imgs[i].oldLayout = VK_IMAGE_LAYOUT_GENERAL;
            imgs[i].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            imgs[i].image = (i == 0) ? rhoImage : tempImage;
            imgs[i].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        }
        VkDependencyInfo depVolFinal{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        depVolFinal.imageMemoryBarrierCount = 2;
        depVolFinal.pImageMemoryBarriers = imgs;
        vkCmdPipelineBarrier2(cmd, &depVolFinal);
        
        static bool loggedOnceVolume = false;
        if (!loggedOnceVolume) {
            std::printf("[M1] Volume compute: %d particle groups → %dx%dx%d volume → %dx%dx%d bricks\n", 
                       splatGroups, VOL_RES, VOL_RES, VOL_RES, BRICKS_PER_AXIS, BRICKS_PER_AXIS, BRICKS_PER_AXIS);
            loggedOnceVolume = true;
        }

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


         // Use mesh shader pipeline if available
        if(useMeshShaders && meshPipe != VK_NULL_HANDLE) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, meshPipe);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, meshLayout, 0, 1, &dset, 0, nullptr);

            // Push MVP matrix, viewport, and particle size for mesh shader
            struct {
                float mvp[16]; // Proper MVP matrix with projection
                float viewport[2];
                float particleSize; // Particle size multiplier
            } meshPC;

            // Compute camera position from yaw/pitch/distance using global variables
            glm::vec3 camPos;
            camPos.x = g_camDist * cos(g_camPitch) * sin(g_camYaw);
            camPos.y = g_camDist * sin(g_camPitch);
            camPos.z = g_camDist * cos(g_camPitch) * cos(g_camYaw);
            camPos += g_camTarget;
            
            // Create view and projection matrices using GLM
            float aspect = (float)extent.width / (float)extent.height;
            glm::mat4 view = glm::lookAt(camPos, g_camTarget, glm::vec3(0.0f, 1.0f, 0.0f));
            glm::mat4 proj = glm::perspective(glm::radians(60.0f), aspect, 0.1f, 100.0f);
            
            // Combine into view-projection matrix
            glm::mat4 viewProj = proj * view;
            
            // Copy to push constant (GLM is column-major, matches Vulkan)
            memcpy(meshPC.mvp, &viewProj[0][0], sizeof(float) * 16);

            meshPC.viewport[0] = (float)extent.width;
            meshPC.viewport[1] = (float)extent.height;
            meshPC.particleSize = particleSize;

            // Render sphere wireframe boundary
            {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wirePipe);
                
                // Set dynamic viewport/scissor (GPT-5 recommendation to fix artifacts)
                VkViewport viewport{};
                viewport.x = 0.0f;
                viewport.y = 0.0f;
                viewport.width = (float)extent.width;
                viewport.height = (float)extent.height;
                viewport.minDepth = 0.0f;
                viewport.maxDepth = 1.0f;
                vkCmdSetViewport(cmd, 0, 1, &viewport);
                
                VkRect2D scissor{};
                scissor.offset = {0, 0};
                scissor.extent = extent;
                vkCmdSetScissor(cmd, 0, 1, &scissor);
                
                struct {
                    float mvp[16];
                    uint32_t shapeType;
                    float shapeParams[4];
                } wirePC;
                
                // Copy MVP matrix and set shape parameters
                memcpy(wirePC.mvp, meshPC.mvp, sizeof(float) * 16);
                wirePC.shapeType = currentShape;
                wirePC.shapeParams[0] = shapeRadius;
                wirePC.shapeParams[1] = 0.0f;
                wirePC.shapeParams[2] = 0.0f;
                wirePC.shapeParams[3] = 0.0f;
                
                vkCmdPushConstants(cmd, wireLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(wirePC), &wirePC);
                
                // Select appropriate wireframe based on shape
                VkBuffer currentVBO;
                VkBuffer currentIBO;
                uint32_t indexCount;
                
                if (currentShape == 0) {
                    currentVBO = sphereVBO;
                    currentIBO = sphereIBO;
                    indexCount = sphereIndices.size();
                } else if (currentShape == 1) {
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
            
            // Reset dynamic viewport/scissor for particle rendering
            VkViewport particleViewport{};
            particleViewport.x = 0.0f;
            particleViewport.y = 0.0f;
            particleViewport.width = (float)extent.width;
            particleViewport.height = (float)extent.height;
            particleViewport.minDepth = 0.0f;
            particleViewport.maxDepth = 1.0f;
            vkCmdSetViewport(cmd, 0, 1, &particleViewport);
            
            VkRect2D particleScissor{};
            particleScissor.offset = {0, 0};
            particleScissor.extent = extent;
            vkCmdSetScissor(cmd, 0, 1, &particleScissor);
            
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

        }
        
    // M2: Render volume effects as overlay (AFTER particles for visibility)
        if(enableVolumeRendering && volumePipe != VK_NULL_HANDLE && volumeLayout != VK_NULL_HANDLE) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, volumePipe);
            
            // Bind both sets - set=0 (SSBO) and set=1 (samplers)  
            VkDescriptorSet volSetsBind[] = { volumeDset, set2Sampled };
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, volumeLayout, 0, 2, volSetsBind, 0, nullptr);
            
            // M2 push constants structure
            struct VolumePC {
                glm::mat4 invViewProj;         // reconstruct ray from NDC
                glm::vec3 camPos; float _pad0;
                glm::vec3 volMin; float _pad1; // world AABB
                glm::vec3 volMax; float stepBase;
                float kappa; float exposure; int maxSteps; int brickRes;
                float densityBoost; float targetLuminance; float _pad2; int debugMode; // densityBoost + runtime mode
            } pc;
            
            // Compute camera based on mode (free-fly vs orbit)
            glm::vec3 camPos;
            glm::mat4 view;
            if (g_freeFly) {
                glm::vec3 fwd{ std::sin(g_camYaw) * std::cos(g_camPitch),
                               std::sin(g_camPitch),
                               std::cos(g_camYaw) * std::cos(g_camPitch) };
                camPos = g_camPos;
                view = glm::lookAt(camPos, camPos + fwd, glm::vec3(0.0f, 1.0f, 0.0f));
            } else {
                camPos.x = g_camDist * std::cos(g_camPitch) * std::sin(g_camYaw);
                camPos.y = g_camDist * std::sin(g_camPitch);
                camPos.z = g_camDist * std::cos(g_camPitch) * std::cos(g_camYaw);
                view = glm::lookAt(camPos, g_camTarget, glm::vec3(0.0f, 1.0f, 0.0f));
            }
            
            // Calculate proper projection matrix
            glm::mat4 proj = glm::perspective(glm::radians(45.0f), float(extent.width)/float(extent.height), 0.1f, 100.0f);
            glm::mat4 viewProj = proj * view;
            
            pc.invViewProj = glm::inverse(viewProj);
            pc.camPos = camPos;
            pc._pad0 = 0.0f;
            
            // Volume world bounds: align with compute's worldToTex (centered, radius = shapeRadius)
            float volRadius = shapeRadius;
            pc.volMin = glm::vec3(-volRadius);
            pc._pad1 = 0.0f;
            pc.volMax = glm::vec3(volRadius);
            
            // Performance and rendering parameters - BOOSTED for visibility
            glm::vec3 volSize = pc.volMax - pc.volMin;
            pc.stepBase = length(volSize) / 256.0f * 0.5f; // Smaller steps for more detail
            pc.kappa = 0.1f;      // REDUCED extinction for more glow
            pc.exposure = 50.0f;  // EXTREME exposure boost for visibility
            pc.maxSteps = 128;    // More steps for quality
            pc.brickRes = 4;      // 4x4x4 bricks

            // Density boost to scale rho for visibility (runtime adjustable with [ and ])
            pc.densityBoost = g_densityBoost;  
            pc.targetLuminance = 0.2f;  // reserved
            pc._pad2 = 0.0f;
            pc.debugMode = g_volumeMode;
            
            // Restrict rendering to the screen-space AABB of the volume for performance
            glm::vec3 bmin = pc.volMin;
            glm::vec3 bmax = pc.volMax;
            glm::vec3 corners[8] = {
                {bmin.x,bmin.y,bmin.z}, {bmax.x,bmin.y,bmin.z}, {bmin.x,bmax.y,bmin.z}, {bmax.x,bmax.y,bmin.z},
                {bmin.x,bmin.y,bmax.z}, {bmax.x,bmin.y,bmax.z}, {bmin.x,bmax.y,bmax.z}, {bmax.x,bmax.y,bmax.z}
            };
            float minX = float(extent.width), minY = float(extent.height), maxX = 0.0f, maxY = 0.0f;
            for (int i = 0; i < 8; ++i) {
                glm::vec4 clip = viewProj * glm::vec4(corners[i], 1.0f);
                if (clip.w <= 1e-4f) continue; // behind camera, skip
                glm::vec3 ndc = glm::vec3(clip) / clip.w;
                float sx = (ndc.x * 0.5f + 0.5f) * extent.width;
                float sy = (ndc.y * 0.5f + 0.5f) * extent.height;
                minX = std::min(minX, sx); maxX = std::max(maxX, sx);
                minY = std::min(minY, sy); maxY = std::max(maxY, sy);
            }
            // Clamp and build scissor
            int ix = int(std::max(0.0f, std::min(minX, float(extent.width))));
            int iy = int(std::max(0.0f, std::min(minY, float(extent.height))));
            int ax = int(std::max(0.0f, std::min(maxX, float(extent.width))));
            int ay = int(std::max(0.0f, std::min(maxY, float(extent.height))));
            VkRect2D scissor{};
            scissor.offset = { ix, iy };
            scissor.extent = { uint32_t(std::max(0, ax - ix)), uint32_t(std::max(0, ay - iy)) };
            if (scissor.extent.width == 0 || scissor.extent.height == 0) {
                // Nothing visible; skip draw but keep states consistent
            } else {
                vkCmdSetScissor(cmd, 0, 1, &scissor);
            }

            vkCmdPushConstants(cmd, volumeLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
            vkCmdDraw(cmd, 3, 1, 0, 0); // Draw fullscreen triangle
            // Restore full scissor for subsequent draws
            VkRect2D full{}; full.offset = {0,0}; full.extent = { extent.width, extent.height };
            vkCmdSetScissor(cmd, 0, 1, &full);
        } // End M2 volume rendering as overlay
        
        // ImGui rendering disabled
        // ImGui::Render();
        // ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);

        vkCmdEndRendering(cmd);

        // M2: Transition images back to GENERAL layout for next frame's compute
        VkImageMemoryBarrier2 backToGeneral[2]{};
        for(int i = 0; i < 2; i++) {
            backToGeneral[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            backToGeneral[i].srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            backToGeneral[i].srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            backToGeneral[i].dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            backToGeneral[i].dstAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
            backToGeneral[i].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            backToGeneral[i].newLayout = VK_IMAGE_LAYOUT_GENERAL;
            backToGeneral[i].image = (i == 0) ? rhoImage : tempImage;
            backToGeneral[i].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        }
        VkDependencyInfo depBackToGeneral{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        depBackToGeneral.imageMemoryBarrierCount = 2;
        depBackToGeneral.pImageMemoryBarriers = backToGeneral;
        vkCmdPipelineBarrier2(cmd, &depBackToGeneral);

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
        auto fpsTime = std::chrono::high_resolution_clock::now();
        float deltaTime = std::chrono::duration<float>(fpsTime - lastFPSTime).count();
        if(deltaTime >= 1.0f) { // Update every second
            currentFPS = frameCount / deltaTime;
            const char* pipelineType = (useMeshShaders && meshPipe != VK_NULL_HANDLE) ? "Mesh Shaders" : "Instanced";
            static const char* kModeNames[5] = {"INTERSECT","SLICE","UV","PROC","VOLUME"};
            int modeIndex = g_volumeMode;
            if (modeIndex < 0) modeIndex = 0; else if (modeIndex > 4) modeIndex = 4;
            const char* modeName = kModeNames[modeIndex];
            std::cout << "[Milestone 2] FPS: " << currentFPS 
                      << " | Pipeline: " << pipelineType 
                      << " | Particles: " << PARTICLE_COUNT
                      << " | VolMode: " << modeName
                      << " | densityBoost: " << g_densityBoost
                      << " | kappa: " << 0.1f
                      << " | exposure: " << 50.0f
                      << std::endl;
            // Update window title with concise status
            char title[256];
            std::snprintf(title, sizeof(title), "plasma_vk - %.0f FPS | %s | Mode:%s | boost:%.0f",
                          currentFPS, pipelineType, modeName, g_densityBoost);
            glfwSetWindowTitle(win, title);
            frameCount = 0;
            lastFPSTime = fpsTime;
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
    if(rhoImageView != VK_NULL_HANDLE) vkDestroyImageView(device, rhoImageView, nullptr);
    if(tempImageView != VK_NULL_HANDLE) vkDestroyImageView(device, tempImageView, nullptr);
    if(volumeSampler != VK_NULL_HANDLE) vkDestroySampler(device, volumeSampler, nullptr);
    if(rhoImage != VK_NULL_HANDLE) vmaDestroyImage(allocator, rhoImage, rhoImageAlloc);
    if(tempImage != VK_NULL_HANDLE) vmaDestroyImage(allocator, tempImage, tempImageAlloc);
    destroy_buffer(allocator, brickOccupancySSBO);
    
    destroy_buffer(allocator, posSSBO);
    destroy_buffer(allocator, velSSBO);
    destroy_buffer(allocator, rhoSliceReadback);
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
