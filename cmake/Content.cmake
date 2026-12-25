# CPU-only import, cook and deployment. Keep codec headers private and
# the published library independent of any installed image/scene parser.
include(FetchContent)
set(import_dir "${CMAKE_CURRENT_BINARY_DIR}/import-deps")
cosmic_sources(import-deps cgltf.h cgltf.txt stb_image.h STB.txt stb_image_resize2.h)
add_library(CosmicCodecs OBJECT Engine/Content/Codecs.c Engine/Content/Images.cpp Engine/Content/Images.h
    Engine/Content/CompressedImages.cpp Engine/Content/CompressedImages.h Engine/Content/ImageMemory.h)
target_compile_features(CosmicCodecs PRIVATE c_std_17 cxx_std_23)
target_include_directories(CosmicCodecs PRIVATE "${import_dir}" "${CMAKE_CURRENT_SOURCE_DIR}/Engine")

add_library(CosmicContent STATIC Engine/Content/Library.hpp Engine/Content/Library.cpp
    Engine/Content/Snapshot.h Engine/Content/Snapshot.cpp Engine/Content/RegularEntry.hpp Engine/Content/Revision.hpp
    Engine/Content/Detail.h Engine/Content/Files.cpp Engine/Content/Recipe.cpp Engine/Content/Gltf.cpp
    Engine/Content/GltfReader.h Engine/Content/GltfJson.cpp Engine/Content/ImageLight.cpp Engine/Content/Bindings.cpp Engine/Content/Selection.cpp
    Engine/Content/AnimationPointer.h Engine/Content/MaterialPointer.h
    Engine/Content/MaterialUV.h Engine/Content/VariantLayouts.cpp Engine/Content/ExpressionColor.h
    Engine/Content/VertexChannels.hpp Engine/Content/ChannelIO.h Engine/Content/VertexChannels.cpp
    Engine/Content/Accessor.h Engine/Content/Geometry.cpp Engine/Content/Compression.cpp Engine/Content/Textures.cpp
    Engine/Content/SkinDecode.h Engine/Content/OrderedSkin.hpp Engine/Content/OrderedSkinValidation.h
    Engine/Content/Character.hpp Engine/Content/Character.cpp
    Engine/Content/CharacterPack.cpp Engine/Content/CharacterMorph.cpp Engine/Content/MorphNormals.cpp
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
    set(inputs ${content} ${codecs} Engine/Assets/Mesh.hpp Engine/Assets/Material.hpp Engine/Core/AttributeFormat.hpp
        Engine/Assets/MaterialPose.hpp Engine/Assets/TextureExpression.hpp
        Engine/Animation/Rig.hpp Engine/Animation/Rig.cpp
        Engine/Animation/Parameters.hpp Engine/Animation/DualQuaternion.hpp
        Engine/Animation/WeightCurves.hpp Engine/Animation/WeightCurves.cpp
        Engine/Assets/SurfaceAtlas.cpp Engine/Assets/SurfaceAtlas.hpp
        Engine/Scene/AssetCatalog.hpp Engine/Scene/AssetCatalog.cpp Engine/Scene/Json.h
        Engine/Scene/Document.hpp Engine/Scene/Document.cpp Engine/Scene/LightJson.h
        Engine/Scene/Prefab.hpp Engine/Scene/Prefab.cpp Engine/Core/Utf8.h
        cmake/Core.cmake cmake/Dependencies.cmake cmake/Scene.cmake
        Engine/Content/TextureWebP.c Engine/Content/TextureZstd.c
        cmake/Jpeg.cmake Engine/Content/TextureJpeg.c Engine/Content/TextureJpeg.h
        cmake/Content.cmake cmake/ContentCodecs.cmake cmake/TextureCodecs.cmake cmake/TextureSymbols.cmake
        cmake/Storage.cmake cmake/Animation.cmake cmake/Inputs.cmake)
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
        if(key MATCHES "^(import-deps/|yyjson-|basisu-|downloads/(glm|blake3|meshoptimizer|draco|libwebp|libjpeg-turbo)-)")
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
# The stb image decoders use internal linkage in Images.cpp.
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
if(WIN32)
    target_link_libraries(CosmicContent PRIVATE bcrypt)
endif()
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
include("${CMAKE_CURRENT_LIST_DIR}/ContentCodecs.cmake")
cosmic_warnings(CosmicContent)
if(COSMIC_MANAGED)
    target_link_libraries(CosmicNative PRIVATE Cosmic::Content)
endif()
cosmic_sources(import-deps stb_image_write.h)
# FBX is an interchange input to the standalone importer. The player and
# the scene runtime have no dependency on ufbx or an optional art sample.
set(ufbx_dir "${CMAKE_BINARY_DIR}/ufbx-0.23.0")
cosmic_sources(ufbx-0.23.0 ufbx.c ufbx.h LICENSE)
# ufbx 0.23.0 excludes the final legal blend mode when decoding
# LayeredTexture.BlendModes. Correct only this loop in the build tree.
# The pinned source and its license remain byte-for-byte unchanged.
function(cosmic_ufbx_source source output)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
    file(READ "${source}" implementation)
    set(before "int32_t mode = extra->blend_modes[i];\n\t\t\t\t\tif (mode >= 0 && mode ")
    set(after ") {\n\t\t\t\t\t\ttexture->layers.data[i].blend_mode = (ufbx_blend_mode)mode;")
    set(original "${before}< UFBX_BLEND_OVERLAY${after}")
    set(corrected "${before}<= UFBX_BLEND_OVERLAY${after}")
    string(FIND "${implementation}" "${original}" first)
    string(FIND "${implementation}" "${original}" last REVERSE)
    string(FIND "${implementation}" "${corrected}" inclusive)
    string(FIND "${implementation}" "${before}< UFBX_BLEND_MODE_COUNT${after}" counted)
    if(first EQUAL -1 AND (inclusive GREATER_EQUAL 0 OR counted GREATER_EQUAL 0))
        set(${output} "${source}" PARENT_SCOPE)
    elseif(first GREATER_EQUAL 0 AND first EQUAL last AND inclusive EQUAL -1 AND counted EQUAL -1)
        string(REPLACE "${original}" "${corrected}" implementation "${implementation}")
        set(generated "${CMAKE_CURRENT_BINARY_DIR}/ufbx-overlay.c")
        # file(CONFIGURE) appends its own final newline.
        string(REGEX REPLACE "\n$" "" implementation "${implementation}")
        file(CONFIGURE OUTPUT "${generated}" CONTENT "@implementation@" @ONLY NEWLINE_STYLE LF)
        set(${output} "${generated}" PARENT_SCOPE)
    else()
        message(FATAL_ERROR "Unexpected ufbx layered blend parser. Review the inclusive Overlay bound.")
    endif()
endfunction()
cosmic_ufbx_source("${ufbx_dir}/ufbx.c" ufbx_source)
add_library(ufbx STATIC "${ufbx_source}")
target_include_directories(ufbx SYSTEM PUBLIC "${ufbx_dir}")
configure_file("${ufbx_dir}/LICENSE" "${ufbx_dir}/ufbx.txt" COPYONLY)
set_property(TARGET CosmicContent APPEND PROPERTY COSMIC_IMPORT_LICENSES "${ufbx_dir}/ufbx.txt")
add_executable(CosmicImport Tools/Import.cpp Tools/Import/SourceDocument.cpp Tools/Import/Gallery.cpp Tools/Import/Fbx.cpp
    Tools/Import/InterchangeBitmap.cpp Tools/Import/InterchangeBitmap.hpp
    Tools/Import/FbxAnimation.cpp Tools/Import/FbxAnimation.hpp
    Tools/Import/Cache.cpp Engine/Content/GallerySource.cpp)
cosmic_hash_symbols(CosmicImport)
target_include_directories(CosmicImport SYSTEM PRIVATE "${import_dir}" "${yyjson_dir}")
target_link_libraries(CosmicImport PRIVATE Cosmic::Content ufbx)
cosmic_warnings(CosmicImport)
if(TARGET CosmicNative)
    add_custom_target(CosmicHeadless DEPENDS CosmicNative CosmicImport)
endif()
if(COSMIC_BUILD_TESTS)
    add_executable(CosmicMeasureStreaming Tools/MeasureStreaming.cpp)
    target_link_libraries(CosmicMeasureStreaming PRIVATE Cosmic::Content)
    cosmic_warnings(CosmicMeasureStreaming)
    add_executable(CosmicContentTests Tests/Content.cpp Tests/ContentWorkflows.cpp
        Tests/CompressedMeshes.cpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicContentTests PRIVATE Cosmic::Content)
    cosmic_warnings(CosmicContentTests)
    add_test(NAME content.import COMMAND CosmicContentTests)
    set_tests_properties(content.import PROPERTIES LABELS "cpu;headless" TIMEOUT 90)
    add_executable(CosmicCharacterTests Tests/Character.cpp Tests/CharacterFixture.hpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicCharacterTests PRIVATE Cosmic::Content)
    cosmic_warnings(CosmicCharacterTests)
    add_test(NAME content.character COMMAND CosmicCharacterTests)
    set_tests_properties(content.character PROPERTIES LABELS "cpu;headless" TIMEOUT 90)
    add_executable(CosmicFbxMorphReference Tests/Content/FbxMorphReference.cpp)
    target_include_directories(CosmicFbxMorphReference SYSTEM PRIVATE "${yyjson_dir}")
    target_link_libraries(CosmicFbxMorphReference PRIVATE Cosmic::Content ufbx)
    cosmic_warnings(CosmicFbxMorphReference)
    add_dependencies(CosmicFbxMorphReference CosmicImport)
    add_test(NAME content.fbx-morph COMMAND "${CMAKE_COMMAND}"
        "-Dimporter=$<TARGET_FILE:CosmicImport>"
        "-Dreference=$<TARGET_FILE:CosmicFbxMorphReference>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Content/FbxMorphReference.cmake")
    add_test(NAME content.fbx-visibility COMMAND "${CMAKE_COMMAND}"
        "-Dimporter=$<TARGET_FILE:CosmicImport>"
        "-Dreference=$<TARGET_FILE:CosmicFbxMorphReference>"
        -DvisibilityOnly=ON -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Content/FbxMorphReference.cmake")
    set_tests_properties(content.fbx-morph content.fbx-visibility PROPERTIES LABELS "cpu;headless" TIMEOUT 90)
    if(TARGET CosmicHeadless)
        add_dependencies(CosmicHeadless CosmicFbxMorphReference)
    endif()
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
    add_executable(CosmicCompressedImageTests Tests/CompressedImages.cpp Tests/Content/TextureFixture.hpp)
    target_link_libraries(CosmicCompressedImageTests PRIVATE Cosmic::Content)
    cosmic_warnings(CosmicCompressedImageTests)
    add_test(NAME content.compressed-images COMMAND CosmicCompressedImageTests)
    set_tests_properties(content.compressed-images PROPERTIES LABELS "cpu;headless" TIMEOUT 90)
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
    Engine/Content/MaterialAnimation.h Engine/Content/MaterialSampling.h
    Engine/Content/MotionView.hpp Engine/Content/MotionView.cpp
    Engine/Content/CharacterScene.hpp Engine/Content/CharacterScene.cpp
    Engine/Content/RenderAssets.hpp Engine/Content/RenderAssets.cpp
    Engine/Content/ModelInteraction.hpp Engine/Content/ModelInteraction.cpp)
add_library(Cosmic::ContentRenderer ALIAS CosmicContentRenderer)
target_link_libraries(CosmicContentRenderer PUBLIC CosmicContent CosmicSceneRenderer CosmicCloth)
cosmic_warnings(CosmicContentRenderer)
if(COSMIC_BUILD_TESTS)
    add_executable(CosmicFbxLightReference Tests/Content/FbxLightReference.cpp)
    target_link_libraries(CosmicFbxLightReference PRIVATE Cosmic::ContentRenderer ufbx)
    cosmic_target_runtime(CosmicFbxLightReference)
    cosmic_warnings(CosmicFbxLightReference)
    add_dependencies(CosmicFbxLightReference CosmicImport)
    add_test(NAME content.fbx-lights COMMAND "${CMAKE_COMMAND}"
        "-Dimporter=$<TARGET_FILE:CosmicImport>"
        "-Dreference=$<TARGET_FILE:CosmicFbxLightReference>"
        -DlightsOnly=ON -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Content/FbxMorphReference.cmake")
    set_tests_properties(content.fbx-lights PROPERTIES LABELS "cpu;headless" TIMEOUT 90)
    add_executable(CosmicFbxMaterialReference Tests/Content/FbxMaterialReference.cpp)
    target_link_libraries(CosmicFbxMaterialReference PRIVATE Cosmic::ContentRenderer ufbx)
    cosmic_target_runtime(CosmicFbxMaterialReference)
    cosmic_warnings(CosmicFbxMaterialReference)
    add_dependencies(CosmicFbxMaterialReference CosmicImport)
    add_test(NAME content.fbx-materials COMMAND "${CMAKE_COMMAND}"
        "-Dimporter=$<TARGET_FILE:CosmicImport>"
        "-Dreference=$<TARGET_FILE:CosmicFbxMaterialReference>"
        -DmaterialsOnly=ON -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Content/FbxMorphReference.cmake")
    set_tests_properties(content.fbx-materials PROPERTIES LABELS "cpu;headless" TIMEOUT 90)
    add_executable(CosmicCharacterStudy Tools/CharacterStudy/Mica.cpp)
    target_link_libraries(CosmicCharacterStudy PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicCharacterStudy)
    cosmic_warnings(CosmicCharacterStudy)
    add_executable(CosmicCharacterViewTests Tests/CharacterView.cpp Tests/CharacterFixture.hpp Tests/ContentFixture.hpp
        Tests/ComponentCurves.hpp Tests/MaterialCurves.hpp Tests/NodeSwitches.hpp)
    target_link_libraries(CosmicCharacterViewTests PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicCharacterViewTests)
    cosmic_warnings(CosmicCharacterViewTests)
    add_test(NAME content.character-view COMMAND CosmicCharacterViewTests --cpu)
    set_tests_properties(content.character-view PROPERTIES LABELS "cpu;headless" TIMEOUT 90)
    add_test(NAME content.character-gpu COMMAND CosmicCharacterViewTests)
    add_test(NAME content.material-curves COMMAND CosmicCharacterViewTests --material-curves)
    add_test(NAME content.character-lighting COMMAND CosmicCharacterViewTests --rays)
    add_test(NAME content.character-chart-scale COMMAND CosmicCharacterViewTests --chart-scale --rays)
    add_test(NAME content.character-chart-sides COMMAND CosmicCharacterViewTests --chart-sides --rays)
    add_test(NAME content.character-projection COMMAND CosmicCharacterViewTests --projection)
    add_test(NAME content.character-projection-rays COMMAND CosmicCharacterViewTests --projection --rays)
    add_test(NAME content.character-instances COMMAND CosmicCharacterViewTests --instances)
    add_test(NAME content.character-instances-rays COMMAND CosmicCharacterViewTests --instances --rays)
    add_test(NAME content.character-instances-software COMMAND CosmicCharacterViewTests --instances --rays --software-rays)
    set_tests_properties(content.character-gpu content.character-lighting content.character-projection
        content.material-curves content.character-chart-scale content.character-chart-sides
        content.character-projection-rays content.character-instances content.character-instances-rays
        content.character-instances-software PROPERTIES LABELS "gpu;headless" TIMEOUT 180
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
    # These compare separately imported assets with independent renderer
    # lifetimes and can require several cold driver pipeline compilations.
    set_tests_properties(content.character-chart-scale content.character-chart-sides
        PROPERTIES TIMEOUT 480 RESOURCE_LOCK content_surface_device)
    add_executable(CosmicPrefetchTests Tests/Prefetch.cpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicPrefetchTests PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicPrefetchTests)
    cosmic_warnings(CosmicPrefetchTests)
    add_test(NAME content.prefetch-traced COMMAND CosmicPrefetchTests)
    add_test(NAME content.prefetch-large COMMAND CosmicPrefetchTests --large)
    set_tests_properties(content.prefetch-traced content.prefetch-large PROPERTIES LABELS "gpu;headless"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver" TIMEOUT 480)

    add_executable(CosmicStreamRendererTests Tests/StreamRenderer.cpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicStreamRendererTests PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicStreamRendererTests)
    cosmic_warnings(CosmicStreamRendererTests)
    add_test(NAME content.stream-gpu COMMAND CosmicStreamRendererTests)
    add_test(NAME content.stream-rays COMMAND CosmicStreamRendererTests --rays)
    add_test(NAME content.stream-window COMMAND CosmicStreamRendererTests --window)
    set_tests_properties(content.stream-window PROPERTIES LABELS "gpu;window" TIMEOUT 180
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
    set_tests_properties(content.stream-gpu content.stream-rays PROPERTIES LABELS "gpu;headless"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
    set_tests_properties(content.stream-gpu PROPERTIES TIMEOUT 180)
    # This run also transitions from an empty world to a traced one,
    # creates a separate forward renderer and activates a traced atlas
    # and emitters. Give cold driver pipeline compilation its own budget.
    set_tests_properties(content.stream-rays PROPERTIES TIMEOUT 480)
    add_executable(CosmicSurfaceFilmTests Tests/FilmRenderer.cpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicSurfaceFilmTests PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicSurfaceFilmTests)
    cosmic_warnings(CosmicSurfaceFilmTests)
    add_test(NAME content.film COMMAND CosmicSurfaceFilmTests)
    add_test(NAME content.film-rays COMMAND CosmicSurfaceFilmTests --rays)
    add_test(NAME content.film-software COMMAND CosmicSurfaceFilmTests --software)
    set_tests_properties(content.film content.film-rays content.film-software PROPERTIES
        LABELS "gpu;headless" TIMEOUT 600 ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")

    add_executable(CosmicOpticalTests Tests/MaterialOptics.cpp Tests/LinearCapture.hpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicOpticalTests PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicOpticalTests)
    cosmic_warnings(CosmicOpticalTests)
    add_test(NAME content.optical COMMAND CosmicOpticalTests)
    add_test(NAME content.optical-rays COMMAND CosmicOpticalTests --rays)
    add_test(NAME content.optical-software COMMAND CosmicOpticalTests --software)
    add_test(NAME content.optical-cache COMMAND CosmicOpticalTests --cache)
    set_tests_properties(content.optical content.optical-rays content.optical-software content.optical-cache PROPERTIES
        LABELS "gpu;headless" TIMEOUT 900 ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")

    add_executable(CosmicAttributeTests Tests/MaterialAttributes.cpp Tests/ContentFixture.hpp Tests/LinearCapture.hpp)
    target_link_libraries(CosmicAttributeTests PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicAttributeTests)
    cosmic_warnings(CosmicAttributeTests)
    add_test(NAME content.attributes COMMAND CosmicAttributeTests)
    add_test(NAME content.attributes-rays COMMAND CosmicAttributeTests --rays)
    add_test(NAME content.attributes-software COMMAND CosmicAttributeTests --software)
    set_tests_properties(content.attributes content.attributes-rays content.attributes-software PROPERTIES
        LABELS "gpu;headless" TIMEOUT 480 RESOURCE_LOCK content_surface_device
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")

    add_executable(CosmicNativeEditTests Tests/NativeTextureEdits.cpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicNativeEditTests PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicNativeEditTests)
    cosmic_warnings(CosmicNativeEditTests)
    add_test(NAME content.native-edits COMMAND CosmicNativeEditTests)
    set_tests_properties(content.native-edits PROPERTIES LABELS "gpu;headless" TIMEOUT 180
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")

    add_executable(CosmicContentRendererTests Tests/ContentRenderer.cpp Tests/ContentFixture.hpp
        Tests/Content/ManyMaterials.hpp Tests/Content/CompressedRenderer.hpp Tests/Content/PrimitiveRenderer.hpp Tests/Content/DirectionalRenderer.hpp Tests/Content/TextureFixture.hpp)
    add_executable(CosmicMeshMotionTests Tests/MeshMotion.cpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicMeshMotionTests PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicMeshMotionTests)
    cosmic_warnings(CosmicMeshMotionTests)
    add_test(NAME content.mesh-motion COMMAND CosmicMeshMotionTests)
    set_tests_properties(content.mesh-motion PROPERTIES LABELS "cpu")
    add_executable(CosmicParticleTests Tests/Particles.cpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicParticleTests PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicParticleTests)
    cosmic_warnings(CosmicParticleTests)
    add_test(NAME content.particle-schedule COMMAND CosmicParticleTests --schedule)
    set_tests_properties(content.particle-schedule PROPERTIES LABELS "cpu")
    add_test(NAME content.particles COMMAND CosmicParticleTests)
    set_tests_properties(content.particles PROPERTIES LABELS "gpu;headless" TIMEOUT 480
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
    add_executable(CosmicPanoramaTests Tests/Panorama.cpp Tests/ContentFixture.hpp)
    target_link_libraries(CosmicPanoramaTests PRIVATE Cosmic::ContentRenderer CosmicPanorama)
    cosmic_target_runtime(CosmicPanoramaTests)
    cosmic_warnings(CosmicPanoramaTests)
    add_test(NAME content.panorama COMMAND CosmicPanoramaTests)
    set_tests_properties(content.panorama PROPERTIES LABELS "gpu;headless" TIMEOUT 480
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
    target_link_libraries(CosmicContentRendererTests PRIVATE Cosmic::ContentRenderer)
    cosmic_target_runtime(CosmicContentRendererTests)
    cosmic_warnings(CosmicContentRendererTests)
    add_test(NAME content.reload COMMAND CosmicContentRendererTests)
    add_test(NAME content.reload-rays COMMAND CosmicContentRendererTests 4 --rays --audit)
    add_test(NAME content.reload-software COMMAND CosmicContentRendererTests 4 --software --audit)
    add_test(NAME content.residency COMMAND CosmicContentRendererTests --residency)
    add_test(NAME content.many-materials COMMAND CosmicContentRendererTests --many-materials)
    add_test(NAME content.native-precision COMMAND CosmicContentRendererTests --native-precision)
    add_test(NAME content.native-detail COMMAND CosmicContentRendererTests --native-detail)
    add_test(NAME content.directional COMMAND CosmicContentRendererTests --directional)
    add_test(NAME content.primitive-modes COMMAND CosmicContentRendererTests --primitive-modes)
    add_test(NAME content.native-codecs COMMAND CosmicContentRendererTests --native-codecs)
    add_test(NAME content.specular COMMAND CosmicContentRendererTests --specular)
    add_test(NAME content.specular-rays COMMAND CosmicContentRendererTests --specular-rays)
    set_tests_properties(content.many-materials content.native-detail content.native-precision content.native-codecs content.primitive-modes content.directional
        content.specular content.specular-rays PROPERTIES
        LABELS "gpu;headless" TIMEOUT 480
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
    # Each camera path compiles distinct cold pipelines for all four surface fixtures.
    foreach(path IN ITEMS forward gbuffer visibility)
        add_test(NAME content.surface-${path} COMMAND CosmicContentRendererTests --surface ${path})
        set_tests_properties(content.surface-${path} PROPERTIES LABELS "gpu;headless" TIMEOUT 180
            RESOURCE_LOCK content_surface_device
            ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
    endforeach()
    add_test(NAME content.surface-rays COMMAND CosmicContentRendererTests --surface-rays)
    set_tests_properties(content.reload content.reload-rays content.reload-software content.residency content.surface-rays PROPERTIES LABELS "gpu;headless" TIMEOUT 180
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
    # Match the cold driver allowance for the ray pipelines in content.stream-rays.
    set_tests_properties(content.surface-rays content.reload-rays content.reload-software PROPERTIES TIMEOUT 480)
endif()
