cmake_minimum_required(VERSION 3.25)
project(plasma_vk LANGUAGES C CXX)

message(STATUS "CMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")
message(STATUS "VCPKG_TARGET_TRIPLET=${VCPKG_TARGET_TRIPLET}")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---- Dependencies (via vcpkg toolchain) ----
# Ask CMake for Vulkan and the glslc tool if available.
# Vulkan::glslc is provided by FindVulkan when glslc is found.
# (CMake docs: FindVulkan - Vulkan::glslc imported target)
find_package(Vulkan REQUIRED COMPONENTS glslc)                # Vulkan loader + SDK (+ glslc if present)
find_package(glfw3 CONFIG REQUIRED)                           # target: glfw
find_package(glm CONFIG REQUIRED)                             # target: glm::glm
find_package(imgui CONFIG REQUIRED)                           # target: imgui::imgui
find_package(volk CONFIG REQUIRED)                            # headers target: volk::volk_headers
find_package(vk-bootstrap CONFIG REQUIRED)                    # target: vk-bootstrap::vk-bootstrap
find_package(VulkanMemoryAllocator CONFIG REQUIRED)           # target: GPUOpen::VulkanMemoryAllocator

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

# ------------------------------------------------------------------------------
# Shader build pipeline
# ------------------------------------------------------------------------------

set(SHADER_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders)
set(SHADER_BIN_DIR ${CMAKE_CURRENT_BINARY_DIR}/_shaders)  # <- different from runtime dir
file(MAKE_DIRECTORY ${SHADER_BIN_DIR})

# Outputs we expect to produce/copy
set(SHADER_OUTPUTS
        ${SHADER_BIN_DIR}/particles.comp.spv
        ${SHADER_BIN_DIR}/particles_billboard.vert.spv
        ${SHADER_BIN_DIR}/particles_billboard.frag.spv
)

# Prefer the SDK glslc if CMake can find it (FindVulkan exposes Vulkan::glslc)
if (TARGET Vulkan::glslc)
    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/particles.comp.spv
            COMMAND Vulkan::glslc -fshader-stage=compute
            ${SHADER_SRC_DIR}/particles.comp.glsl
            -o ${SHADER_BIN_DIR}/particles.comp.spv
            DEPENDS ${SHADER_SRC_DIR}/particles.comp.glsl
            VERBATIM)

    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/particles_billboard.vert.spv
            COMMAND Vulkan::glslc -fshader-stage=vert
            ${SHADER_SRC_DIR}/particles_billboard.vert
            -o ${SHADER_BIN_DIR}/particles_billboard.vert.spv
            DEPENDS ${SHADER_SRC_DIR}/particles_billboard.vert
            VERBATIM)

    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/particles_billboard.frag.spv
            COMMAND Vulkan::glslc -fshader-stage=frag
            ${SHADER_SRC_DIR}/particles_billboard.frag
            -o ${SHADER_BIN_DIR}/particles_billboard.frag.spv
            DEPENDS ${SHADER_SRC_DIR}/particles_billboard.frag
            VERBATIM)

    add_custom_target(shaders ALL DEPENDS ${SHADER_OUTPUTS})
else()
    # Fallback: copy prebuilt .spv from source tree (if you checked them in)
    file(GLOB PREBUILT_SPV ${SHADER_SRC_DIR}/*.spv)
    add_custom_target(shaders ALL
            COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_BIN_DIR}
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PREBUILT_SPV} ${SHADER_BIN_DIR}
            BYPRODUCTS ${SHADER_OUTPUTS}
            COMMENT "Vulkan::glslc not found; copying prebuilt .spv files."
            VERBATIM)
endif()

# Ensure shaders are built before the exe
add_dependencies(plasma_vk shaders)

# Stage next to the exe and define SHADER_DIR for runtime loading
add_custom_command(TARGET plasma_vk POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:plasma_vk>/shaders
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${SHADER_OUTPUTS}
        $<TARGET_FILE_DIR:plasma_vk>/shaders
        VERBATIM)

target_compile_definitions(plasma_vk PRIVATE
        SHADER_DIR=\"$<TARGET_FILE_DIR:plasma_vk>/shaders\")


# Helpful status (kept from your original)
get_target_property(_vma_inc GPUOpen::VulkanMemoryAllocator INTERFACE_INCLUDE_DIRECTORIES)
message(STATUS "VMA include dirs: ${_vma_inc}")
