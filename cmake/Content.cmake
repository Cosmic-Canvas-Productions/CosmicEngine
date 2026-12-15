# CPU-only import, cook and deployment. Keep codec headers private and
# the published library independent of any installed image/scene parser.
include(FetchContent)
set(import_dir "${CMAKE_CURRENT_BINARY_DIR}/import-deps")
file(MAKE_DIRECTORY "${import_dir}")
function(cosmic_import_source source dest hash)
    file(DOWNLOAD "https://raw.githubusercontent.com/${source}" "${import_dir}/${dest}"
         EXPECTED_HASH "SHA256=${hash}" TLS_VERIFY ON)
endfunction()
set(cgltf_source jkuhlmann/cgltf/85cd62382dfea638278962690cf515023f33ed00)
set(stb_source nothings/stb/21866938dc8288aec83f31bb02e655a0d3847cd7)
cosmic_import_source(${cgltf_source}/cgltf.h cgltf.h
    efb169dee911696b5d35fc8e3f7ea0c56d679debc529eba9ca6aa6443ba9d5e9)
cosmic_import_source(${cgltf_source}/LICENSE cgltf.txt
    f619925f80ef862497aaf8e8155ef218fa6a2190055129523ca3df9119a9ba95)
cosmic_import_source(${stb_source}/stb_image.h stb_image.h
    dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020)
cosmic_import_source(${stb_source}/LICENSE STB.txt
    eb36e45c704dd0b59730115523e089b051852625b4db0a6fe76c991900af20e7)
cosmic_import_source(nothings/stb/904aa67e1e2d1dec92959df63e700b166d5c1022/stb_image_resize2.h stb_image_resize2.h
    173e654634f6ccaad98f603e686ea212eec1fe8ea6d2a5e5e8056efa10ae3880)
add_library(CosmicCodecs OBJECT Engine/Content/Codecs.c Engine/Content/Images.cpp Engine/Content/Images.h)
target_compile_features(CosmicCodecs PRIVATE c_std_17 cxx_std_23)
target_include_directories(CosmicCodecs PRIVATE "${import_dir}")

add_library(CosmicContent STATIC Engine/Content/Library.hpp Engine/Content/Library.cpp
    Engine/Content/Detail.h Engine/Content/Files.cpp Engine/Content/Recipe.cpp Engine/Content/Gltf.cpp
    Engine/Content/GltfReader.h Engine/Content/GltfJson.cpp Engine/Content/Selection.cpp
    Engine/Content/Accessor.h Engine/Content/Geometry.cpp Engine/Content/Textures.cpp
    Engine/Content/SkinDecode.h Engine/Content/Character.hpp Engine/Content/Character.cpp
    Engine/Content/CharacterPack.cpp
    Engine/Content/PackIO.h Engine/Content/StreamDetail.h
    Engine/Content/LevelAssets.hpp Engine/Content/StreamIndex.cpp Engine/Content/LevelAssets.cpp
    Engine/Content/Pack.cpp Engine/Content/Cache.cpp $<TARGET_OBJECTS:CosmicCodecs>)
add_library(Cosmic::Content ALIAS CosmicContent)
# A private cache may only feed the conversion code that wrote it. Include
# the pinned codec revisions, build flags, data layouts and chart generator.
# Reconfigure automatically after code edits even on an incremental build.
function(cosmic_cook_signature)
    get_target_property(content CosmicContent SOURCES)
    get_target_property(codecs CosmicCodecs SOURCES)
    set(inputs ${content} ${codecs} Engine/Assets/Mesh.hpp
        Engine/Animation/Rig.hpp Engine/Animation/Rig.cpp
        Engine/Assets/SurfaceAtlas.cpp Engine/Assets/SurfaceAtlas.hpp
        Engine/Scene/AssetCatalog.hpp Engine/Scene/AssetCatalog.cpp Engine/Scene/Json.h
        Engine/Scene/Prefab.hpp Engine/Core/Utf8.h
        cmake/Core.cmake cmake/Dependencies.cmake cmake/Scene.cmake
        cmake/Content.cmake cmake/Storage.cmake CMakeLists.txt)
    set(id "${CMAKE_SYSTEM_NAME}|${CMAKE_SYSTEM_PROCESSOR}|${CMAKE_GENERATOR_PLATFORM}|${CMAKE_C_COMPILER_ID}|${CMAKE_C_COMPILER_VERSION}|${CMAKE_C_FLAGS}|${CMAKE_CXX_COMPILER_ID}|${CMAKE_CXX_COMPILER_VERSION}|${CMAKE_CXX_FLAGS}")
    foreach(file IN LISTS inputs)
        if(NOT file MATCHES "^[$]<")
            set(path "${CMAKE_CURRENT_SOURCE_DIR}/${file}")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
            file(SHA256 "${path}" digest)
            string(APPEND id "|${file}|${digest}")
        endif()
    endforeach()
    string(SHA256 revision "${id}")
    set(signature "${revision}/$<CONFIG>")
    foreach(cfg IN ITEMS ${CMAKE_CONFIGURATION_TYPES} ${CMAKE_BUILD_TYPE})
        string(TOUPPER "${cfg}" upper)
        string(SHA256 flags "${CMAKE_C_FLAGS_${upper}}|${CMAKE_CXX_FLAGS_${upper}}")
        string(APPEND signature "$<$<CONFIG:${cfg}>:/${flags}>")
    endforeach()
    set_property(SOURCE Engine/Content/Pack.cpp APPEND PROPERTY COMPILE_DEFINITIONS
        "COSMIC_COOK_SIGNATURE=\"${signature}\"")
