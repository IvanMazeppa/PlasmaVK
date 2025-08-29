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
# Using simple text overlay instead of complex UI library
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

# Platform-specific compile definitions
if(WIN32)
    target_compile_definitions(plasma_vk PRIVATE
            VK_USE_PLATFORM_WIN32_KHR
            NOMINMAX
    )
elseif(UNIX AND NOT APPLE)
    target_compile_definitions(plasma_vk PRIVATE
            VK_USE_PLATFORM_XCB_KHR  # or VK_USE_PLATFORM_WAYLAND_KHR
    )
endif()

# Include Vulkan SDK headers (for FindVulkan)
target_include_directories(plasma_vk PRIVATE ${Vulkan_INCLUDE_DIRS})

# ---- Linking ----
# Try different Vulkan linking approaches
if(TARGET Vulkan::Vulkan)
    target_link_libraries(plasma_vk PRIVATE Vulkan::Vulkan)
elseif(Vulkan_LIBRARIES)
    target_link_libraries(plasma_vk PRIVATE ${Vulkan_LIBRARIES})
else()
    # Fallback: try to find vulkan-1.lib manually
    find_library(VULKAN_LIB NAMES vulkan-1 vulkan PATHS $ENV{VULKAN_SDK}/Lib)
    if(VULKAN_LIB)
        target_link_libraries(plasma_vk PRIVATE ${VULKAN_LIB})
    else()
        message(FATAL_ERROR "Could not find Vulkan library")
    endif()
endif()

