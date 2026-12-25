cmake_minimum_required(VERSION 3.28)
project(CosmicEngine VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_EXTENSIONS OFF)
if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
endif()
option(COSMIC_BUILD_SAMPLES "Build Cosmic sample applications" OFF)
option(COSMIC_BUILD_TESTS "Build regression tests for enabled components" ${PROJECT_IS_TOP_LEVEL})
option(COSMIC_DESKTOP_HOSTS "Expose the independent Windows Player and Studio host targets" ${PROJECT_IS_TOP_LEVEL})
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
set(SPONZA_DIR "${CMAKE_SOURCE_DIR}/ArtExamples/main_sponza" CACHE PATH "Read-only Sponza source directory")
set(SPONZA_FBX "${SPONZA_DIR}/NewSponza_Main_Yup_003.fbx")
option(COSMIC_SPONZA "Import the local Sponza scene and use it as the default" OFF)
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
if(COSMIC_BUILD_TESTS)
    cosmic_audio_test(CosmicOutputTests audio.output Tests/AudioOutput.cpp)
    target_link_libraries(CosmicOutputTests PRIVATE Cosmic::AudioOutput)
endif()
cosmic_warnings(CosmicApplication)

# Embed each SPIR-V entry point. The executable can run from any directory.
include(cmake/Shaders.cmake)

function(cosmic_ray_variant target source entry symbol definitions)
    # Card shaders include the full material and secondary-lighting paths.
    # Remove dead paths before driver compilation for both traversal backends.
    if(entry STREQUAL "surfaceCS")
        list(APPEND definitions -O2)
    endif()
    cosmic_variant(${target} ${source} ${entry} ${symbol}
        "-DCOSMIC_RAY_QUERY=1;-capability;spvRayQueryKHR;${definitions}" ${ARGN})
    if(entry STREQUAL "referencePS")
        set(entry referenceCS)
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

