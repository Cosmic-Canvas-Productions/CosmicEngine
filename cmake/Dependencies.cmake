include(FetchContent)

function(cosmic_dependency name repository tag file hash)
    FetchContent_Declare(${name}
        URL "https://codeload.github.com/${repository}/zip/refs/tags/${tag}"
        URL_HASH "SHA256=${hash}"
        DOWNLOAD_DIR "${CMAKE_BINARY_DIR}/downloads" DOWNLOAD_NAME "${file}.zip"
        EXCLUDE_FROM_ALL SYSTEM)
endfunction()

cosmic_dependency(glm g-truc/glm 1.0.3 glm-1.0.3
    3aa4347b8f13cba882df1c7b61a6ca910c75a875c56ec3d75d7dc9ae8eac34df)
set(GLM_BUILD_LIBRARY OFF)
if(COSMIC_SCENE_ONLY)
    FetchContent_MakeAvailable(glm)
    return()
endif()

set(cosmic_sdl_version 3.4.22)
cosmic_dependency(SDL3 libsdl-org/SDL release-${cosmic_sdl_version} sdl-${cosmic_sdl_version}
    a0339081f0bea3e31fce2a46c2d1750bc00c5298dd8f4681ab19e3f39a2a3449)
cosmic_dependency(VulkanMemoryAllocator GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator v3.5.0 vma-3.5.0
    9674db0a02fa45a55894c1d277d8474a4e0064459dc8b44afbbe83ce0a0dda46)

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
    file(MAKE_DIRECTORY "${ufbx_dir}")
    function(ufbx_source name sha)
        file(DOWNLOAD "https://raw.githubusercontent.com/ufbx/ufbx/v0.23.0/${name}"
            "${ufbx_dir}/${name}" EXPECTED_HASH "SHA256=${sha}" TLS_VERIFY ON)
    endfunction()
    ufbx_source(ufbx.c 7d8d6ae4373f71692f295ff49ee0826466306ebcaa80b0e587c13ed047b98cea)
    ufbx_source(ufbx.h 942481725372d2ac4da5e77a062b47c20054a3440e7ee09a6043f99fe1f130ed)
    ufbx_source(LICENSE 0dd48ebadf52273c736256325c8f078c03c8bb4facee22a4122de0ad3f615391)
    add_library(ufbx STATIC "${ufbx_dir}/ufbx.c")
    target_include_directories(ufbx SYSTEM PUBLIC "${ufbx_dir}")
endif()
