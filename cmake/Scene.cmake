# Only the authored scene format needs JSON. Build the two upstream files
# into the scene library so the installed SDK has no parser dependency.
set(yyjson_dir "${CMAKE_CURRENT_BINARY_DIR}/yyjson-0.13.0")
file(MAKE_DIRECTORY "${yyjson_dir}")
function(cosmic_scene_source path hash)
    get_filename_component(name "${path}" NAME)
    file(DOWNLOAD "https://raw.githubusercontent.com/ibireme/yyjson/0.13.0/${path}"
        "${yyjson_dir}/${name}" EXPECTED_HASH "SHA256=${hash}" TLS_VERIFY ON)
endfunction()
cosmic_scene_source(src/yyjson.c d2d58ef0a3b2267862dc363832c4f3185fd375aea933d5d3419d1a940d6ece2e)
cosmic_scene_source(src/yyjson.h ef803cda5c06b8962face6dfa39c3284b3bcf3e73f4d7317664690cc779679ca)
cosmic_scene_source(LICENSE 45e384d3d52c73cba3a64d6e6c25d47cd738cd8a55c30629e3201046eda62947)

add_library(CosmicScene STATIC
    Engine/Scene/TransformGraph.hpp Engine/Scene/TransformGraph.cpp Engine/Scene/PoseStream.h
    Engine/Scene/Document.hpp Engine/Scene/Document.cpp Engine/Scene/Json.h Engine/Scene/AssetIds.hpp
    Engine/Core/RigidBody.h Engine/Core/BodyRules.hpp
    Engine/Scene/Body.hpp Engine/Scene/Body.cpp
    Engine/Scene/ScriptFields.cpp
    Engine/Scene/Prefab.hpp Engine/Scene/Prefab.cpp Engine/Scene/BranchCopy.h
    Engine/Scene/AssetCatalog.hpp Engine/Scene/AssetCatalog.cpp Engine/Scene/VisualBounds.hpp
    Engine/Scene/VisualBoundsIndex.hpp
    Engine/Scene/Session.hpp Engine/Scene/Session.cpp Engine/Scene/ScriptSchema.cpp
    Engine/Scene/OutlineHistory.cpp Engine/Scene/PlayPopulation.cpp
    Engine/Scene/SceneFile.hpp Engine/Scene/SceneFile.cpp
    Engine/Scene/Level.hpp Engine/Scene/Level.cpp
    Engine/Platform/PublishFile.hpp Engine/Platform/PublishFile.cpp
    "${yyjson_dir}/yyjson.c")
add_library(Cosmic::Scene ALIAS CosmicScene)
target_link_libraries(CosmicScene PUBLIC CosmicCore "$<BUILD_INTERFACE:glm::glm>")
target_include_directories(CosmicScene SYSTEM PRIVATE "${yyjson_dir}")
target_compile_definitions(CosmicScene PUBLIC GLM_FORCE_DEPTH_ZERO_TO_ONE)
set_property(TARGET CosmicScene PROPERTY COSMIC_JSON_LICENSE "${yyjson_dir}/LICENSE")
cosmic_warnings(CosmicScene)

option(COSMIC_MANAGED "Build the optional native bridge for .NET scene tools and scripts" OFF)
if(COSMIC_MANAGED)
    if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
        message(FATAL_ERROR "The current managed scene bridge requires a 64-bit target.")
    endif()
    set_target_properties(CosmicCore CosmicScene CosmicAudio PROPERTIES POSITION_INDEPENDENT_CODE ON)
    add_library(CosmicNative SHARED Engine/Managed/Runtime.h Engine/Managed/Runtime.cpp Engine/Managed/Play.hpp Engine/Managed/PrefabBridge.h
        Engine/Managed/ScriptABI.h Engine/Managed/ScriptWorld.hpp Engine/Managed/ScriptWorld.cpp)
    target_sources(CosmicNative PRIVATE Engine/Managed/SaveBridge.h Engine/Managed/SaveBridge.cpp)
    target_sources(CosmicNative PRIVATE Engine/Managed/AudioBridge.h Engine/Managed/AudioBridge.cpp)
    target_link_libraries(CosmicNative PRIVATE Cosmic::Scene Cosmic::Storage Cosmic::Audio)
    cosmic_warnings(CosmicNative)
endif()