# Editor HDR baking and the standalone cooker share the same conversion.
add_library(CosmicPanorama STATIC Engine/Assets/Panorama.cpp Engine/Assets/Panorama.hpp)
add_dependencies(CosmicPanorama CosmicResponse)
target_include_directories(CosmicPanorama PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/Engine>" "$<INSTALL_INTERFACE:include>" PRIVATE "${RESPONSE_DIR}")
target_include_directories(CosmicPanorama SYSTEM PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/import-deps")
target_compile_features(CosmicPanorama PUBLIC cxx_std_23)
target_link_libraries(CosmicPanorama PUBLIC "$<BUILD_INTERFACE:glm::glm>")
add_library(Cosmic::Panorama ALIAS CosmicPanorama)
add_executable(BakeEnvironment Tools/BakeEnvironment.cpp)
target_link_libraries(BakeEnvironment PRIVATE CosmicPanorama)

add_library(CosmicRenderer STATIC
    Engine/Assets/Environment.hpp
    Engine/Assets/Environment.cpp
    Engine/Renderer/RenderGraph.hpp
    Engine/Renderer/RenderGraph.cpp
    Engine/Renderer/ImageStorage.cpp
    Engine/Renderer/SurfaceRefresh.cpp
    Engine/Renderer/SurfaceLayers.cpp
    Engine/Renderer/PreparedSurface.cpp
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
    Engine/Renderer/Vulkan/VoxelLighting.hpp
    Engine/Renderer/Vulkan/VoxelLighting.cpp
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
    Engine/Renderer/Vulkan/CameraPrimitives.cpp Engine/Renderer/Vulkan/CameraPrimitives.hpp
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
    Engine/Renderer/FrameProgram.hpp
    Engine/Renderer/Vulkan/FrameEffect.hpp
    Engine/Renderer/Vulkan/FrameEffect.cpp
    Engine/Renderer/Vulkan/CameraPasses.cpp
    Engine/Renderer/Vulkan/CameraPasses.hpp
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
    Engine/Core/Particles.hpp
    Engine/Renderer/Vulkan/ParticlePass.cpp
    Engine/Renderer/Vulkan/ParticlePass.hpp
    Engine/Renderer/Vulkan/FrameGraph.hpp
    Engine/Renderer/Vulkan/FrameGraph.cpp
    Engine/Renderer/Vulkan/Geometry.cpp
    Engine/Renderer/Vulkan/GeometryUpload.cpp
    Engine/Renderer/Vulkan/GeometryUpload.hpp
    Engine/Renderer/Vulkan/NativeTextures.hpp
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
    Engine/Renderer/Vulkan/RayPartitions.cpp
    Engine/Renderer/Vulkan/RayPartitions.hpp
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
cosmic_shader(CosmicRenderer Engine/Renderer/FrameProgram.slang frameProgramPS Engine/Renderer/CameraColor.slang)
foreach(entry particleMotionCS particleVS particlePS particleResolvePS)
    cosmic_shader(CosmicRenderer Engine/Renderer/Particles.slang ${entry} Engine/Renderer/CameraColor.slang)
endforeach()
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
    Engine/Renderer/PointSource.slang Engine/Renderer/EmitterShapes.slang
    Engine/Renderer/Emitters.slang Engine/Renderer/NearEmitters.slang Engine/Renderer/AngularEmitter.slang
    Engine/Renderer/SurfaceScatter.slang Engine/Renderer/MaterialScatter.slang
    Engine/Renderer/SolarDisk.slang ${CAMERA_COLOR})
set(NATIVE_TEXTURE_LIB Engine/Renderer/TextureSampling.slang Engine/Renderer/NativeTextures.slang)
set(FOG_LIB Engine/Renderer/Deferred.slang Engine/Renderer/GeometryStreams.slang Engine/Renderer/InstanceData.slang ${LIGHTING_LIB} Engine/Renderer/Sampling.slang Engine/Renderer/Microfacet.slang Engine/Renderer/Sheen.slang Engine/Renderer/Film.slang Engine/Renderer/Coverage.slang ${NATIVE_TEXTURE_LIB}
    Engine/Renderer/Medium.slang Engine/Renderer/Scattering.slang Engine/Renderer/MediumProbes.slang
    Engine/Renderer/RayDomain.slang Engine/Renderer/Trace.slang Engine/Renderer/SurfaceCache.slang)
foreach(entry IN ITEMS fogBoundsCS injectCS integrateCS fogPS)
    cosmic_shader(CosmicRenderer Engine/Renderer/Volumetric.slang ${entry} ${FOG_LIB})
endforeach()
cosmic_variant(CosmicRenderer Engine/Renderer/Volumetric.slang injectCS voxelInjectCS
    "-DCOSMIC_VOXEL=1" ${FOG_LIB} Engine/Renderer/Standard/IrradianceVolume.slang
    Engine/Renderer/Standard/LampVisibility.slang)
cosmic_ray_variant(CosmicRenderer Engine/Renderer/Volumetric.slang injectCS rayInjectCS
    "" ${FOG_LIB})
cosmic_ray_variant(CosmicRenderer Engine/Renderer/Volumetric.slang injectCS cacheInjectCS
    "-DCOSMIC_FOG_CACHE=1" ${FOG_LIB})
set(FILTER_LIB Engine/Renderer/Deferred.slang Engine/Renderer/GeometryStreams.slang Engine/Renderer/InstanceData.slang Engine/Renderer/LightTargets.slang
    ${LIGHTING_LIB} Engine/Renderer/Sampling.slang Engine/Renderer/Microfacet.slang Engine/Renderer/Sheen.slang Engine/Renderer/Film.slang Engine/Renderer/Coverage.slang ${NATIVE_TEXTURE_LIB} Engine/Renderer/Medium.slang)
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
cosmic_shader(CosmicRenderer Engine/Renderer/Skinning.slang skinDualCS)
cosmic_shader(CosmicRenderer Engine/Renderer/RayProjection.slang projectRayCS)
foreach(entry IN ITEMS resetMeterCS meterCS adaptCS)
    cosmic_shader(CosmicRenderer Engine/Renderer/Metering.slang ${entry})
endforeach()
foreach(entry IN ITEMS pickVS pulledPickVS pickPS)
    cosmic_shader(CosmicRenderer Engine/Renderer/Picking.slang ${entry}
        Engine/Renderer/InstanceData.slang Engine/Renderer/Coverage.slang ${NATIVE_TEXTURE_LIB})
endforeach()
foreach(entry IN ITEMS visibilityVS pulledVisibilityVS visibilityPS cutoutVisibilityVS pulledCutoutVisibilityVS cutoutVisibilityPS)
    cosmic_shader(CosmicRenderer Engine/Renderer/VisibilityRaster.slang ${entry}
        Engine/Renderer/InstanceData.slang Engine/Renderer/Coverage.slang ${NATIVE_TEXTURE_LIB})
endforeach()
cosmic_shader(CosmicRenderer Engine/Renderer/Visibility.slang visibilityCS Engine/Renderer/InstanceData.slang)

include(cmake/StandardShaders.cmake)
cosmic_shader_inputs(CosmicRenderer)

add_library(Cosmic::Renderer ALIAS CosmicRenderer)
add_library(Cosmic::Cloth ALIAS CosmicCloth)
add_library(Cosmic::Surfaces ALIAS CosmicSurfaces)
add_library(Cosmic::Window ALIAS SDL3-static)
include(cmake/Applications.cmake)
include(cmake/Animation.cmake)
include(cmake/Scene.cmake)
include(cmake/Storage.cmake)
include(cmake/Content.cmake)

# Common clients of the renderer. Neither host needs to compile a demo.
add_library(CosmicGallery STATIC Engine/Content/ProceduralGallery.cpp Engine/Content/GallerySource.cpp)
add_library(Cosmic::Gallery ALIAS CosmicGallery)
add_library(CosmicDiagnostics STATIC Engine/Diagnostics/Benchmark.cpp)
add_library(Cosmic::Diagnostics ALIAS CosmicDiagnostics)
foreach(target CosmicGallery CosmicDiagnostics)
    target_link_libraries(${target} PUBLIC Cosmic::Renderer)
    cosmic_warnings(${target})
endforeach()
if(PROJECT_IS_TOP_LEVEL AND WIN32 AND MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
    include(cmake/SDK.cmake)
endif()
add_custom_target(CosmicRuntime DEPENDS CosmicApplication CosmicAudioOutput CosmicContentRenderer
    CosmicStorage CosmicSceneRenderer CosmicRenderer CosmicAnimation CosmicCloth CosmicContent
    CosmicGallery CosmicDiagnostics)
if(COSMIC_DESKTOP_HOSTS AND WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    include(cmake/Hosts.cmake)
endif()
foreach(target BakeResponse CosmicSurfaces CosmicCloth CosmicRenderer)
    cosmic_warnings(${target})
endforeach()
configure_file(Engine/Renderer/Display.clut "${CMAKE_BINARY_DIR}/Assets/Display.clut" COPYONLY)
if(COSMIC_BUILD_TESTS)
    include(cmake/ApplicationTests.cmake)
endif()
if(NOT COSMIC_BUILD_SAMPLES)
    return()
endif()

set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT CosmicSandbox)
add_subdirectory(Samples/Lightwell)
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
    Samples/Renderer/Shots.cpp Samples/Renderer/SoakRun.cpp Samples/Renderer/SoakRun.hpp)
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
    set(SKY_SOURCE "${SPONZA_DIR}/textures/kloppenheim_05_4k.hdr")
    set(SKY_CACHE "${CMAKE_BINARY_DIR}/Assets/Kloppenheim.cibl")
    add_custom_command(OUTPUT "${SKY_CACHE}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/Assets"
        COMMAND BakeEnvironment "${SKY_SOURCE}" "${SKY_CACHE}" --separate-sun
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
    set(sponza_outputs "${SPONZA_CACHE}" "${SKY_CACHE}" "${CARD_CACHE}" "${BVH_CACHE}" "${TAIL_CACHE}")
    target_compile_definitions(CosmicSandbox PRIVATE COSMIC_SPONZA=1)
endif()
option(COSMIC_COOK_BC7 "Cook compressed mip chains for the sample" OFF)
if(COSMIC_COOK_BC7)
    include(cmake/TextureCooker.cmake)
endif()
if(COSMIC_SPONZA)
    # Give the import and each dependent bake exactly one generated project.
    # Two independent custom targets otherwise import the same FBX twice in
    # Visual Studio, and may race when built by a parallel generator.
    add_custom_target(SponzaAssets DEPENDS ${sponza_outputs})
    add_dependencies(CosmicSandbox SponzaAssets)
    if(COSMIC_COOK_BC7)
        add_custom_target(SponzaBlocks)
        add_dependencies(SponzaBlocks SponzaAssets)
    endif()
endif()
target_link_libraries(CosmicSandbox PRIVATE CosmicDiagnostics CosmicApplication CosmicRenderer CosmicCloth SponzaMaps SDL3::SDL3)
if(WIN32)
    target_link_libraries(CosmicSandbox PRIVATE Psapi)
endif()
cosmic_shader(CosmicSandbox Samples/Renderer/Studio.slang studioVS)
cosmic_shader(CosmicSandbox Samples/Renderer/Studio.slang studioPS)
cosmic_shader(CosmicSandbox Samples/Renderer/Luminance.slang luminancePS)
cosmic_shader_inputs(CosmicSandbox)

if(COSMIC_BUILD_TESTS)
    include(cmake/SampleTests.cmake)
endif()

install(TARGETS CosmicSandbox RUNTIME DESTINATION .)
cosmic_install_runtime()
if(COSMIC_SPONZA)
    install(FILES "${SPONZA_CACHE}" "${SKY_CACHE}" "${CARD_CACHE}" "${BVH_CACHE}" "${TAIL_CACHE}" "${SPONZA_DIR}/credits_license.txt" DESTINATION Assets)
endif()
install(FILES Samples/Renderer/Controls.txt DESTINATION .)
