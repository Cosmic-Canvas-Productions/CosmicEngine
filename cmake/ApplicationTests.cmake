# Sample-independent application tests are also available without the demos.
add_executable(CosmicApplicationTests Tests/Application.cpp)
target_link_libraries(CosmicApplicationTests PRIVATE Cosmic::Application)
cosmic_warnings(CosmicApplicationTests)
add_executable(CosmicControlTests Tests/Controls.cpp)
target_link_libraries(CosmicControlTests PRIVATE Cosmic::Application)
cosmic_warnings(CosmicControlTests)
add_test(NAME application.controls COMMAND CosmicControlTests)
set_tests_properties(application.controls PROPERTIES LABELS window TIMEOUT 30)
# The installed SDK reuses Controls.cpp. Keep the editor's private input
# bridge and its ABI out of that consumer and exercise it independently.
if(WIN32)
    add_executable(CosmicStudioControllerTests Tests/StudioControllers.cpp)
    target_link_libraries(CosmicStudioControllerTests PRIVATE Cosmic::Application)
    cosmic_warnings(CosmicStudioControllerTests)
    add_test(NAME studio.controllers COMMAND CosmicStudioControllerTests)
    set_tests_properties(studio.controllers PROPERTIES LABELS "studio;window" TIMEOUT 30)
endif()
add_executable(CosmicMeasureCore Tools/MeasureCore.cpp)
target_link_libraries(CosmicMeasureCore PRIVATE Cosmic::Application)
cosmic_warnings(CosmicMeasureCore)
add_executable(CosmicRecorderTests Tests/BenchmarkRecorder.cpp)
target_link_libraries(CosmicRecorderTests PRIVATE Cosmic::Diagnostics)
cosmic_warnings(CosmicRecorderTests)
add_test(NAME performance.recorder COMMAND CosmicRecorderTests)
set_tests_properties(performance.recorder PROPERTIES LABELS "cpu;headless;performance" TIMEOUT 30)
add_test(NAME application.lifecycle COMMAND CosmicApplicationTests)
add_test(NAME application.window COMMAND CosmicApplicationTests --window)
set_tests_properties(application.lifecycle PROPERTIES LABELS "cpu;headless" TIMEOUT 30
    ENVIRONMENT "SDL_VIDEO_DRIVER=invalid-driver")
set_tests_properties(application.window PROPERTIES LABELS window TIMEOUT 30)

if(WIN32)
    add_executable(CosmicCanvasGraphicsTests Tests/CanvasGraphics.cpp)
    target_link_libraries(CosmicCanvasGraphicsTests PRIVATE CosmicRenderer)
    cosmic_warnings(CosmicCanvasGraphicsTests)
    add_test(NAME ui.graphics COMMAND CosmicCanvasGraphicsTests)
    set_tests_properties(ui.graphics PROPERTIES TIMEOUT 180 LABELS "gpu;headless"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
endif()

add_executable(CosmicStandardTests Tests/Standard.cpp Tests/Lightwell.cpp Tests/Picking.cpp Tests/Pressure.cpp Tests/Viewports.cpp Tests/TextureStreaming.cpp Tests/Spotlights.cpp
    Tests/NearEmitters.cpp Tests/NormalFrames.cpp Tests/SoftwareTraversal.cpp Tests/TraceFailure.cpp)
target_link_libraries(CosmicStandardTests PRIVATE CosmicRenderer SDL3::SDL3 CosmicSpirvReflect)
if(MSVC)
    target_link_options(CosmicStandardTests PRIVATE "/MAP:$<TARGET_FILE_DIR:CosmicStandardTests>/CosmicStandardTests.map")
endif()
add_executable(CosmicClothTests Tests/Cloth.cpp)
target_link_libraries(CosmicClothTests PRIVATE CosmicCloth)
add_executable(CosmicGraphTests Tests/RenderGraph.cpp Tests/SurfaceRefresh.cpp Tests/Deformation.cpp Tests/Skinning.cpp Tests/FaultTracker.cpp)
if(COSMIC_BUILD_SAMPLES)
    target_sources(CosmicGraphTests PRIVATE Tests/SunClock.cpp)
    target_compile_definitions(CosmicGraphTests PRIVATE COSMIC_TEST_SAMPLE_DAYLIGHT)
endif()
target_link_libraries(CosmicGraphTests PRIVATE CosmicRenderer Vulkan::Headers GPUOpen::VulkanMemoryAllocator)
add_executable(CosmicSceneTests Tests/RenderScene.cpp Tests/SceneExtraction.cpp Tests/Film.cpp Tests/Hierarchy.cpp Tests/DeferredImages.cpp Tests/Display.cpp)
target_link_libraries(CosmicSceneTests PRIVATE CosmicRenderer CosmicCloth SDL3::SDL3)
add_test(NAME simulation.cloth COMMAND CosmicClothTests)
# Exercise the exact Slang helpers without sending deliberately invalid
# inputs to a device. The C++ target uses the same compiler as the shaders.
set(ray_domain_header "${CMAKE_CURRENT_BINARY_DIR}/RayDomainChecks.hpp")
add_custom_command(OUTPUT "${ray_domain_header}"
    COMMAND "${SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/Tests/RayDomainChecks.slang"
        -I "${CMAKE_CURRENT_SOURCE_DIR}/Engine/Renderer" -entry checkCS -target cpp -o "${ray_domain_header}"
    DEPENDS Tests/RayDomainChecks.slang Engine/Renderer/RayDomain.slang
        Engine/Renderer/TextureSampling.slang "${SLANGC}" VERBATIM)
add_executable(CosmicRayDomainTests Tests/RayDomain.cpp "${ray_domain_header}")
target_compile_features(CosmicRayDomainTests PRIVATE cxx_std_17)
target_include_directories(CosmicRayDomainTests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME renderer.ray-domain COMMAND CosmicRayDomainTests)
set_tests_properties(renderer.ray-domain PROPERTIES LABELS "cpu;headless" TIMEOUT 30)
add_custom_target(CosmicRendererChecks DEPENDS CosmicGraphTests CosmicSceneTests CosmicRecorderTests
    CosmicStandardTests CosmicRayDomainTests)
add_test(NAME renderer.graph COMMAND CosmicGraphTests)
add_test(NAME renderer.standard COMMAND CosmicStandardTests)
add_test(NAME renderer.scene COMMAND CosmicSceneTests)
add_test(NAME renderer.restart.headless COMMAND CosmicStandardTests --check-restart)
add_test(NAME renderer.headless COMMAND CosmicStandardTests --check-headless)
set_tests_properties(renderer.restart.headless renderer.headless PROPERTIES TIMEOUT 360 LABELS "gpu;headless"
    ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
set_tests_properties(simulation.cloth renderer.graph renderer.standard renderer.scene PROPERTIES LABELS cpu)
foreach(target CosmicStandardTests CosmicClothTests CosmicGraphTests CosmicSceneTests)
    cosmic_warnings(${target})
endforeach()
