cmake_minimum_required(VERSION 3.25)
project(plasma_vk LANGUAGES C CXX)

# Helpful diagnostics — you should see these populated in the CMake console
message(STATUS "CMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")
message(STATUS "VCPKG_TARGET_TRIPLET=${VCPKG_TARGET_TRIPLET}")
if(NOT CMAKE_TOOLCHAIN_FILE OR CMAKE_TOOLCHAIN_FILE STREQUAL "")
    message(WARNING
            "\n[plasma_vk] vcpkg toolchain is NOT set. "
            "Set CMake options:\n"
            "  -DCMAKE_TOOLCHAIN_FILE=E:/vcpkg/vcpkg/scripts/buildsystems/vcpkg.cmake\n"
            "  -DVCPKG_TARGET_TRIPLET=x64-windows\n"
            "Otherwise find_package(glfw3 CONFIG REQUIRED) will fail.\n")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# --- Dependencies (resolved via vcpkg when toolchain is set) ---
# FindVulkan also exposes imported tools like Vulkan::glslc when present.
# (CMake docs: FindVulkan imported targets)
find_package(Vulkan REQUIRED COMPONENTS glslc)          # Vulkan::Vulkan, Vulkan::glslc, etc.
find_package(glfw3 CONFIG REQUIRED)                     # target: glfw
find_package(glm CONFIG REQUIRED)                       # target: glm::glm (or glm::glm-header-only)
find_package(imgui CONFIG REQUIRED)                     # target: imgui::imgui
find_package(volk CONFIG REQUIRED)                      # target: volk::volk_headers (header-only)
find_package(vk-bootstrap CONFIG REQUIRED)              # target: vk-bootstrap::vk-bootstrap
find_package(VulkanMemoryAllocator CONFIG REQUIRED)     # target: GPUOpen::VulkanMemoryAllocator

# Optional (only if you actually use them at runtime)
find_package(unofficial-shaderc CONFIG QUIET)
find_package(SPIRV-Tools-opt CONFIG QUIET)

# --- Executable ---
add_executable(plasma_vk
        src/main.cpp
        src/main.h
        src/volk_impl.cpp     # defines VOLK_IMPLEMENTATION (only here)
        src/vma_impl.cpp      # defines VMA_IMPLEMENTATION (only here)
)

# Windows defines
target_compile_definitions(plasma_vk PRIVATE
        VK_USE_PLATFORM_WIN32_KHR
        NOMINMAX
)

# Vulkan include dirs (from FindVulkan)
if (Vulkan_INCLUDE_DIRS)
    target_include_directories(plasma_vk PRIVATE ${Vulkan_INCLUDE_DIRS})
endif()

# Linking
# ImGui backends - check if we need to compile implementation files
get_target_property(IMGUI_INCLUDE_DIR imgui::imgui INTERFACE_INCLUDE_DIRECTORIES)
if(IMGUI_INCLUDE_DIR)
    # Check for headers in main include directory
    if(EXISTS "${IMGUI_INCLUDE_DIR}/imgui_impl_glfw.h")
        message(STATUS "ImGui backend headers found in: ${IMGUI_INCLUDE_DIR}")
        # vcpkg with features may include compiled backends in the library
        # We'll add the implementation files manually if needed
    else()
        message(WARNING "ImGui backend headers not found")
    endif()
else()
    message(WARNING "ImGui include directory not found")
endif()

target_link_libraries(plasma_vk PRIVATE
        Vulkan::Vulkan
        glfw
        glm::glm
        imgui::imgui
        vk-bootstrap::vk-bootstrap
        volk::volk_headers                 # implementation comes from src/volk_impl.cpp
        GPUOpen::VulkanMemoryAllocator     # header target; VMA impl is in src/vma_impl.cpp
)

if (TARGET unofficial::shaderc::shaderc)
    target_link_libraries(plasma_vk PRIVATE unofficial::shaderc::shaderc)
endif()
if (TARGET SPIRV-Tools-opt)
    target_link_libraries(plasma_vk PRIVATE SPIRV-Tools-opt)
endif()

