# CPU-only import, cook and deployment. Keep codec headers private and
# the published library independent of any installed image/scene parser.
include(FetchContent)
set(import_dir "${CMAKE_CURRENT_BINARY_DIR}/import-deps")
cosmic_sources(import-deps cgltf.h cgltf.txt stb_image.h STB.txt stb_image_resize2.h)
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
        cmake/Content.cmake cmake/Storage.cmake cmake/Animation.cmake cmake/Inputs.cmake)
    set(id "${CMAKE_SYSTEM_NAME}|${CMAKE_SYSTEM_PROCESSOR}|${CMAKE_GENERATOR_PLATFORM}|${CMAKE_C_COMPILER_ID}|${CMAKE_C_COMPILER_VERSION}|${CMAKE_C_FLAGS}|${CMAKE_CXX_COMPILER_ID}|${CMAKE_CXX_COMPILER_VERSION}|${CMAKE_CXX_FLAGS}")
    string(APPEND id "|${CMAKE_CXX_EXTENSIONS}|${CMAKE_MSVC_RUNTIME_LIBRARY}")
    # Hash the actual pinned conversion inputs. An unrelated renderer or
    # sample target change in the root build file must not recook game data.
    set(lockfile "${CMAKE_CURRENT_SOURCE_DIR}/Dependencies/Inputs.json")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${lockfile}")
    file(READ "${lockfile}" inventory)
    string(JSON count LENGTH "${inventory}")
    math(EXPR last "${count} - 1")
    foreach(index RANGE ${last})
        string(JSON key MEMBER "${inventory}" ${index})
        if(key MATCHES "^(import-deps/|yyjson-|downloads/(glm|blake3)-)")
            string(JSON sha GET "${inventory}" "${key}" sha256)
            string(APPEND id "|${key}|${sha}")
        endif()
    endforeach()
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
if(TARGET CosmicNative)
    add_custom_target(CosmicHeadless DEPENDS CosmicNative CosmicImport)
endif()
if(COSMIC_BUILD_TESTS)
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
if(COSMIC_BUILD_TESTS)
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
    add_test(NAME content.character-lighting COMMAND CosmicCharacterViewTests --rays)
    set_tests_properties(content.character-gpu content.character-lighting PROPERTIES LABELS "gpu;headless" TIMEOUT 180
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
    add_executable(CosmicStreamRendererTests Tests/StreamRenderer.cpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicStreamRendererTests PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicStreamRendererTests)
    cosmic_warnings(CosmicStreamRendererTests)
    add_test(NAME content.stream-gpu COMMAND CosmicStreamRendererTests)
    add_test(NAME content.stream-rays COMMAND CosmicStreamRendererTests --rays)
    add_test(NAME content.stream-window COMMAND CosmicStreamRendererTests --window)
    set_tests_properties(content.stream-window PROPERTIES LABELS "gpu;window" TIMEOUT 180
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
    set_tests_properties(content.stream-gpu content.stream-rays PROPERTIES LABELS "gpu;headless" TIMEOUT 180
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
    add_executable(CosmicContentRendererTests Tests/ContentRenderer.cpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicContentRendererTests PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicContentRendererTests)
    cosmic_warnings(CosmicContentRendererTests)
    add_test(NAME content.reload COMMAND CosmicContentRendererTests)
    set_tests_properties(content.reload PROPERTIES LABELS "gpu;headless" TIMEOUT 180
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
endif()