endfunction()
cosmic_cook_signature()

# Consumers of the static SDK can bring their own versions of these
# dependencies. Prefix private C entry points, including SIMD backends.
# The two image decoders use internal linkage in Images.cpp.
function(cosmic_private_symbols prefix)
    foreach(function_name IN LISTS ARGN)
        set(symbol "${prefix}_${function_name}")
        list(APPEND definitions "${symbol}=cosmic_${symbol}")
    endforeach()
    target_compile_definitions(CosmicCodecs PRIVATE ${definitions})
    target_compile_definitions(CosmicContent PRIVATE ${definitions})
endfunction()
cosmic_private_symbols(cgltf
    parse parse_file validate free decode_string decode_uri load_buffers load_buffer_base64 copy_extras_json
    buffer_view_data find_accessor accessor_read_float accessor_read_uint accessor_read_index
    accessor_unpack_floats accessor_unpack_indices num_components component_size calc_size
    node_transform_local node_transform_world mesh_index material_index accessor_index buffer_view_index
    buffer_index image_index texture_index sampler_index skin_index camera_index light_index node_index
    scene_index animation_index animation_sampler_index animation_channel_index)
cosmic_hash_symbols(CosmicContent)
target_include_directories(CosmicContent SYSTEM PRIVATE "${import_dir}" "${yyjson_dir}")
target_link_libraries(CosmicContent PUBLIC CosmicScene CosmicAnimation PRIVATE Cosmic::Storage)
if(COSMIC_SCENE_ONLY)
    # The standalone CPU cooker needs only the surface chart code, with
    # no dependency on Vulkan, shaders or the rest of the sampling library.
    target_sources(CosmicContent PRIVATE Engine/Assets/SurfaceAtlas.cpp Engine/Assets/SurfaceAtlas.hpp)
else()
    target_link_libraries(CosmicContent PUBLIC CosmicSurfaces)
endif()
set_target_properties(CosmicCodecs CosmicContent PROPERTIES POSITION_INDEPENDENT_CODE ON)
set_property(TARGET CosmicContent PROPERTY COSMIC_IMPORT_LICENSES
    "${import_dir}/cgltf.txt;${import_dir}/STB.txt;${cosmic_blake3_SOURCE_DIR}/LICENSE_CC0")
cosmic_warnings(CosmicContent)
if(COSMIC_MANAGED)
    target_link_libraries(CosmicNative PRIVATE Cosmic::Content)
