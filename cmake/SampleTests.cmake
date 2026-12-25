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
foreach(target ${checkedSampleTargets} CosmicSandbox)
    cosmic_warnings(${target})
endforeach()

if(TARGET CosmicBlockTests)
    add_test(NAME renderer.blockEncoder COMMAND CosmicBlockTests)
endif()
add_test(NAME renderer.picking COMMAND CosmicStandardTests --check-picking)
add_test(NAME renderer.pressure COMMAND CosmicStandardTests --check-pressure)
# Each section starts with a cold device and owns its validation log.
# A failure also leaves an individually repeatable command.
foreach(section IN ITEMS geometry motion limb.auto limb.software offset solar volume.bounce
                         volume.pose coverage partition collapsed limits history storage)
    add_test(NAME renderer.sun.${section} COMMAND CosmicStandardTests --check-sun-map ${section})
    set_tests_properties(renderer.sun.${section} PROPERTIES TIMEOUT 250 LABELS "gpu;headless"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
endforeach()
add_test(NAME renderer.viewports COMMAND CosmicStandardTests --check-viewports)
add_test(NAME renderer.streaming COMMAND CosmicStandardTests --check-streaming)
foreach(mode IN ITEMS raster hardware software)
    add_test(NAME renderer.extended-lights.${mode} COMMAND CosmicStandardTests --check-extended-lights ${mode})
    set_tests_properties(renderer.extended-lights.${mode} PROPERTIES TIMEOUT 250 LABELS "gpu;headless"
        ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
endforeach()
add_test(NAME renderer.spotlights COMMAND CosmicStandardTests --check-spotlights)
add_test(NAME renderer.emitters.near COMMAND CosmicStandardTests --check-near-emitters)
add_test(NAME renderer.normals COMMAND CosmicStandardTests --check-normals)
add_test(NAME renderer.software.traversal COMMAND CosmicStandardTests --check-traversal)
add_test(NAME renderer.stationary COMMAND CosmicStandardTests --check-stationary)
set_tests_properties(renderer.streaming renderer.spotlights renderer.stationary renderer.emitters.near renderer.normals renderer.software.traversal PROPERTIES TIMEOUT 480 LABELS "gpu;headless"
    ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
add_test(NAME renderer.soak COMMAND ${CMAKE_COMMAND} "-DAPP=$<TARGET_FILE:CosmicSandbox>"
    "-DSPONZA=${COSMIC_SPONZA}" -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CheckSoak.cmake")
set_tests_properties(renderer.soak PROPERTIES TIMEOUT 240 LABELS "gpu;headless"
    ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
add_test(NAME renderer.headless.smoke COMMAND CosmicSandbox --orrery --offscreen --smoke --capture offscreen-test.png)
set_tests_properties(renderer.headless.smoke PROPERTIES TIMEOUT 360 LABELS "gpu;headless"
    ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1;SDL_VIDEO_DRIVER=invalid-driver")
set_tests_properties(renderer.picking renderer.pressure renderer.viewports PROPERTIES TIMEOUT 240 LABELS gpu ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
set_tests_properties(renderer.viewports PROPERTIES TIMEOUT 540)
add_test(NAME simulation.lightwell COMMAND CosmicLightwell --self-test)
add_test(NAME simulation.lightwell.layout COMMAND CosmicLightwell --check-layout
    "${CMAKE_CURRENT_SOURCE_DIR}/Samples/Lightwell/Gallery.level")
set_tests_properties(simulation.lightwell.layout PROPERTIES LABELS "cpu" TIMEOUT 90)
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
