include(FetchContent)

include("${CMAKE_CURRENT_LIST_DIR}/Inputs.cmake")
cosmic_archive(glm glm-1.0.3.zip)
set(GLM_BUILD_LIBRARY OFF)
if(COSMIC_SCENE_ONLY)
    FetchContent_MakeAvailable(glm)
    return()
endif()

set(cosmic_sdl_version 3.4.22)
cosmic_archive(SDL3 sdl-3.4.22.zip)
cosmic_archive(VulkanMemoryAllocator vma-3.5.0.zip)

set(SDL_SHARED OFF)
set(SDL_STATIC ON)
set(SDL_TEST_LIBRARY OFF)
# The pinned tag archive has no REVISION.txt. SDL's Git fallback would
# describe the enclosing Cosmic checkout instead of the downloaded release.
if(NOT SDL_REVISION AND NOT FETCHCONTENT_SOURCE_DIR_SDL3)
    set(SDL_REVISION "SDL-${cosmic_sdl_version}")
endif()
FetchContent_MakeAvailable(SDL3 glm VulkanMemoryAllocator)

# Compile the SDK's C source with the same CRT as the engine and its clients.
find_path(COSMIC_SPIRV_REFLECT_DIR spirv_reflect.c
    HINTS "$ENV{VULKAN_SDK}/Source/SPIRV-Reflect" "${Vulkan_INCLUDE_DIR}/../Source/SPIRV-Reflect"
    REQUIRED)
add_library(CosmicSpirvReflect STATIC "${COSMIC_SPIRV_REFLECT_DIR}/spirv_reflect.c")
target_include_directories(CosmicSpirvReflect SYSTEM PUBLIC "$<BUILD_INTERFACE:${COSMIC_SPIRV_REFLECT_DIR}>")

# Only the standalone C library is needed. The upstream test data includes
# non-portable filenames, so avoid extracting the entire repository on Windows.
if(COSMIC_SPONZA)
    set(ufbx_dir "${CMAKE_BINARY_DIR}/ufbx-0.23.0")
    cosmic_sources(ufbx-0.23.0 ufbx.c ufbx.h LICENSE)
    add_library(ufbx STATIC "${ufbx_dir}/ufbx.c")
    target_include_directories(ufbx SYSTEM PUBLIC "${ufbx_dir}")
endif()
