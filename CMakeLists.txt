cmake_minimum_required(VERSION 3.25)
project(plasma_vk LANGUAGES C CXX)

message(STATUS "CMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")
message(STATUS "VCPKG_TARGET_TRIPLET=${VCPKG_TARGET_TRIPLET}")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---- Dependencies (via vcpkg toolchain) ----
find_package(Vulkan REQUIRED)                    # Vulkan loader + SDK
find_package(glfw3 CONFIG REQUIRED)              # target: glfw
find_package(glm CONFIG REQUIRED)                # target: glm::glm
find_package(imgui CONFIG REQUIRED)              # target: imgui::imgui
find_package(volk CONFIG REQUIRED)               # headers target: volk::volk_headers
find_package(vk-bootstrap CONFIG REQUIRED)       # target: vk-bootstrap::vk-bootstrap
find_package(VulkanMemoryAllocator CONFIG REQUIRED) # target: GPUOpen::VulkanMemoryAllocator

# Optional (only link if you actually use them at runtime)
find_package(unofficial-shaderc CONFIG)
find_package(SPIRV-Tools-opt CONFIG)

# ---- Executable ----
add_executable(plasma_vk
        src/main.cpp
        src/main.h
        src/volk_impl.cpp     # defines VOLK_IMPLEMENTATION (and only here)
        src/vma_impl.cpp      # defines VMA_IMPLEMENTATION (and only here)
)

# Win32 + safer Windows headers
target_compile_definitions(plasma_vk PRIVATE
        VK_USE_PLATFORM_WIN32_KHR
        NOMINMAX
)

# Include Vulkan SDK headers (for FindVulkan)
target_include_directories(plasma_vk PRIVATE ${Vulkan_INCLUDE_DIRS})

# ---- Linking ----
target_link_libraries(plasma_vk PRIVATE
        Vulkan::Vulkan                  # vulkan-1.lib
        glfw                            # GLFW from vcpkg
        glm::glm
        imgui::imgui
        vk-bootstrap::vk-bootstrap
        volk::volk_headers             # header interface; implementation is our volk_impl.cpp
        GPUOpen::VulkanMemoryAllocator  # VMA header-only target
)

# Link shaderc / SPIRV-Tools only if found (keep build light if unused)
if (TARGET unofficial::shaderc::shaderc)
    target_link_libraries(plasma_vk PRIVATE unofficial::shaderc::shaderc)
endif()
if (TARGET SPIRV-Tools-opt)
    target_link_libraries(plasma_vk PRIVATE SPIRV-Tools-opt)
endif()

# Nice warnings
if (MSVC)
    target_compile_options(plasma_vk PRIVATE /W4 /permissive-)
else()
    target_compile_options(plasma_vk PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Copy shaders to build directory
add_custom_command(TARGET plasma_vk POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
    ${CMAKE_SOURCE_DIR}/shaders
    $<TARGET_FILE_DIR:plasma_vk>/shaders
    COMMENT "Copying shaders to build directory"
)

# Helpful status
get_target_property(_vma_inc GPUOpen::VulkanMemoryAllocator INTERFACE_INCLUDE_DIRECTORIES)
message(STATUS "VMA include dirs: ${_vma_inc}")