if(COSMIC_BUILD_SAMPLES)
    function(cosmic_scene_test name source)
        add_executable(Cosmic${source}Tests Tests/${source}.cpp)
        target_link_libraries(Cosmic${source}Tests PRIVATE Cosmic::Scene)
        cosmic_warnings(Cosmic${source}Tests)
        add_test(NAME scene.${name} COMMAND Cosmic${source}Tests ${ARGN})
        set_tests_properties(scene.${name} PROPERTIES TIMEOUT 60 LABELS cpu)
    endfunction()
    cosmic_scene_test(transforms TransformGraph)
    add_executable(CosmicMeasureTransforms Tools/MeasureTransforms.cpp)
    target_link_libraries(CosmicMeasureTransforms PRIVATE Cosmic::Scene)
    cosmic_warnings(CosmicMeasureTransforms)
    add_test(NAME scene.motion COMMAND CosmicMeasureTransforms --check)
    set_tests_properties(scene.motion PROPERTIES LABELS cpu TIMEOUT 120)
    add_executable(CosmicMeasurePrefabs Tools/MeasurePrefabs.cpp)
    target_link_libraries(CosmicMeasurePrefabs PRIVATE Cosmic::Scene)
    cosmic_warnings(CosmicMeasurePrefabs)
    add_test(NAME scene.prefabEdits COMMAND CosmicMeasurePrefabs --check)
    set_tests_properties(scene.prefabEdits PROPERTIES LABELS cpu TIMEOUT 120)
    cosmic_scene_test(document SceneDocument)
    cosmic_scene_test(session SceneSession)
    cosmic_scene_test(level SceneLevel)
    cosmic_scene_test(population ScenePopulation)
    set_tests_properties(scene.population PROPERTIES TIMEOUT 120)
    cosmic_scene_test(prefabs ScenePrefabs)
    cosmic_scene_test(bodies SceneBodies)
    cosmic_scene_test(settings SceneSettings)
    cosmic_scene_test(groups SceneGroups)
    cosmic_scene_test(bounds SceneBounds)
    cosmic_scene_test(migrations SceneMigrations)
    cosmic_scene_test(timeline SceneTimeline)
    cosmic_scene_test(fields ScriptFields)
    cosmic_scene_test(scripts ScriptAllocations)
    target_sources(CosmicScriptAllocationsTests PRIVATE Engine/Managed/ScriptWorld.cpp)
    # Pass a real Unicode path through the command line even when the
    # engine checkout is ASCII. The C bridge receives the path as UTF-8.
    set(orbit_fixture "${CMAKE_CURRENT_BINARY_DIR}/TestData/Orbit Ω")
    configure_file(Managed/Orbit/Orbit.assets.json "${orbit_fixture}/Orbit.assets.json" COPYONLY)
    cosmic_scene_test(catalog SceneCatalog "${orbit_fixture}/Orbit.assets.json")
    if(COSMIC_MANAGED)
        add_executable(CosmicGameOverlayTests Tests/GameOverlay.cpp)
        target_link_libraries(CosmicGameOverlayTests PRIVATE Cosmic::Scene Cosmic::Canvas)
        cosmic_warnings(CosmicGameOverlayTests)
        add_test(NAME ui.overlay COMMAND CosmicGameOverlayTests)
        set_tests_properties(ui.overlay PROPERTIES TIMEOUT 60 LABELS "cpu;headless")

        # Exercise the actual DLL boundary without requiring the .NET SDK.
        add_executable(CosmicScriptBridgeTests Tests/ScriptBridge.c)
        target_compile_features(CosmicScriptBridgeTests PRIVATE c_std_17)
        target_include_directories(CosmicScriptBridgeTests PRIVATE Engine)
        target_link_libraries(CosmicScriptBridgeTests PRIVATE CosmicNative)
        cosmic_warnings(CosmicScriptBridgeTests)
        configure_file(Managed/Orbit/Orbit.scene.json "${orbit_fixture}/Orbit.scene.json" COPYONLY)
        add_test(NAME scene.bridge COMMAND CosmicScriptBridgeTests "${orbit_fixture}/Orbit.scene.json")
        set_tests_properties(scene.bridge PROPERTIES TIMEOUT 60 LABELS cpu)
        add_executable(CosmicSaveBridgeTests Tests/SaveBridge.c)
        target_compile_features(CosmicSaveBridgeTests PRIVATE c_std_17)
        target_include_directories(CosmicSaveBridgeTests PRIVATE Engine)
        target_link_libraries(CosmicSaveBridgeTests PRIVATE CosmicNative)
        cosmic_warnings(CosmicSaveBridgeTests)
        add_test(NAME storage.bridge COMMAND ${CMAKE_COMMAND} "-DAPP=$<TARGET_FILE:CosmicSaveBridgeTests>"
            -DBRIDGE=ON -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/RestartSave.cmake")
        add_executable(CosmicAudioBridgeTests Tests/AudioBridge.c)
        target_compile_features(CosmicAudioBridgeTests PRIVATE c_std_17)
        target_include_directories(CosmicAudioBridgeTests PRIVATE Engine)
        target_link_libraries(CosmicAudioBridgeTests PRIVATE CosmicNative)
        cosmic_warnings(CosmicAudioBridgeTests)
        add_test(NAME audio.bridge COMMAND CosmicAudioBridgeTests)
        set_tests_properties(audio.bridge PROPERTIES LABELS "cpu;headless" TIMEOUT 60)
        set_tests_properties(storage.bridge PROPERTIES LABELS "cpu;headless" TIMEOUT 60)
    endif()
endif()

if(COSMIC_SCENE_ONLY)
    return()
endif()
add_library(CosmicSceneRenderer STATIC Engine/Scene/Publication.hpp Engine/Scene/Publication.cpp)
add_library(Cosmic::SceneRenderer ALIAS CosmicSceneRenderer)
target_link_libraries(CosmicSceneRenderer PUBLIC CosmicScene CosmicRenderer)
cosmic_warnings(CosmicSceneRenderer)

if(COSMIC_BUILD_SAMPLES)
    cosmic_scene_test(publication ScenePublication)
    target_link_libraries(CosmicScenePublicationTests PRIVATE Cosmic::SceneRenderer)
    cosmic_target_runtime(CosmicScenePublicationTests)
    add_test(NAME scene.picking COMMAND CosmicScenePublicationTests --gpu)
    set_tests_properties(scene.picking PROPERTIES LABELS "gpu;headless" TIMEOUT 120
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
    foreach(backend IN ITEMS raster software automatic)
        add_test(NAME scene.visibility.${backend} COMMAND CosmicScenePublicationTests --visibility ${backend})
        set_tests_properties(scene.visibility.${backend} PROPERTIES LABELS "gpu;headless" TIMEOUT 180
            ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
    endforeach()
    if(COSMIC_SPONZA)
        add_test(NAME scene.sponza COMMAND CosmicScenePublicationTests
            --sponza "${CMAKE_CURRENT_BINARY_DIR}/Assets/Sponza.cscene")
        set_tests_properties(scene.sponza PROPERTIES TIMEOUT 60 LABELS cpu)
    endif()
endif()
