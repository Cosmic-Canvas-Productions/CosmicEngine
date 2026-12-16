cmake_minimum_required(VERSION 3.28)
project(CosmicEngine VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_EXTENSIONS OFF)
if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
option(COSMIC_BUILD_SAMPLES "Build Cosmic samples and regression tests" ${PROJECT_IS_TOP_LEVEL})
option(COSMIC_CORE_ONLY "Build the CPU core and its tests without SDKs, graphics or window dependencies" OFF)
option(COSMIC_SCENE_ONLY "Build the CPU core and scene libraries with GLM and yyjson, without graphics or SDL" OFF)
if(COSMIC_CORE_ONLY AND COSMIC_SCENE_ONLY)
    message(FATAL_ERROR "Select either COSMIC_CORE_ONLY or COSMIC_SCENE_ONLY in a separate build directory.")
endif()
include(cmake/Core.cmake)
include(cmake/Audio.cmake)
include(cmake/Canvas.cmake)
if(COSMIC_CORE_ONLY)
    return()
endif()
if(COSMIC_SCENE_ONLY)
    include(cmake/Dependencies.cmake)
    include(cmake/Animation.cmake)
    include(cmake/Scene.cmake)
    option(COSMIC_CONTENT "Build the CPU glTF importer and cooker alongside the scene tools" OFF)
    option(COSMIC_STORAGE "Build the CPU gameplay save library with the scene tools" OFF)
    if(COSMIC_STORAGE OR COSMIC_CONTENT OR COSMIC_MANAGED)
        include(cmake/Storage.cmake)
    endif()
    if(COSMIC_CONTENT OR COSMIC_MANAGED)
        include(cmake/Content.cmake)
    endif()
    return()
endif()

find_package(Vulkan 1.3 REQUIRED)
find_program(SLANGC slangc HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)
set(SPONZA_DIR "${CMAKE_SOURCE_DIR}/ArtExamples/main_sponza")
set(SPONZA_FBX "${SPONZA_DIR}/NewSponza_Main_Yup_003.fbx")
option(COSMIC_SPONZA "Import the local Sponza scene and use it as the default" ${COSMIC_BUILD_SAMPLES})
if(NOT COSMIC_BUILD_SAMPLES)
    set(COSMIC_SPONZA OFF)
endif()
include(cmake/Dependencies.cmake)

add_library(CosmicApplication STATIC
    Engine/Application/Application.hpp Engine/Application/Application.cpp
    Engine/Platform/Controls.hpp Engine/Platform/Controls.cpp
    Engine/Platform/Input.hpp Engine/Platform/SDLPlatform.hpp Engine/Platform/SDLPlatform.cpp)
add_library(Cosmic::Application ALIAS CosmicApplication)
target_link_libraries(CosmicApplication PUBLIC CosmicCore "$<BUILD_INTERFACE:SDL3::SDL3>")

add_library(CosmicAudioOutput STATIC Engine/Audio/Output.hpp Engine/Audio/Output.cpp)
add_library(Cosmic::AudioOutput ALIAS CosmicAudioOutput)
target_link_libraries(CosmicAudioOutput PUBLIC Cosmic::Audio "$<BUILD_INTERFACE:SDL3::SDL3>")
cosmic_warnings(CosmicAudioOutput)
if(COSMIC_BUILD_SAMPLES)
    cosmic_audio_test(CosmicOutputTests audio.output Tests/AudioOutput.cpp)
    target_link_libraries(CosmicOutputTests PRIVATE Cosmic::AudioOutput)
endif()
cosmic_warnings(CosmicApplication)