target_link_libraries(plasma_vk PRIVATE
        glfw                            # GLFW from vcpkg
        glm::glm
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
# Robust shader build pipeline - Milestone 0 requirement
# ------------------------------------------------------------------------------

set(SHADER_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders)
set(SHADER_BIN_DIR ${CMAKE_CURRENT_BINARY_DIR}/_shaders)
set(SHADER_RUNTIME_DIR $<TARGET_FILE_DIR:plasma_vk>/shaders)
file(MAKE_DIRECTORY ${SHADER_BIN_DIR})

# Volume shader debug/mode (for triage): INTERSECT, SLICE, UV, PROC, VOLUME
set(VOLUME_DEBUG_MODE "INTERSECT" CACHE STRING "Volume raymarch.frag mode: INTERSECT|SLICE|UV|PROC|VOLUME")
set(VOLUME_SHADER_DEFINES)
if(VOLUME_DEBUG_MODE STREQUAL "INTERSECT")
    set(VOLUME_SHADER_DEFINES -DDEBUG_MODE_INTERSECT=1)
elseif(VOLUME_DEBUG_MODE STREQUAL "SLICE")
    set(VOLUME_SHADER_DEFINES -DDEBUG_MODE_SLICE=1)
elseif(VOLUME_DEBUG_MODE STREQUAL "UV")
    set(VOLUME_SHADER_DEFINES -DDEBUG_MODE_UV=1)
elseif(VOLUME_DEBUG_MODE STREQUAL "PROC")
    set(VOLUME_SHADER_DEFINES -DDEBUG_MODE_PROC=1)
elseif(VOLUME_DEBUG_MODE STREQUAL "VOLUME")
    set(VOLUME_SHADER_DEFINES -DDEBUG_MODE_VOLUME=1)
else()
    message(WARNING "Unknown VOLUME_DEBUG_MODE='${VOLUME_DEBUG_MODE}', defaulting to INTERSECT")
    set(VOLUME_SHADER_DEFINES -DDEBUG_MODE_INTERSECT=1)
endif()

# Outputs we expect to produce/copy
set(SHADER_OUTPUTS
        ${SHADER_BIN_DIR}/particles.comp.spv
        ${SHADER_BIN_DIR}/particles_billboard.vert.spv
        ${SHADER_BIN_DIR}/particles_billboard.frag.spv
        ${SHADER_BIN_DIR}/particles_billboard.mesh.spv  # Milestone 2: mesh shader
        ${SHADER_BIN_DIR}/fullscreen.vert.spv           # Volumetric raymarching
        ${SHADER_BIN_DIR}/volume_raymarch.frag.spv      # Volumetric raymarching
        ${SHADER_BIN_DIR}/wireframe.vert.spv            # Wireframe confinement volume
        ${SHADER_BIN_DIR}/wireframe.frag.spv            # Wireframe confinement volume
        # Milestone 1: 3D Volume Field Compute Shaders
        ${SHADER_BIN_DIR}/splat_particles.comp.spv     # Convert particles to density field
        ${SHADER_BIN_DIR}/blur_1d.comp.spv              # 3-pass separable blur
        ${SHADER_BIN_DIR}/build_occupancy.comp.spv      # Build brick occupancy for empty-space skipping
)

# Try to find glslc in multiple locations
find_program(GLSLC_EXECUTABLE 
    NAMES glslc glslc.exe
    PATHS 
        ${Vulkan_GLSLC_EXECUTABLE}
        $ENV{VULKAN_SDK}/Bin
        $ENV{VULKAN_SDK}/bin
        /usr/bin
        /usr/local/bin
        "C:/VulkanSDK/*/Bin"
    DOC "Path to glslc executable"
)

if(GLSLC_EXECUTABLE)
    message(STATUS "Found glslc: ${GLSLC_EXECUTABLE}")
else()
    message(STATUS "glslc not found - will use fallback method")
endif()

# Use glslc if available, with robust fallback
if (TARGET Vulkan::glslc OR GLSLC_EXECUTABLE)
    # Determine which glslc to use
    if (TARGET Vulkan::glslc)
        set(GLSLC_CMD Vulkan::glslc)
        message(STATUS "Using Vulkan::glslc target for shader compilation")
    else()
        set(GLSLC_CMD ${GLSLC_EXECUTABLE})
        message(STATUS "Using found glslc executable: ${GLSLC_EXECUTABLE}")
    endif()

    # Compile shaders with dependency tracking
    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/particles.comp.spv
            COMMAND ${GLSLC_CMD} -fshader-stage=compute
            ${SHADER_SRC_DIR}/particles.comp.glsl
            -o ${SHADER_BIN_DIR}/particles.comp.spv
            DEPENDS ${SHADER_SRC_DIR}/particles.comp.glsl
            COMMENT "Compiling particles.comp.glsl"
            VERBATIM)

    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/particles_billboard.vert.spv
            COMMAND ${GLSLC_CMD} -fshader-stage=vert
            ${SHADER_SRC_DIR}/particles_billboard.vert
            -o ${SHADER_BIN_DIR}/particles_billboard.vert.spv
            DEPENDS ${SHADER_SRC_DIR}/particles_billboard.vert
            COMMENT "Compiling particles_billboard.vert"
            VERBATIM)

    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/particles_billboard.frag.spv
            COMMAND ${GLSLC_CMD} -fshader-stage=frag
            ${SHADER_SRC_DIR}/particles_billboard.frag
            -o ${SHADER_BIN_DIR}/particles_billboard.frag.spv
            DEPENDS ${SHADER_SRC_DIR}/particles_billboard.frag
            COMMENT "Compiling particles_billboard.frag"
            VERBATIM)

    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/particles_billboard.mesh.spv
            COMMAND ${GLSLC_CMD} -fshader-stage=mesh --target-spv=spv1.5
            ${SHADER_SRC_DIR}/particles_billboard.mesh
            -o ${SHADER_BIN_DIR}/particles_billboard.mesh.spv
            DEPENDS ${SHADER_SRC_DIR}/particles_billboard.mesh
            COMMENT "Compiling particles_billboard.mesh (Milestone 2: mesh shader)"
            VERBATIM)

    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/fullscreen.vert.spv
            COMMAND ${GLSLC_CMD} -fshader-stage=vert
            ${SHADER_SRC_DIR}/fullscreen.vert
            -o ${SHADER_BIN_DIR}/fullscreen.vert.spv
            DEPENDS ${SHADER_SRC_DIR}/fullscreen.vert
            COMMENT "Compiling fullscreen.vert (volumetric raymarching)"
            VERBATIM)

    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/volume_raymarch.frag.spv
            COMMAND ${GLSLC_CMD} -fshader-stage=frag ${VOLUME_SHADER_DEFINES}
            ${SHADER_SRC_DIR}/volume_raymarch.frag
            -o ${SHADER_BIN_DIR}/volume_raymarch.frag.spv
            DEPENDS ${SHADER_SRC_DIR}/volume_raymarch.frag
            COMMENT "Compiling volume_raymarch.frag (volumetric raymarching)"
            VERBATIM)

    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/wireframe.vert.spv
            COMMAND ${GLSLC_CMD} -fshader-stage=vert
            ${SHADER_SRC_DIR}/wireframe.vert
            -o ${SHADER_BIN_DIR}/wireframe.vert.spv
            DEPENDS ${SHADER_SRC_DIR}/wireframe.vert
            COMMENT "Compiling wireframe.vert (wireframe confinement volume)"
            VERBATIM)

    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/wireframe.frag.spv
            COMMAND ${GLSLC_CMD} -fshader-stage=frag
            ${SHADER_SRC_DIR}/wireframe.frag
            -o ${SHADER_BIN_DIR}/wireframe.frag.spv
            DEPENDS ${SHADER_SRC_DIR}/wireframe.frag
            COMMENT "Compiling wireframe.frag (wireframe confinement volume)"
            VERBATIM)

    # Milestone 1: 3D Volume Field Compute Shaders
    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/splat_particles.comp.spv
            COMMAND ${GLSLC_CMD} -fshader-stage=compute
            ${SHADER_SRC_DIR}/splat_particles.comp
            -o ${SHADER_BIN_DIR}/splat_particles.comp.spv
            DEPENDS ${SHADER_SRC_DIR}/splat_particles.comp
            COMMENT "Compiling splat_particles.comp (M1: particle to density field)"
            VERBATIM)

    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/blur_1d.comp.spv
            COMMAND ${GLSLC_CMD} -fshader-stage=compute
            ${SHADER_SRC_DIR}/blur_1d.comp
            -o ${SHADER_BIN_DIR}/blur_1d.comp.spv
            DEPENDS ${SHADER_SRC_DIR}/blur_1d.comp
            COMMENT "Compiling blur_1d.comp (M1: 3-pass separable blur)"
            VERBATIM)

    add_custom_command(OUTPUT ${SHADER_BIN_DIR}/build_occupancy.comp.spv
            COMMAND ${GLSLC_CMD} -fshader-stage=compute
            ${SHADER_SRC_DIR}/build_occupancy.comp
            -o ${SHADER_BIN_DIR}/build_occupancy.comp.spv
            DEPENDS ${SHADER_SRC_DIR}/build_occupancy.comp
            COMMENT "Compiling build_occupancy.comp (M1: brick occupancy for empty-space skipping)"
            VERBATIM)

    add_custom_target(shaders ALL DEPENDS ${SHADER_OUTPUTS})
    message(STATUS "Shader compilation target created")
