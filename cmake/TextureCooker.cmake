# Tool-only dependency. Build the scalar C++ encoder and decoder, never
# the upstream example CLI or the optional ISPC, ETC and PNG tools.
FetchContent_Declare(bc7enc
    URL "https://codeload.github.com/richgel999/bc7enc_rdo/zip/b9438627eef73a1157e84201b6fa6eb2ffd6d9f0"
    URL_HASH SHA256=e4b9328266568c8c345186bc246328b2dc6a248660b8c56d22e0771f00f83090
    DOWNLOAD_DIR "${CMAKE_BINARY_DIR}/downloads" DOWNLOAD_NAME bc7enc-b9438627.zip
    SOURCE_SUBDIR cosmic-manual-build EXCLUDE_FROM_ALL SYSTEM)
FetchContent_MakeAvailable(bc7enc)
add_library(CosmicBC7 STATIC "${bc7enc_SOURCE_DIR}/bc7enc.cpp" "${bc7enc_SOURCE_DIR}/bc7decomp.cpp")
target_include_directories(CosmicBC7 SYSTEM PUBLIC "${bc7enc_SOURCE_DIR}")
add_library(CosmicBlockEncoder STATIC Tools/BlockEncoder.cpp Tools/BlockEncoder.hpp)
target_link_libraries(CosmicBlockEncoder PUBLIC CosmicCore CosmicSurfaces PRIVATE CosmicBC7)
target_include_directories(CosmicBlockEncoder PUBLIC Tools)
add_executable(CosmicBlockTests Tests/BlockEncoder.cpp)
target_link_libraries(CosmicBlockTests PRIVATE CosmicBlockEncoder CosmicBC7)
if(COSMIC_SPONZA)
    add_executable(BakeTextureBlocks Tools/BakeTextureBlocks.cpp)
    target_include_directories(BakeTextureBlocks PRIVATE Samples/Renderer)
    target_link_libraries(BakeTextureBlocks PRIVATE CosmicBlockEncoder SponzaMaps)
    set(BLOCK_CACHE "${CMAKE_BINARY_DIR}/Assets/Sponza.cbc7")
    add_custom_command(OUTPUT "${BLOCK_CACHE}"
        COMMAND BakeTextureBlocks "${SPONZA_CACHE}" "${BLOCK_CACHE}.tmp"
        COMMAND "${CMAKE_COMMAND}" -E rename "${BLOCK_CACHE}.tmp" "${BLOCK_CACHE}"
        DEPENDS BakeTextureBlocks "${SPONZA_CACHE}" "${TAIL_CACHE}"
        COMMENT "Baking BC7 color and surface mip chains" VERBATIM)
    add_custom_target(SponzaBlocks DEPENDS "${BLOCK_CACHE}")
    add_dependencies(CosmicSandbox SponzaBlocks)
    # Custom procedural parameters can produce a new pair at load time.
    target_compile_definitions(CosmicSandbox PRIVATE COSMIC_COOK_BC7=1)
    target_link_libraries(CosmicSandbox PRIVATE CosmicBlockEncoder)
    install(FILES "${BLOCK_CACHE}" DESTINATION Assets)
    install(FILES "${bc7enc_SOURCE_DIR}/LICENSE" DESTINATION licenses RENAME bc7enc.txt)
endif()