# Embed each SPIR-V entry point. The executable can run from any directory.
function(cosmic_variant target source entry symbol definitions)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/shaders/${symbol}.h")
    set(deps "${CMAKE_CURRENT_BINARY_DIR}/shaders/${symbol}.d")
    add_custom_command(OUTPUT "${output}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        COMMAND "${SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/${source}"
            -I "${CMAKE_CURRENT_SOURCE_DIR}/Engine/Renderer"
            -entry ${entry} -target spirv -profile spirv_1_5 -matrix-layout-column-major -default-image-format-unknown
            ${definitions} -source-embed-style u32 -source-embed-name ${symbol} -o "${output}"
            -depfile "${deps}"
        # Slang leaves identical outputs untouched. Mark a successful compile
        # as current so unrelated future builds do not repeat it.
        COMMAND ${CMAKE_COMMAND} -E touch_nocreate "${output}"
        DEPFILE "${deps}"
        DEPENDS "${source}" "${SLANGC}" ${ARGN}
        VERBATIM)
    target_sources(${target} PRIVATE "${output}")
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/shaders")
endfunction()

function(cosmic_ray_variant target source entry symbol definitions)
    cosmic_variant(${target} ${source} ${entry} ${symbol}
        "-DCOSMIC_RAY_QUERY=1;-capability;spvRayQueryKHR;${definitions}" ${ARGN})
    if(entry STREQUAL "referencePS")
        set(entry referenceCS)
    endif()
    # Software card kernels inline the entire two-level tree walk at
    # every visibility site. Remove dead paths before driver compilation.
    if(entry STREQUAL "surfaceCS")
        list(APPEND definitions -O2)
    endif()
    cosmic_variant(${target} ${source} ${entry} sw${symbol}
        "-DCOSMIC_RAY_QUERY=1;-DCOSMIC_SOFTWARE=1;${definitions}" ${ARGN}
        Engine/Renderer/SoftwareTrace.slang Engine/Renderer/GeometryStreams.slang)
endfunction()

function(cosmic_shader target source entry)
    cosmic_variant(${target} ${source} ${entry} ${entry} "" ${ARGN})
endfunction()


add_library(CosmicSurfaces STATIC Engine/Assets/SurfaceAtlas.cpp Engine/Assets/SurfaceAtlas.hpp
    Engine/Assets/TriangleHierarchy.cpp Engine/Assets/TriangleHierarchy.hpp
    Engine/Assets/BlockLayout.hpp Engine/Assets/TextureBlocks.hpp Engine/Assets/TextureBlocks.cpp
    Engine/Assets/TextureMips.cpp Engine/Assets/TextureMips.hpp
    Engine/Assets/TextureTail.cpp Engine/Assets/TextureTail.hpp)
target_compile_features(CosmicSurfaces PUBLIC cxx_std_23)
target_link_libraries(CosmicSurfaces PUBLIC "$<BUILD_INTERFACE:glm::glm>")
target_include_directories(CosmicSurfaces PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/Engine>" "$<INSTALL_INTERFACE:include>")

add_library(CosmicCloth STATIC Engine/Simulation/Cloth.cpp Engine/Simulation/Cloth.hpp)
target_compile_features(CosmicCloth PUBLIC cxx_std_23)
target_link_libraries(CosmicCloth PUBLIC "$<BUILD_INTERFACE:glm::glm>")
target_include_directories(CosmicCloth PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/Engine>" "$<INSTALL_INTERFACE:include>")

add_executable(BakeResponse Tools/BakeResponse.cpp)
target_link_libraries(BakeResponse PRIVATE CosmicCore glm::glm)
set(RESPONSE_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(RESPONSE_HEADER "${RESPONSE_DIR}/SurfaceResponse.hpp")
add_custom_command(OUTPUT "${RESPONSE_HEADER}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${RESPONSE_DIR}"
    COMMAND BakeResponse "${RESPONSE_HEADER}"
    DEPENDS BakeResponse
    COMMENT "Integrating GGX and textile response" VERBATIM)
add_custom_target(CosmicResponse DEPENDS "${RESPONSE_HEADER}")

add_library(CosmicRenderer STATIC
    Engine/Assets/Environment.hpp
    Engine/Assets/Environment.cpp
    Engine/Renderer/RenderGraph.hpp
    Engine/Renderer/RenderGraph.cpp
    Engine/Renderer/ImageStorage.cpp
    Engine/Renderer/SurfaceRefresh.cpp
    Engine/Renderer/SurfaceLayers.cpp
    Engine/Renderer/TextureStreaming.hpp
    Engine/Renderer/TextureQueue.cpp
    Engine/Renderer/TextureQueue.hpp
    Engine/Renderer/Deformation.cpp
    Engine/Renderer/Deformation.hpp
    Engine/Renderer/Skinning.cpp
    Engine/Renderer/Skinning.hpp
    Engine/Renderer/Renderer.hpp
    Engine/Renderer/RendererRestart.hpp
    Engine/Renderer/RendererRestart.cpp
    Engine/Assets/Material.hpp
    Engine/Renderer/Standard.hpp
    Engine/Renderer/Standard.cpp
    Engine/Renderer/StandardModel.cpp
    Engine/Renderer/StandardModel.hpp
    Engine/Renderer/Film.cpp
    Engine/Renderer/Film.hpp
    Engine/Renderer/Lighting.cpp
    Engine/Renderer/Emitters.cpp
    Engine/Renderer/Camera.hpp
    Engine/Renderer/Camera.cpp
    Engine/Renderer/EmitterProjection.hpp
    Engine/Renderer/EmitterProjection.cpp
    Engine/Renderer/Atmosphere.hpp
    Engine/Renderer/Atmosphere.cpp
    Engine/Renderer/Solar.hpp
    Engine/Renderer/Solar.cpp
    Engine/Renderer/Vulkan/Sky.hpp
    Engine/Renderer/Vulkan/Sky.cpp
    Engine/Renderer/Lighting.hpp
    Engine/Renderer/OpenEXR.hpp
    Engine/Renderer/OpenEXR.cpp
    Engine/Renderer/RenderScene.hpp
    Engine/Renderer/RenderScene.cpp
    Engine/Renderer/SceneExtraction.cpp
    Engine/Renderer/Pose.cpp
    Engine/Renderer/Visibility.hpp
    Engine/Renderer/Visibility.cpp
    Engine/Renderer/Vulkan/Device.hpp
    Engine/Renderer/Vulkan/Device.cpp
    Engine/Renderer/Vulkan/FaultTracker.hpp
    Engine/Renderer/Vulkan/FaultTracker.cpp
    Engine/Renderer/Vulkan/TargetBatch.cpp
    Engine/Renderer/Vulkan/Deferred.hpp
    Engine/Renderer/Vulkan/Deferred.cpp
    Engine/Renderer/Vulkan/AmbientOcclusion.hpp
    Engine/Renderer/Vulkan/AmbientOcclusion.cpp
    Engine/Renderer/Vulkan/Fullscreen.hpp
    Engine/Renderer/Vulkan/Fullscreen.cpp
    Engine/Renderer/Vulkan/CanvasPass.cpp
    Engine/Renderer/Vulkan/CanvasPass.hpp
    Engine/Renderer/Vulkan/PathTracer.hpp
    Engine/Renderer/Vulkan/PathTracer.cpp
    Engine/Renderer/Vulkan/SurfaceCache.hpp
    Engine/Renderer/Vulkan/SurfaceCache.cpp
    Engine/Renderer/Vulkan/RayQueue.cpp
    Engine/Renderer/Vulkan/RayQueue.hpp
    Engine/Renderer/Vulkan/LightingFilter.cpp
    Engine/Renderer/Vulkan/LightingFilter.hpp
    Engine/Renderer/Vulkan/TemporalAA.hpp
    Engine/Renderer/Vulkan/TemporalAA.cpp
    Engine/Renderer/Vulkan/Metering.hpp
    Engine/Renderer/Vulkan/Metering.cpp
    Engine/Renderer/Vulkan/ExposureGrid.cpp
    Engine/Renderer/Vulkan/ExposureGrid.hpp
    Engine/Renderer/Vulkan/Optics.hpp
    Engine/Renderer/Vulkan/MotionBlur.hpp
    Engine/Renderer/Vulkan/MotionBlur.cpp
    Engine/Renderer/Vulkan/Defocus.hpp
    Engine/Renderer/Vulkan/Defocus.cpp
    Engine/Renderer/Vulkan/Optics.cpp
    Engine/Renderer/Vulkan/Volumetrics.hpp
    Engine/Renderer/Vulkan/Volumetrics.cpp
    Engine/Renderer/Vulkan/FrameGraph.hpp
    Engine/Renderer/Vulkan/FrameGraph.cpp
    Engine/Renderer/Vulkan/Geometry.cpp
    Engine/Renderer/Vulkan/DeformationStream.hpp
    Engine/Renderer/Vulkan/DeformationStream.cpp
    Engine/Renderer/Vulkan/Indirect.hpp
    Engine/Renderer/Vulkan/Indirect.cpp
    Engine/Renderer/Vulkan/SceneBuffers.hpp
    Engine/Renderer/Vulkan/SceneBuffers.cpp
    Engine/Renderer/Vulkan/PassProfiler.hpp
    Engine/Renderer/Vulkan/PassProfiler.cpp
    Engine/Renderer/Vulkan/Picking.cpp
    Engine/Renderer/Vulkan/TextureFeedback.cpp Engine/Renderer/Vulkan/TextureFeedback.hpp
    Engine/Renderer/Vulkan/DecalHistory.cpp Engine/Renderer/Vulkan/DecalHistory.hpp
    Engine/Renderer/Vulkan/Materials.cpp
    Engine/Renderer/Vulkan/PipelineCache.cpp
    Engine/Renderer/Vulkan/PipelineBatch.cpp
    Engine/Renderer/Vulkan/Pipeline.cpp
    Engine/Renderer/Vulkan/Renderer.cpp
    Engine/Renderer/Vulkan/Presentation.cpp
    Engine/Renderer/Vulkan/PresentationClock.cpp
    Engine/Renderer/Vulkan/RayScene.cpp
    Engine/Renderer/Vulkan/RayScene.hpp
    Engine/Renderer/Vulkan/SoftwareWorld.cpp
    Engine/Renderer/Vulkan/SoftwareWorld.hpp
    Engine/Renderer/Vulkan/Allocator.cpp)
add_dependencies(CosmicRenderer CosmicResponse)
target_include_directories(CosmicRenderer PRIVATE "${RESPONSE_DIR}")
target_link_libraries(CosmicRenderer PUBLIC CosmicSurfaces)
target_include_directories(CosmicRenderer PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/Engine>" "$<INSTALL_INTERFACE:include>")
target_compile_features(CosmicRenderer PUBLIC cxx_std_23)
target_compile_definitions(CosmicRenderer PUBLIC GLM_FORCE_DEPTH_ZERO_TO_ONE)
target_link_libraries(CosmicRenderer PUBLIC CosmicCore CosmicCanvas
    PRIVATE CosmicSpirvReflect "$<BUILD_INTERFACE:Vulkan::Vulkan;GPUOpen::VulkanMemoryAllocator;SDL3::SDL3>"
    "$<INSTALL_INTERFACE:Cosmic::Vulkan;Cosmic::Window>")
cosmic_shader(CosmicRenderer Engine/Renderer/Composite.slang fullscreenVS)
cosmic_shader(CosmicRenderer Engine/Renderer/Viewport.slang viewportPS)
cosmic_shader(CosmicRenderer Engine/Renderer/Canvas.slang canvasVS)
cosmic_shader(CosmicRenderer Engine/Renderer/Canvas.slang canvasPS)
foreach(entry IN ITEMS decalHistoryVS decalHistoryPS)
    cosmic_shader(CosmicRenderer Engine/Renderer/DecalHistory.slang ${entry} Engine/Renderer/InstanceData.slang)
endforeach()
cosmic_shader(CosmicRenderer Engine/Renderer/TextureFeedback.slang textureFeedbackCS
    Engine/Renderer/Deferred.slang Engine/Renderer/GeometryStreams.slang Engine/Renderer/InstanceData.slang)
cosmic_shader(CosmicRenderer Engine/Renderer/Composite.slang compositePS)
cosmic_shader(CosmicRenderer Engine/Renderer/Composite.slang deferredCompositePS)
cosmic_shader(CosmicRenderer Engine/Renderer/DepthPyramid.slang depthPyramidPS)
foreach(entry IN ITEMS gtaoPS gtaoSpatialPS gtaoTemporalPS)
    cosmic_shader(CosmicRenderer Engine/Renderer/GTAO.slang ${entry}
        Engine/Renderer/Deferred.slang Engine/Renderer/GeometryStreams.slang Engine/Renderer/InstanceData.slang)
endforeach()
set(CAMERA_COLOR Engine/Renderer/CameraColor.slang)
set(LIGHTING_LIB Engine/Renderer/Pane.slang Engine/Renderer/PaneTransport.slang Engine/Renderer/Lighting.slang
    Engine/Renderer/Emitters.slang Engine/Renderer/NearEmitters.slang Engine/Renderer/SurfaceScatter.slang
    Engine/Renderer/SolarDisk.slang ${CAMERA_COLOR})
set(FOG_LIB Engine/Renderer/Deferred.slang Engine/Renderer/GeometryStreams.slang Engine/Renderer/InstanceData.slang ${LIGHTING_LIB} Engine/Renderer/Sampling.slang Engine/Renderer/Microfacet.slang Engine/Renderer/Sheen.slang Engine/Renderer/Film.slang Engine/Renderer/Coverage.slang
    Engine/Renderer/Medium.slang Engine/Renderer/Scattering.slang Engine/Renderer/MediumProbes.slang
    Engine/Renderer/Trace.slang Engine/Renderer/SurfaceCache.slang)
foreach(entry IN ITEMS injectCS integrateCS fogPS)
    cosmic_shader(CosmicRenderer Engine/Renderer/Volumetric.slang ${entry} ${FOG_LIB})
endforeach()
cosmic_ray_variant(CosmicRenderer Engine/Renderer/Volumetric.slang injectCS rayInjectCS
    "" ${FOG_LIB})
cosmic_ray_variant(CosmicRenderer Engine/Renderer/Volumetric.slang injectCS cacheInjectCS
    "-DCOSMIC_FOG_CACHE=1" ${FOG_LIB})
set(FILTER_LIB Engine/Renderer/Deferred.slang Engine/Renderer/GeometryStreams.slang Engine/Renderer/InstanceData.slang Engine/Renderer/LightTargets.slang
    ${LIGHTING_LIB} Engine/Renderer/Sampling.slang Engine/Renderer/Microfacet.slang Engine/Renderer/Sheen.slang Engine/Renderer/Film.slang Engine/Renderer/Coverage.slang Engine/Renderer/Medium.slang)
cosmic_shader(CosmicRenderer Engine/Renderer/LightFilter.slang reprojectLightPS ${FILTER_LIB})
foreach(stride 1 2 4 8)
    cosmic_variant(CosmicRenderer Engine/Renderer/LightFilter.slang waveletPS wavelet${stride}PS "-DCOSMIC_STRIDE=${stride}" ${FILTER_LIB})
endforeach()
cosmic_shader(CosmicRenderer Engine/Renderer/Composite.slang inspectPS)
cosmic_shader(CosmicRenderer Engine/Renderer/TemporalAA.slang temporalAAPS ${CAMERA_COLOR})
cosmic_shader(CosmicRenderer Engine/Renderer/TemporalScale.slang temporalScalePS
    Engine/Renderer/TemporalAA.slang ${CAMERA_COLOR})
foreach(entry IN ITEMS motionBoundsPS motionDilatePS motionResolvePS)
    cosmic_shader(CosmicRenderer Engine/Renderer/MotionBlur.slang ${entry} ${CAMERA_COLOR})
endforeach()
foreach(entry IN ITEMS defocusBoundsPS defocusVS defocusPS defocusResolvePS)
    cosmic_shader(CosmicRenderer Engine/Renderer/Defocus.slang ${entry} ${CAMERA_COLOR})
endforeach()
set(LOCAL_EXPOSURE Engine/Renderer/LocalExposure.slang)
cosmic_shader(CosmicRenderer Engine/Renderer/ExposureGrid.slang buildExposureCS ${LOCAL_EXPOSURE})
cosmic_variant(CosmicRenderer Engine/Renderer/ExposureGrid.slang filterExposureCS filterExposureCS
    "-DCOSMIC_GRID_BLUR=1" ${LOCAL_EXPOSURE})
cosmic_variant(CosmicRenderer Engine/Renderer/Optics.slang lensResolvePS localLensPS
    "-DCOSMIC_LOCAL_EXPOSURE=1" ${CAMERA_COLOR} ${LOCAL_EXPOSURE})
cosmic_variant(CosmicRenderer Engine/Renderer/Optics.slang lensResolvePS autoLocalLensPS
    "-DCOSMIC_LOCAL_EXPOSURE=1;-DCOSMIC_AUTOMATIC_EXPOSURE=1" ${CAMERA_COLOR} ${LOCAL_EXPOSURE})
foreach(entry IN ITEMS lensReducePS lensExpandPS lensResolvePS)
    cosmic_shader(CosmicRenderer Engine/Renderer/Optics.slang ${entry} ${CAMERA_COLOR})
endforeach()
cosmic_variant(CosmicRenderer Engine/Renderer/Optics.slang lensResolvePS autoLensPS "-DCOSMIC_AUTOMATIC_EXPOSURE=1" ${CAMERA_COLOR})
foreach(entry IN ITEMS atmosphereTransmittanceCS atmosphereMultipleCS atmosphereDomeCS atmosphereProjectCS atmosphereCubeCS)
    cosmic_shader(CosmicRenderer Engine/Renderer/Atmosphere.slang ${entry} Engine/Renderer/SkyModel.slang)
endforeach()
foreach(entry IN ITEMS cloudNoiseCS cloudShadowCS cloudDomeCS cloudReprojectCS cloudColumnCS cloudAdvectCS cloudRelightCS)
    cosmic_shader(CosmicRenderer Engine/Renderer/Clouds.slang ${entry} Engine/Renderer/SkyModel.slang)
endforeach()
cosmic_shader(CosmicRenderer Engine/Renderer/Skinning.slang skinCS)
foreach(entry IN ITEMS resetMeterCS meterCS adaptCS)
    cosmic_shader(CosmicRenderer Engine/Renderer/Metering.slang ${entry})
endforeach()
foreach(entry IN ITEMS pickVS pickPS)
    cosmic_shader(CosmicRenderer Engine/Renderer/Picking.slang ${entry}
        Engine/Renderer/InstanceData.slang Engine/Renderer/Coverage.slang)
endforeach()
foreach(entry IN ITEMS visibilityVS visibilityPS cutoutVisibilityVS cutoutVisibilityPS)
    cosmic_shader(CosmicRenderer Engine/Renderer/VisibilityRaster.slang ${entry}
        Engine/Renderer/InstanceData.slang Engine/Renderer/Coverage.slang)
endforeach()
cosmic_shader(CosmicRenderer Engine/Renderer/Visibility.slang visibilityCS Engine/Renderer/InstanceData.slang)

include(cmake/StandardShaders.cmake)

add_library(Cosmic::Renderer ALIAS CosmicRenderer)
add_library(Cosmic::Cloth ALIAS CosmicCloth)
add_library(Cosmic::Surfaces ALIAS CosmicSurfaces)
add_library(Cosmic::Window ALIAS SDL3-static)
include(cmake/Applications.cmake)
include(cmake/Animation.cmake)
include(cmake/Scene.cmake)
include(cmake/Storage.cmake)
include(cmake/Content.cmake)
if(PROJECT_IS_TOP_LEVEL AND WIN32 AND MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
    include(cmake/SDK.cmake)
endif()
if(NOT COSMIC_BUILD_SAMPLES)
    return()
endif()

set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT CosmicSandbox)
configure_file(Engine/Renderer/Display.clut "${CMAKE_BINARY_DIR}/Assets/Display.clut" COPYONLY)
add_subdirectory(Samples/Lightwell)
if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    # The .NET player owns the scene bridge and renderer in one module.
    # No C++ ownership or library views cross a DLL boundary. A regular
    # C++ build still needs no CLR or NuGet packages.
    add_library(CosmicOrbitHost SHARED EXCLUDE_FROM_ALL Samples/Orbit/Player.cpp Samples/Common/Benchmark.cpp
        Samples/Lightwell/Gallery.cpp Samples/Lightwell/Board.cpp
        Engine/Managed/ScriptABI.h Engine/Managed/ScriptWorld.hpp Engine/Managed/ScriptWorld.cpp)
    target_compile_definitions(CosmicOrbitHost PRIVATE CosmicNative_EXPORTS COSMIC_PLAYER)
    target_sources(CosmicOrbitHost PRIVATE
        Samples/Orbit/Film.hpp Samples/Orbit/Film.cpp
        Engine/Managed/Runtime.h Engine/Managed/Runtime.cpp Engine/Managed/Play.hpp
        Engine/Managed/PlayerScene.hpp Engine/Managed/GameView.hpp
        Engine/Managed/PlayerStream.hpp Engine/Managed/PlayerStream.cpp
        Engine/Managed/SaveBridge.h Engine/Managed/SaveBridge.cpp)
    target_sources(CosmicOrbitHost PRIVATE Engine/Managed/AudioBridge.h Engine/Managed/AudioBridge.cpp)
    target_compile_definitions(CosmicOrbitHost PRIVATE COSMIC_SOUND_OUTPUT)
    target_link_libraries(CosmicOrbitHost PRIVATE Cosmic::ContentRenderer Cosmic::Application Cosmic::Storage Cosmic::AudioOutput)
    cosmic_warnings(CosmicOrbitHost)
    add_executable(CosmicFilmTests Tests/PlayerFilm.cpp Samples/Orbit/Film.cpp)
    target_link_libraries(CosmicFilmTests PRIVATE Cosmic::Scene SDL3::SDL3)
    cosmic_warnings(CosmicFilmTests)
    add_test(NAME player.film COMMAND CosmicFilmTests)
    set_tests_properties(player.film PROPERTIES LABELS "core;player" TIMEOUT 60)
    # The optional editor can produce a playable folder without installing
    # the native samples. Keep one list of runtime notices for both paths.
    _cosmic_install_data(Assets licenses COMPONENT CosmicGameData EXCLUDE_FROM_ALL)
    # Optional desktop editor. Its private copy of the scene bridge adds
    # an in-process viewport while headless tools remain GPU independent.
    add_library(CosmicStudioHost SHARED EXCLUDE_FROM_ALL
        Tools/Studio/Viewport.h Tools/Studio/Viewport.hpp Tools/Studio/Viewport.cpp Tools/Studio/Playback.hpp
        Tools/Studio/DragPreview.hpp Tools/Studio/DragPreview.cpp
        Samples/Lightwell/Gallery.cpp Samples/Lightwell/Board.cpp
        Engine/Managed/Runtime.h Engine/Managed/Runtime.cpp Engine/Managed/Play.hpp
        Engine/Managed/ScriptABI.h Engine/Managed/ScriptWorld.hpp Engine/Managed/ScriptWorld.cpp)
    target_compile_definitions(CosmicStudioHost PRIVATE CosmicNative_EXPORTS COSMIC_STUDIO)
    target_include_directories(CosmicStudioHost PRIVATE Tools/Studio)
    target_sources(CosmicStudioHost PRIVATE Engine/Managed/SaveBridge.h Engine/Managed/SaveBridge.cpp)
    target_sources(CosmicStudioHost PRIVATE Engine/Managed/AudioBridge.h Engine/Managed/AudioBridge.cpp)
    target_compile_definitions(CosmicStudioHost PRIVATE COSMIC_SOUND_OUTPUT)
    target_link_libraries(CosmicStudioHost PRIVATE Cosmic::ContentRenderer Cosmic::Application Cosmic::Storage Cosmic::AudioOutput)
    cosmic_warnings(CosmicStudioHost)
endif()

add_executable(CosmicApplicationTests Tests/Application.cpp)
target_link_libraries(CosmicApplicationTests PRIVATE Cosmic::Application)
cosmic_warnings(CosmicApplicationTests)
add_executable(CosmicControlTests Tests/Controls.cpp)
target_link_libraries(CosmicControlTests PRIVATE Cosmic::Application)
cosmic_warnings(CosmicControlTests)
add_test(NAME application.controls COMMAND CosmicControlTests)
set_tests_properties(application.controls PROPERTIES LABELS window TIMEOUT 30)
add_executable(CosmicMeasureCore Tools/MeasureCore.cpp)
target_link_libraries(CosmicMeasureCore PRIVATE Cosmic::Application)
cosmic_warnings(CosmicMeasureCore)
add_executable(CosmicRecorderTests Tests/BenchmarkRecorder.cpp Samples/Common/Benchmark.cpp)
target_link_libraries(CosmicRecorderTests PRIVATE CosmicRenderer)
cosmic_warnings(CosmicRecorderTests)
add_test(NAME performance.recorder COMMAND CosmicRecorderTests)
set_tests_properties(performance.recorder PROPERTIES LABELS "cpu;headless;performance" TIMEOUT 30)
add_test(NAME application.lifecycle COMMAND CosmicApplicationTests)
add_test(NAME application.window COMMAND CosmicApplicationTests --window)
set_tests_properties(application.lifecycle PROPERTIES LABELS "cpu;headless" TIMEOUT 30
    ENVIRONMENT "SDL_VIDEO_DRIVER=invalid-driver")
set_tests_properties(application.window PROPERTIES LABELS window TIMEOUT 30)

add_library(SponzaMaps STATIC Samples/Renderer/TextileMaps.cpp Samples/Renderer/GardenTextures.cpp
    Samples/Renderer/DecorationMaps.hpp)
target_link_libraries(SponzaMaps PRIVATE CosmicSurfaces)
target_compile_definitions(SponzaMaps PRIVATE GLM_FORCE_DEPTH_ZERO_TO_ONE)

set(TEXTILE_SOURCES Samples/Renderer/Fabric.cpp Samples/Renderer/Fabric.hpp
    Samples/Renderer/TextileMotion.cpp Samples/Renderer/TextileMotion.hpp
    Samples/Renderer/WindMotion.cpp Samples/Renderer/WindMotion.hpp)
set(GARDEN_SOURCES Samples/Renderer/GardenBindings.cpp Samples/Renderer/GardenMotion.hpp Samples/Renderer/GardenMotion.cpp
    Samples/Renderer/Garden.cpp Samples/Renderer/GardenGeometry.cpp
    Samples/Renderer/Garden.hpp Samples/Renderer/GardenDetail.hpp
    Samples/Renderer/DecorationScene.hpp)
add_executable(CosmicSandbox Samples/Renderer/Main.cpp Samples/Renderer/Daylight.hpp Samples/Renderer/SunClock.hpp
    Samples/Renderer/PhotoCamera.hpp Samples/Renderer/Orrery.cpp Samples/Renderer/Orrery.hpp
    ${TEXTILE_SOURCES} ${GARDEN_SOURCES} Samples/Renderer/Sponza.cpp Samples/Renderer/ColumnDemo.cpp Samples/Renderer/ColumnDemo.hpp
    Samples/Renderer/Shots.cpp Samples/Renderer/SoakRun.cpp Samples/Renderer/SoakRun.hpp Samples/Common/Benchmark.cpp)
if(COSMIC_SPONZA)
    if(NOT EXISTS "${SPONZA_FBX}")
        message(FATAL_ERROR "Missing ${SPONZA_FBX}. Use -DCOSMIC_SPONZA=OFF for the procedural sample only.")
    endif()
    add_executable(ImportSponza Tools/ImportSponza.cpp)
    target_include_directories(ImportSponza PRIVATE Engine)
    target_compile_features(ImportSponza PRIVATE cxx_std_23)
    target_link_libraries(ImportSponza PRIVATE ufbx glm::glm SDL3::SDL3)
    set(SPONZA_CACHE "${CMAKE_BINARY_DIR}/Assets/Sponza.cscene")
    file(GLOB SPONZA_TEXTURES CONFIGURE_DEPENDS "${SPONZA_DIR}/textures/*.png")
    add_custom_command(OUTPUT "${SPONZA_CACHE}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/Assets"
        COMMAND ImportSponza "${SPONZA_FBX}" "${SPONZA_CACHE}"
        DEPENDS ImportSponza "${SPONZA_FBX}" ${SPONZA_TEXTURES}
        COMMENT "Importing Sponza FBX and material maps" VERBATIM)
    add_executable(BakeEnvironment Tools/BakeEnvironment.cpp)
    add_dependencies(BakeEnvironment CosmicResponse)
    target_include_directories(BakeEnvironment PRIVATE Engine "${RESPONSE_DIR}")
    target_include_directories(BakeEnvironment SYSTEM PRIVATE "${sdl3_SOURCE_DIR}/src/video")
    target_compile_features(BakeEnvironment PRIVATE cxx_std_23)
    target_link_libraries(BakeEnvironment PRIVATE glm::glm SDL3::SDL3)
    set(SKY_SOURCE "${SPONZA_DIR}/textures/kloppenheim_05_4k.hdr")
    set(SKY_CACHE "${CMAKE_BINARY_DIR}/Assets/Kloppenheim.cibl")
    add_custom_command(OUTPUT "${SKY_CACHE}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/Assets"
        COMMAND BakeEnvironment "${SKY_SOURCE}" "${SKY_CACHE}"
        DEPENDS BakeEnvironment "${SKY_SOURCE}"
        COMMENT "Integrating Kloppenheim HDR lighting and GGX response" VERBATIM)
    add_executable(BakeSurfaces Tools/BakeSurfaces.cpp)
    target_link_libraries(BakeSurfaces PRIVATE CosmicSurfaces)
    set(CARD_CACHE "${CMAKE_BINARY_DIR}/Assets/Sponza.ccards")
    set(BVH_CACHE "${CMAKE_BINARY_DIR}/Assets/Sponza.cbvh")
    add_custom_command(OUTPUT "${CARD_CACHE}" "${BVH_CACHE}"
        COMMAND BakeSurfaces "${SPONZA_CACHE}" "${CARD_CACHE}" "${BVH_CACHE}"
        DEPENDS BakeSurfaces "${SPONZA_CACHE}"
        COMMENT "Building sparse surface cards and software triangle trees for Sponza" VERBATIM)
    add_executable(BakeTextureTail Tools/BakeTextureTail.cpp)
    target_link_libraries(BakeTextureTail PRIVATE CosmicSurfaces)
    set(TAIL_CACHE "${CMAKE_BINARY_DIR}/Assets/Sponza.ctail")
    add_custom_command(OUTPUT "${TAIL_CACHE}"
        COMMAND BakeTextureTail "${SPONZA_CACHE}" "${TAIL_CACHE}"
        DEPENDS BakeTextureTail "${SPONZA_CACHE}"
        COMMENT "Baking resident mips and layer fingerprints for Sponza" VERBATIM)
    add_custom_target(SponzaAssets DEPENDS "${SPONZA_CACHE}" "${SKY_CACHE}" "${CARD_CACHE}" "${BVH_CACHE}" "${TAIL_CACHE}")
    add_dependencies(CosmicSandbox SponzaAssets)
    target_compile_definitions(CosmicSandbox PRIVATE COSMIC_SPONZA=1)
endif()
option(COSMIC_COOK_BC7 "Cook compressed mip chains for the sample" OFF)
if(COSMIC_COOK_BC7)
    include(cmake/TextureCooker.cmake)
endif()
target_link_libraries(CosmicSandbox PRIVATE CosmicApplication CosmicRenderer CosmicCloth SponzaMaps SDL3::SDL3)
if(WIN32)
    target_link_libraries(CosmicSandbox PRIVATE Psapi)
endif()
cosmic_shader(CosmicSandbox Samples/Renderer/Studio.slang studioVS)
cosmic_shader(CosmicSandbox Samples/Renderer/Studio.slang studioPS)
cosmic_shader(CosmicSandbox Samples/Renderer/Luminance.slang luminancePS)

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
add_executable(CosmicGraphTests Tests/RenderGraph.cpp Tests/SunClock.cpp Tests/SurfaceRefresh.cpp Tests/Deformation.cpp Tests/Skinning.cpp Tests/FaultTracker.cpp)
target_link_libraries(CosmicGraphTests PRIVATE CosmicRenderer Vulkan::Headers GPUOpen::VulkanMemoryAllocator)
add_executable(CosmicSceneTests Tests/RenderScene.cpp Tests/SceneExtraction.cpp Tests/Film.cpp Tests/Hierarchy.cpp Tests/DeferredImages.cpp Tests/Display.cpp)
target_link_libraries(CosmicSceneTests PRIVATE CosmicRenderer CosmicCloth SDL3::SDL3)
if(COSMIC_SPONZA)
    target_sources(CosmicSceneTests PRIVATE Tests/AmbientReference.cpp Tests/RayChecks.cpp Tests/PathChecks.cpp
        Tests/GIChecks.cpp Tests/MotionChecks.cpp Tests/FogChecks.cpp Tests/LensChecks.cpp Tests/MeterChecks.cpp Tests/WetChecks.cpp Tests/SoftwareChecks.cpp
        ${TEXTILE_SOURCES} ${GARDEN_SOURCES} Tests/FabricChecks.cpp Tests/AtmosphereChecks.cpp Tests/WeatherChecks.cpp Tests/FurnaceChecks.cpp Tests/SolarChecks.cpp Tests/EmitterChecks.cpp Tests/RasterLightChecks.cpp Tests/PaneChecks.cpp Tests/DefocusChecks.cpp Tests/ShutterChecks.cpp Tests/UpscaleChecks.cpp Tests/SamplingChecks.cpp Tests/BlockChecks.cpp Tests/DecalChecks.cpp Tests/GardenChecks.cpp Tests/TrackingChecks.cpp Tests/TextileChecks.cpp Tests/PlantChecks.cpp Tests/ExposureChecks.cpp
        Samples/Renderer/Shots.cpp Tests/GatherChecks.cpp Tests/LocalExposureChecks.cpp Tests/PenumbraChecks.cpp Tests/SkyMotionChecks.cpp Tests/InsetChecks.cpp Samples/Renderer/Sponza.cpp)
    target_compile_definitions(CosmicSceneTests PRIVATE COSMIC_SPONZA=1)
    target_link_libraries(CosmicSceneTests PRIVATE SponzaMaps)
    add_dependencies(CosmicSceneTests SponzaAssets)
    add_dependencies(CosmicScenePublicationTests SponzaAssets)
endif()

set(checkedSampleTargets SponzaMaps)
if(TARGET CosmicBlockTests)
    list(APPEND checkedSampleTargets CosmicBlockTests CosmicBlockEncoder)
    target_link_libraries(CosmicStandardTests PRIVATE CosmicBlockEncoder)
    target_compile_definitions(CosmicStandardTests PRIVATE COSMIC_TEST_BC7=1)
    if(TARGET BakeTextureBlocks)
        list(APPEND checkedSampleTargets BakeTextureBlocks)
    endif()
endif()
foreach(target ${checkedSampleTargets} CosmicStandardTests BakeResponse CosmicSurfaces CosmicCloth CosmicClothTests CosmicRenderer CosmicSandbox CosmicGraphTests CosmicSceneTests)
    cosmic_warnings(${target})
endforeach()

if(TARGET CosmicBlockTests)
    add_test(NAME renderer.blockEncoder COMMAND CosmicBlockTests)
endif()
add_test(NAME simulation.cloth COMMAND CosmicClothTests)
add_test(NAME renderer.graph COMMAND CosmicGraphTests)
add_test(NAME renderer.standard COMMAND CosmicStandardTests)
add_test(NAME renderer.picking COMMAND CosmicStandardTests --check-picking)
add_test(NAME renderer.pressure COMMAND CosmicStandardTests --check-pressure)
add_test(NAME renderer.sun.storage COMMAND CosmicStandardTests --check-sun-map)
set_tests_properties(renderer.sun.storage PROPERTIES TIMEOUT 250 LABELS "gpu;headless"
    ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
add_test(NAME renderer.viewports COMMAND CosmicStandardTests --check-viewports)
add_test(NAME renderer.streaming COMMAND CosmicStandardTests --check-streaming)
add_test(NAME renderer.spotlights COMMAND CosmicStandardTests --check-spotlights)
add_test(NAME renderer.emitters.near COMMAND CosmicStandardTests --check-near-emitters)
add_test(NAME renderer.normals COMMAND CosmicStandardTests --check-normals)
add_test(NAME renderer.software.traversal COMMAND CosmicStandardTests --check-traversal)
add_test(NAME renderer.stationary COMMAND CosmicStandardTests --check-stationary)
set_tests_properties(renderer.streaming renderer.spotlights renderer.stationary renderer.emitters.near renderer.normals renderer.software.traversal PROPERTIES TIMEOUT 480 LABELS "gpu;headless"
    ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
add_test(NAME renderer.restart.headless COMMAND CosmicStandardTests --check-restart)
add_test(NAME renderer.headless COMMAND CosmicStandardTests --check-headless)
add_test(NAME renderer.soak COMMAND ${CMAKE_COMMAND} "-DAPP=$<TARGET_FILE:CosmicSandbox>"
    "-DSPONZA=${COSMIC_SPONZA}" -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CheckSoak.cmake")
set_tests_properties(renderer.soak PROPERTIES TIMEOUT 240 LABELS "gpu;headless"
    ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
add_test(NAME renderer.headless.smoke COMMAND CosmicSandbox --orrery --offscreen --smoke --capture offscreen-test.png)
set_tests_properties(renderer.restart.headless renderer.headless renderer.headless.smoke PROPERTIES TIMEOUT 360 LABELS "gpu;headless"
    ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
set_tests_properties(renderer.picking renderer.pressure renderer.viewports PROPERTIES TIMEOUT 240 LABELS gpu ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
set_tests_properties(renderer.viewports PROPERTIES TIMEOUT 540)
add_test(NAME simulation.lightwell COMMAND CosmicLightwell --self-test)
add_test(NAME renderer.editing COMMAND CosmicLightwell --edit-check 24 --pipeline-cache "${CMAKE_CURRENT_BINARY_DIR}/EditPipelines")
add_test(NAME renderer.editing.raster COMMAND CosmicLightwell --edit-check 6 --raster --pipeline-cache "${CMAKE_CURRENT_BINARY_DIR}/EditRasterPipelines")
set_tests_properties(renderer.editing renderer.editing.raster PROPERTIES TIMEOUT 250 LABELS "gpu;headless"
    ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
add_test(NAME renderer.player COMMAND CosmicLightwell --runtime-check 2
    --pipeline-cache "${CMAKE_CURRENT_BINARY_DIR}/PlayerPipelines")
add_test(NAME renderer.player.raster COMMAND CosmicLightwell --runtime-check 2 --raster
    --pipeline-cache "${CMAKE_CURRENT_BINARY_DIR}/PlayerRasterPipelines")
set_tests_properties(renderer.player renderer.player.raster PROPERTIES TIMEOUT 250 LABELS gpu
    FAIL_REGULAR_EXPRESSION "Runtime check with validation on;Validation errors:;VUID-")
add_test(NAME renderer.click COMMAND CosmicLightwell --click-test --pipeline-cache "${CMAKE_CURRENT_BINARY_DIR}/LightwellCache")
add_test(NAME renderer.inset.click COMMAND CosmicLightwell --inset --click-test --pipeline-cache "${CMAKE_CURRENT_BINARY_DIR}/LightwellInsetCache")
set_tests_properties(renderer.click renderer.inset.click PROPERTIES TIMEOUT 150 LABELS gpu ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
set_tests_properties(simulation.lightwell PROPERTIES LABELS cpu)
add_test(NAME renderer.presentation COMMAND CosmicStandardTests --check-presentation)
set_tests_properties(renderer.presentation PROPERTIES TIMEOUT 150 LABELS gpu ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
find_program(COSMIC_POWERSHELL NAMES pwsh powershell)
if(COSMIC_POWERSHELL)
    add_test(NAME renderer.benchmark.summary COMMAND "${COSMIC_POWERSHELL}" -NoProfile
        -File "${CMAKE_CURRENT_SOURCE_DIR}/Tests/BenchmarkSummary.ps1")
    add_test(NAME performance.budgets COMMAND "${COSMIC_POWERSHELL}" -NoProfile
        -File "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CoreBudgets.ps1")
    set_tests_properties(renderer.benchmark.summary performance.budgets PROPERTIES TIMEOUT 60 LABELS cpu)
endif()
add_test(NAME renderer.benchmark COMMAND ${CMAKE_COMMAND}
    "-DAPP=$<TARGET_FILE:CosmicLightwell>" -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareBenchmark.cmake")
add_test(NAME renderer.benchmark.feedback COMMAND ${CMAKE_COMMAND}
    "-DAPP=$<TARGET_FILE:CosmicLightwell>" -DFEEDBACK=ON -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareBenchmark.cmake")
set_tests_properties(renderer.benchmark renderer.benchmark.feedback PROPERTIES TIMEOUT 150 LABELS gpu ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
add_test(NAME renderer.lightwell COMMAND ${CMAKE_COMMAND}
    "-DAPP=$<TARGET_FILE:CosmicLightwell>" "-DCOMPARE=$<TARGET_FILE:CosmicStandardTests>"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareLightwell.cmake")
set_tests_properties(renderer.lightwell PROPERTIES TIMEOUT 320 LABELS gpu ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
add_test(NAME renderer.restart.window COMMAND ${CMAKE_COMMAND}
    "-DAPP=$<TARGET_FILE:CosmicLightwell>" -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareRestarts.cmake")
set_tests_properties(renderer.restart.window PROPERTIES TIMEOUT 390 LABELS gpu ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
add_test(NAME renderer.libraries COMMAND ${CMAKE_COMMAND}
    "-DAPP=$<TARGET_FILE:CosmicLightwell>" "-DCOMPARE=$<TARGET_FILE:CosmicStandardTests>"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareLibraries.cmake")
set_tests_properties(renderer.libraries PROPERTIES TIMEOUT 380 LABELS gpu ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
add_test(NAME renderer.scene COMMAND CosmicSceneTests)
set_tests_properties(simulation.cloth renderer.graph renderer.standard renderer.scene PROPERTIES LABELS cpu)
add_test(NAME renderer.pipelines COMMAND ${CMAKE_COMMAND}
    "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/ComparePipelines.cmake")
set_tests_properties(renderer.pipelines PROPERTIES TIMEOUT 250 LABELS gpu ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1"
    SKIP_REGULAR_EXPRESSION "No reusable pipeline data from driver")
add_test(NAME renderer.display_reference COMMAND ${CMAKE_COMMAND}
    "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareDisplay.cmake")
set_tests_properties(renderer.display_reference PROPERTIES TIMEOUT 180 LABELS "gpu;reference" ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
add_test(NAME renderer.smoke COMMAND CosmicSandbox --smoke --capture smoke.png)
add_test(NAME renderer.single_sample COMMAND CosmicSandbox --forward --smoke --view 2 --no-msaa --capture single.png)
add_test(NAME renderer.orrery COMMAND CosmicSandbox --orrery --smoke --capture orrery-test.png)
add_test(NAME renderer.display_pass COMMAND CosmicSandbox --smoke --luminance --profile --capture luminance.png)
set_tests_properties(renderer.smoke renderer.single_sample renderer.orrery renderer.display_pass PROPERTIES
    TIMEOUT 100 LABELS gpu ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
if(COSMIC_SPONZA)
    add_test(NAME renderer.instances COMMAND CosmicSandbox --smoke --column --ao spatial --profile --capture instances.png)
    add_test(NAME renderer.forward COMMAND CosmicSandbox --forward --smoke --capture forward.png)
    add_test(NAME renderer.velocity COMMAND CosmicSandbox --smoke --column --debug velocity --capture velocity.png)
    add_test(NAME renderer.ao_history COMMAND CosmicSandbox --smoke --column --debug history --capture history.png)
    add_test(NAME renderer.rays COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareRays.cmake")
    set_tests_properties(renderer.rays PROPERTIES TIMEOUT 180 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Ray queries unavailable")
    add_test(NAME renderer.path_tracing COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/ComparePaths.cmake")
    set_tests_properties(renderer.path_tracing PROPERTIES TIMEOUT 200 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Path tracing unavailable")
    add_test(NAME renderer.surface_gi COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareGI.cmake")
    set_tests_properties(renderer.surface_gi PROPERTIES TIMEOUT 250 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Surface GI unavailable")
    add_test(NAME renderer.fog COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareFog.cmake")
    set_tests_properties(renderer.fog PROPERTIES TIMEOUT 240 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Volumetric fog unavailable")
    add_test(NAME renderer.lens COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareLens.cmake")
    set_tests_properties(renderer.lens PROPERTIES TIMEOUT 160 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Optics unavailable")
    add_test(NAME renderer.metering COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareMeter.cmake")
    set_tests_properties(renderer.metering PROPERTIES TIMEOUT 160 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Automatic exposure unavailable")
    add_test(NAME renderer.wet COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareWet.cmake")
    set_tests_properties(renderer.wet PROPERTIES TIMEOUT 270 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Water ray checks unavailable")
    add_test(NAME renderer.software COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareSoftware.cmake")
    set_tests_properties(renderer.software PROPERTIES TIMEOUT 500 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Software ray queries unavailable")
    add_test(NAME renderer.fabric COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareFabric.cmake")
    set_tests_properties(renderer.fabric PROPERTIES TIMEOUT 240 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Cutouts unavailable")
    add_test(NAME renderer.atmosphere COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareAtmosphere.cmake")
    set_tests_properties(renderer.atmosphere PROPERTIES TIMEOUT 240 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Atmosphere unavailable")
    add_test(NAME renderer.weather COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareWeather.cmake")
    set_tests_properties(renderer.weather PROPERTIES TIMEOUT 310 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Weather unavailable")
    add_test(NAME renderer.furnace COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareFurnace.cmake")
    set_tests_properties(renderer.furnace PROPERTIES TIMEOUT 180 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Material charts unavailable")
    add_test(NAME renderer.sheets COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareSheets.cmake")
    set_tests_properties(renderer.sheets PROPERTIES TIMEOUT 210 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Textile charts unavailable")
    add_test(NAME renderer.solar COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareSolar.cmake")
    set_tests_properties(renderer.solar PROPERTIES TIMEOUT 240 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Full-range camera unavailable")
    add_test(NAME renderer.raster_lights COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareRasterLights.cmake")
    set_tests_properties(renderer.raster_lights PROPERTIES TIMEOUT 450 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
    add_test(NAME renderer.emitters COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareEmitters.cmake")
    set_tests_properties(renderer.emitters PROPERTIES TIMEOUT 360 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Mesh light checks unavailable")
    add_test(NAME renderer.glass COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/ComparePanes.cmake")
    set_tests_properties(renderer.glass PROPERTIES TIMEOUT 380 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Glass checks unavailable")
    add_test(NAME renderer.defocus COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareDefocus.cmake")
    set_tests_properties(renderer.defocus PROPERTIES TIMEOUT 480 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Finite pupil comparisons unavailable")
    add_test(NAME renderer.shutter COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareShutter.cmake")
    set_tests_properties(renderer.shutter PROPERTIES TIMEOUT 500 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Shutter comparison unavailable")
    add_test(NAME renderer.upscale COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareUpscale.cmake")
    set_tests_properties(renderer.upscale PROPERTIES TIMEOUT 330 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Temporal scaling unavailable")
    add_test(NAME renderer.sampling COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareSampling.cmake")
    set_tests_properties(renderer.sampling PROPERTIES TIMEOUT 360 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Adaptive sampling unavailable")
    add_test(NAME renderer.memory COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareMemory.cmake")
    set_tests_properties(renderer.memory PROPERTIES TIMEOUT 260 LABELS gpu ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1"
        SKIP_REGULAR_EXPRESSION "Deferred memory check unavailable")
    add_test(NAME renderer.restart.sponza COMMAND ${CMAKE_COMMAND}
        "-DAPP=$<TARGET_FILE:CosmicSandbox>" -DSPONZA=ON -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareRestarts.cmake")
    set_tests_properties(renderer.restart.sponza PROPERTIES TIMEOUT 390 LABELS "gpu;headless"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
    add_test(NAME renderer.streaming.sponza COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareStreaming.cmake")
    set_tests_properties(renderer.streaming.sponza PROPERTIES TIMEOUT 660 LABELS "gpu;reference;headless"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver"
        SKIP_REGULAR_EXPRESSION "Sponza streaming reference unavailable")
    add_test(NAME renderer.streaming.tiers COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DBLOCKS=$<TARGET_EXISTS:SponzaBlocks>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareTiers.cmake")
    set_tests_properties(renderer.streaming.tiers PROPERTIES TIMEOUT 780 LABELS "gpu;reference;headless"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver"
        SKIP_REGULAR_EXPRESSION "Tier comparison unavailable")
    if(TARGET SponzaBlocks)
        add_test(NAME renderer.streaming.blocks COMMAND ${CMAKE_COMMAND}
            "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareBlocks.cmake")
        set_tests_properties(renderer.streaming.blocks PROPERTIES TIMEOUT 680 LABELS "gpu;reference;headless"
            ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver"
            SKIP_REGULAR_EXPRESSION "BC7 scene unavailable")
    endif()
    add_test(NAME renderer.temporal.hdr COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareTemporal.cmake")
    set_tests_properties(renderer.temporal.hdr PROPERTIES TIMEOUT 420 LABELS "gpu;reference;headless"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
    add_test(NAME renderer.mobile.reference COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareFlashlight.cmake")
    set_tests_properties(renderer.mobile.reference PROPERTIES TIMEOUT 420 LABELS "gpu;reference;headless"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver"
        SKIP_REGULAR_EXPRESSION "Beam comparison unavailable")
    add_test(NAME renderer.mobile.lights COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" -DMOBILE=ON -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareRefresh.cmake")
    set_tests_properties(renderer.mobile.lights PROPERTIES TIMEOUT 540 LABELS "gpu;reference;headless"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver"
        SKIP_REGULAR_EXPRESSION "Local capture comparison unavailable")
    add_test(NAME renderer.software.relight COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" -DMOBILE=ON -DSOFTWARE_CUT=ON
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareRefresh.cmake")
    set_tests_properties(renderer.software.relight PROPERTIES TIMEOUT 480 LABELS "gpu;reference;headless"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver"
        SKIP_REGULAR_EXPRESSION "Local capture comparison unavailable")
    add_test(NAME renderer.refresh COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareRefresh.cmake")
    set_tests_properties(renderer.refresh PROPERTIES TIMEOUT 390 LABELS gpu
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Local capture comparison unavailable")
    add_test(NAME renderer.decals COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareDecals.cmake")
    set_tests_properties(renderer.decals PROPERTIES TIMEOUT 300 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Decal comparison unavailable")
    add_test(NAME renderer.garden COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareGarden.cmake")
    set_tests_properties(renderer.garden PROPERTIES TIMEOUT 470 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Garden transport unavailable")
    add_test(NAME renderer.tracking COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareTracking.cmake")
    set_tests_properties(renderer.tracking PROPERTIES TIMEOUT 450 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Tracking comparison unavailable")
    add_test(NAME renderer.deformation COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareTextiles.cmake")
    set_tests_properties(renderer.deformation PROPERTIES TIMEOUT 450 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Deformation comparison unavailable")
    add_test(NAME renderer.skinning COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/ComparePlants.cmake")
    set_tests_properties(renderer.skinning PROPERTIES TIMEOUT 610 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Garden motion comparison unavailable")
    add_test(NAME renderer.exposure COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareExposure.cmake")
    set_tests_properties(renderer.exposure PROPERTIES TIMEOUT 420 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Animated exposure unavailable")
    add_test(NAME renderer.layers COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareLayers.cmake")
    set_tests_properties(renderer.layers PROPERTIES TIMEOUT 680 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
    add_test(NAME renderer.gather COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareGather.cmake")
    set_tests_properties(renderer.gather PROPERTIES TIMEOUT 560 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Grouped gather unavailable")
    add_test(NAME renderer.daylight COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareDaylight.cmake")
    set_tests_properties(renderer.daylight PROPERTIES TIMEOUT 480 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Solar motion unavailable")
    add_test(NAME renderer.localExposure COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareLocalExposure.cmake")
    set_tests_properties(renderer.localExposure PROPERTIES TIMEOUT 225 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Local exposure unavailable")
    add_test(NAME renderer.penumbra COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/ComparePenumbra.cmake")
    set_tests_properties(renderer.penumbra PROPERTIES TIMEOUT 440 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Solar ray reference unavailable")
    add_test(NAME renderer.skyMotion COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareSkyMotion.cmake")
    set_tests_properties(renderer.skyMotion PROPERTIES TIMEOUT 420 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Solar cloud motion unavailable")
    add_test(NAME renderer.inset.sponza COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareInset.cmake")
    set_tests_properties(renderer.inset.sponza PROPERTIES TIMEOUT 470 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Animated inset unavailable")
    add_test(NAME renderer.motion COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareMotion.cmake")
    set_tests_properties(renderer.motion PROPERTIES TIMEOUT 200 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Temporal AA unavailable")
    add_test(NAME renderer.photometry COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareLighting.cmake")
    set_tests_properties(renderer.photometry PROPERTIES TIMEOUT 180 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Deferred photometry unavailable")
    add_test(NAME renderer.ao_reference COMMAND ${CMAKE_COMMAND}
        "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareAmbient.cmake")
    set_tests_properties(renderer.ao_reference PROPERTIES TIMEOUT 200 LABELS "gpu;reference"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Deferred AO unavailable on this device")
    set_tests_properties(renderer.instances renderer.forward PROPERTIES
        TIMEOUT 100 LABELS gpu ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
    add_test(NAME renderer.gbuffer_velocity COMMAND CosmicSandbox --gbuffer --smoke --column --debug velocity --capture gbuffer-velocity.png)
    set_tests_properties(renderer.velocity renderer.gbuffer_velocity renderer.ao_history PROPERTIES TIMEOUT 100 LABELS gpu
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1"
        SKIP_REGULAR_EXPRESSION "G-buffer inspection requires a deferred path|G-buffer rendering requires deferred shaders")
    foreach(view RANGE 1 3)
        add_test(NAME renderer.visibility.${view} COMMAND ${CMAKE_COMMAND}
            "-DSANDBOX=$<TARGET_FILE:CosmicSandbox>" "-DVIEW=${view}" "-DCOMPARE=$<TARGET_FILE:CosmicSceneTests>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CompareVisibility.cmake")
        set_tests_properties(renderer.visibility.${view} PROPERTIES TIMEOUT 220 LABELS gpu
            ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1" SKIP_REGULAR_EXPRESSION "Indirect unavailable on this device")
    endforeach()
endif()

install(TARGETS CosmicSandbox RUNTIME DESTINATION .)
cosmic_install_runtime()
if(COSMIC_SPONZA)
    install(FILES "${SPONZA_CACHE}" "${SKY_CACHE}" "${CARD_CACHE}" "${BVH_CACHE}" "${TAIL_CACHE}" "${SPONZA_DIR}/credits_license.txt" DESTINATION Assets)
    install(FILES "${ufbx_dir}/LICENSE" DESTINATION licenses RENAME ufbx.txt)
endif()
install(FILES Samples/Renderer/Controls.txt DESTINATION .)