else()
    # Fallback: copy prebuilt .spv from source tree (if you checked them in)
    file(GLOB PREBUILT_SPV ${SHADER_SRC_DIR}/*.spv)
    if (PREBUILT_SPV)
        add_custom_target(shaders ALL
                COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_BIN_DIR}
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PREBUILT_SPV} ${SHADER_BIN_DIR}
                BYPRODUCTS ${SHADER_OUTPUTS}
                COMMENT "No glslc found; copying prebuilt .spv files from source"
                VERBATIM)
        message(STATUS "Using prebuilt shaders from source directory")
    else()
        message(FATAL_ERROR "No glslc compiler found and no prebuilt .spv files available!")
    endif()
endif()

# Ensure shaders are built before the exe
add_dependencies(plasma_vk shaders)

# Stage fresh shaders next to exe on every build (Milestone 0 requirement)
add_custom_command(TARGET plasma_vk POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:plasma_vk>/shaders
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${SHADER_OUTPUTS}
        $<TARGET_FILE_DIR:plasma_vk>/shaders
        COMMENT "Copying fresh .spv files to runtime directory"
        VERBATIM)

# Define shader directory for runtime loading
target_compile_definitions(plasma_vk PRIVATE
        SHADER_DIR=\"$<TARGET_FILE_DIR:plasma_vk>/shaders\")


# Helpful status (kept from your original)
get_target_property(_vma_inc GPUOpen::VulkanMemoryAllocator INTERFACE_INCLUDE_DIRECTORIES)
message(STATUS "VMA include dirs: ${_vma_inc}")