# Warnings
if (MSVC)
    target_compile_options(plasma_vk PRIVATE /W4 /permissive-)
else()
    target_compile_options(plasma_vk PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------
# Shader build pipeline (GLSL -> SPIR-V)
# ---------------------------------------
set(SHADER_SRC_DIR ${CMAKE_SOURCE_DIR}/shaders)
set(SHADER_BIN_DIR ${CMAKE_BINARY_DIR}/shaders)    # where .spv are generated and loaded from
file(MAKE_DIRECTORY ${SHADER_BIN_DIR})

set(SHADER_SOURCES
        ${SHADER_SRC_DIR}/particles.comp
        ${SHADER_SRC_DIR}/particles_billboard.vert
        ${SHADER_SRC_DIR}/particles_billboard.frag
)
set(SHADER_OUTPUTS
        ${SHADER_BIN_DIR}/particles.comp.spv
        ${SHADER_BIN_DIR}/particles_billboard.vert.spv
        ${SHADER_BIN_DIR}/particles_billboard.frag.spv
)

# Use Vulkan::glslc (imported tool) if available
if (TARGET Vulkan::glslc)
    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/particles.comp.spv
            COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_BIN_DIR}
            COMMAND $<TARGET_FILE:Vulkan::glslc> ${SHADER_SRC_DIR}/particles.comp
            -fshader-stage=compute
            -o ${SHADER_BIN_DIR}/particles.comp.spv
            DEPENDS ${SHADER_SRC_DIR}/particles.comp
            VERBATIM)

    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/particles_billboard.vert.spv
            COMMAND $<TARGET_FILE:Vulkan::glslc> ${SHADER_SRC_DIR}/particles_billboard.vert
            -fshader-stage=vertex
            -o ${SHADER_BIN_DIR}/particles_billboard.vert.spv
            DEPENDS ${SHADER_SRC_DIR}/particles_billboard.vert
            VERBATIM)

    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/particles_billboard.frag.spv
            COMMAND $<TARGET_FILE:Vulkan::glslc> ${SHADER_SRC_DIR}/particles_billboard.frag
            -fshader-stage=fragment
            -o ${SHADER_BIN_DIR}/particles_billboard.frag.spv
            DEPENDS ${SHADER_SRC_DIR}/particles_billboard.frag
            VERBATIM)

    add_custom_target(shaders ALL DEPENDS ${SHADER_OUTPUTS})
else()
    # Fallback: copy any prebuilt .spv (if committed)
    file(GLOB PREBUILT_SPV ${SHADER_SRC_DIR}/*.spv)
    add_custom_target(shaders ALL
            COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_BIN_DIR}
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PREBUILT_SPV} ${SHADER_BIN_DIR}
            BYPRODUCTS ${SHADER_OUTPUTS}
            COMMENT "Vulkan::glslc not found; copying prebuilt .spv files (if any)."
            VERBATIM)
endif()

# Build shaders before the exe links
add_dependencies(plasma_vk shaders)

# Define runtime shader dir for your code (so it can fopen() correctly)
target_compile_definitions(plasma_vk PRIVATE SHADER_DIR=\"${SHADER_BIN_DIR}\")

# Optional: fail the build if .spv are missing/empty (requires scripts/check_spv.cmake)
if(EXISTS "${CMAKE_SOURCE_DIR}/scripts/check_spv.cmake")
    add_custom_target(check_spv
            COMMAND ${CMAKE_COMMAND}
            -DSPV_DIR="${SHADER_BIN_DIR}"
            -DSPV_EXPECT="particles.comp.spv;particles_billboard.vert.spv;particles_billboard.frag.spv"
            -P "${CMAKE_SOURCE_DIR}/scripts/check_spv.cmake"
            DEPENDS shaders
            VERBATIM)
    add_dependencies(plasma_vk check_spv)
endif()

# For VS debugger runs (harmless in CLion)
set_property(TARGET plasma_vk PROPERTY VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")

# Helpful status
get_target_property(_vma_inc GPUOpen::VulkanMemoryAllocator INTERFACE_INCLUDE_DIRECTORIES)
message(STATUS "VMA include dirs: ${_vma_inc}")