endif()
add_executable(CosmicImport Tools/Import.cpp)
target_link_libraries(CosmicImport PRIVATE Cosmic::Content)
cosmic_warnings(CosmicImport)
if(COSMIC_BUILD_SAMPLES)
    add_executable(CosmicMeasureStreaming Tools/MeasureStreaming.cpp)
    target_link_libraries(CosmicMeasureStreaming PRIVATE Cosmic::Content)
    cosmic_warnings(CosmicMeasureStreaming)
    add_executable(CosmicContentTests Tests/Content.cpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicContentTests PRIVATE Cosmic::Content)
    cosmic_warnings(CosmicContentTests)
    add_test(NAME content.import COMMAND CosmicContentTests)
    set_tests_properties(content.import PROPERTIES LABELS "cpu;headless" TIMEOUT 90)
    add_executable(CosmicCharacterTests Tests/Character.cpp Tests/CharacterFixture.hpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicCharacterTests PRIVATE Cosmic::Content)
    cosmic_warnings(CosmicCharacterTests)
    add_test(NAME content.character COMMAND CosmicCharacterTests)
    set_tests_properties(content.character PROPERTIES LABELS "cpu;headless" TIMEOUT 90)
    add_executable(CosmicLevelAssetsTests Tests/LevelAssets.cpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicLevelAssetsTests PRIVATE Cosmic::Content)
    cosmic_warnings(CosmicLevelAssetsTests)
    add_test(NAME content.streaming COMMAND CosmicLevelAssetsTests)
    set_tests_properties(content.streaming PROPERTIES LABELS "cpu;headless" TIMEOUT 90)
    add_executable(CosmicDerivedTests Tests/DerivedData.cpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicDerivedTests PRIVATE Cosmic::Content)
    cosmic_warnings(CosmicDerivedTests)
    add_test(NAME content.derived COMMAND CosmicDerivedTests)
    set_tests_properties(content.derived PROPERTIES LABELS "cpu;headless" TIMEOUT 90)
    # Link an independent set of game codecs, including a portable hash
    # implementation, into the importer fault-injection test.
    add_library(CosmicClientCodecs OBJECT Tests/ClientCodecs.c
        "${blake}/blake3.c" "${blake}/blake3_dispatch.c" "${blake}/blake3_portable.c")
    target_compile_features(CosmicClientCodecs PRIVATE c_std_17)
    target_include_directories(CosmicClientCodecs PRIVATE "${import_dir}" "${blake}")
    target_compile_definitions(CosmicClientCodecs PRIVATE BLAKE3_NO_AVX512 BLAKE3_NO_AVX2
        BLAKE3_NO_SSE41 BLAKE3_NO_SSE2 BLAKE3_USE_NEON=0)
    add_executable(CosmicCodecTests Tests/CodecMemory.cpp $<TARGET_OBJECTS:CosmicClientCodecs>)
    target_link_libraries(CosmicCodecTests PRIVATE Cosmic::Content)
    cosmic_warnings(CosmicCodecTests)
    add_test(NAME content.codecs COMMAND CosmicCodecTests)
    set_tests_properties(content.codecs PROPERTIES LABELS "cpu;headless" TIMEOUT 30)
    if(COSMIC_MANAGED)
        add_executable(CosmicContentBridgeTests Tests/ContentBridge.cpp Tests/ContentFixture.hpp)
        target_link_libraries(CosmicContentBridgeTests PRIVATE Cosmic::Content CosmicNative)
        cosmic_warnings(CosmicContentBridgeTests)
        add_test(NAME content.bridge COMMAND CosmicContentBridgeTests)
        set_tests_properties(content.bridge PROPERTIES LABELS "cpu;headless" TIMEOUT 90)
    endif()
endif()

if(COSMIC_SCENE_ONLY)
    return()
endif()
add_library(CosmicContentRenderer STATIC Engine/Content/ModelUpload.hpp Engine/Content/LevelView.hpp
    Engine/Content/CharacterView.hpp Engine/Content/CharacterView.cpp
    Engine/Content/CharacterScene.hpp Engine/Content/CharacterScene.cpp
    Engine/Content/RenderAssets.hpp Engine/Content/RenderAssets.cpp)
add_library(Cosmic::ContentRenderer ALIAS CosmicContentRenderer)
target_link_libraries(CosmicContentRenderer PUBLIC CosmicContent CosmicSceneRenderer)
cosmic_warnings(CosmicContentRenderer)
if(COSMIC_BUILD_SAMPLES)
    add_executable(CosmicCharacterStudy Tools/CharacterStudy/Mica.cpp)
    target_link_libraries(CosmicCharacterStudy PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicCharacterStudy)
    cosmic_warnings(CosmicCharacterStudy)
    add_executable(CosmicCharacterViewTests Tests/CharacterView.cpp Tests/CharacterFixture.hpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicCharacterViewTests PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicCharacterViewTests)
    cosmic_warnings(CosmicCharacterViewTests)
    add_test(NAME content.character-view COMMAND CosmicCharacterViewTests --cpu)
    set_tests_properties(content.character-view PROPERTIES LABELS "cpu;headless" TIMEOUT 90)
    add_test(NAME content.character-gpu COMMAND CosmicCharacterViewTests)
    set_tests_properties(content.character-gpu PROPERTIES LABELS "gpu;headless" TIMEOUT 180
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
    add_executable(CosmicStreamRendererTests Tests/StreamRenderer.cpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicStreamRendererTests PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicStreamRendererTests)
    cosmic_warnings(CosmicStreamRendererTests)
    add_test(NAME content.stream-gpu COMMAND CosmicStreamRendererTests)
    set_tests_properties(content.stream-gpu PROPERTIES LABELS "gpu;headless" TIMEOUT 180
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
    add_executable(CosmicContentRendererTests Tests/ContentRenderer.cpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicContentRendererTests PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicContentRendererTests)
    cosmic_warnings(CosmicContentRendererTests)
    add_test(NAME content.reload COMMAND CosmicContentRendererTests)
    set_tests_properties(content.reload PROPERTIES LABELS "gpu;headless" TIMEOUT 180
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
endif()
