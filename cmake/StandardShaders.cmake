# Standard materials are shared by all projects, including standalone
# builds that have no sample assets or importer.
set(STANDARD Engine/Renderer/Standard)
foreach(entry IN ITEMS standardVS pulledStandardVS cacheOverlayVS standardPS dualTransmissionPS shadowVS cutoutShadowVS pulledCutoutShadowVS cutoutShadowPS skyPS)
    cosmic_shader(CosmicRenderer ${STANDARD}/Standard.slang ${entry}
        Engine/Renderer/InstanceData.slang ${LIGHTING_LIB} Engine/Renderer/Sampling.slang Engine/Renderer/Microfacet.slang Engine/Renderer/Sheen.slang Engine/Renderer/Film.slang Engine/Renderer/Coverage.slang ${NATIVE_TEXTURE_LIB} Engine/Renderer/Medium.slang)
endforeach()
set(DEFERRED_LIB ${STANDARD}/MaterialChart.slang ${STANDARD}/Standard.slang
    Engine/Renderer/InstanceData.slang Engine/Renderer/Deferred.slang Engine/Renderer/GeometryStreams.slang
    ${LIGHTING_LIB} Engine/Renderer/Sampling.slang Engine/Renderer/Microfacet.slang Engine/Renderer/Sheen.slang
    Engine/Renderer/Film.slang Engine/Renderer/Coverage.slang ${NATIVE_TEXTURE_LIB} Engine/Renderer/Medium.slang)
foreach(entry IN ITEMS lightingPS gbufferVS gbufferPoseVS pulledGBufferVS pulledGBufferPoseVS)
    cosmic_shader(CosmicRenderer ${STANDARD}/StandardDeferred.slang ${entry} ${DEFERRED_LIB})
endforeach()
foreach(entry IN ITEMS backgroundPS depthPS)
    cosmic_shader(CosmicRenderer ${STANDARD}/Background.slang ${entry} ${DEFERRED_LIB})
endforeach()
foreach(entry IN ITEMS resolvePS gbufferPS)
    # Only visibility resolves have the corner indices and analytic
    # barycentric gradients. Indexed raster inputs retain their varyings.
    set(uv_flags "")
    if(entry STREQUAL "resolvePS")
        set(uv_flags -DCOSMIC_HIT_UVS=1)
    endif()
    cosmic_variant(CosmicRenderer ${STANDARD}/StandardDeferred.slang ${entry} ${entry}
        "${uv_flags}" ${DEFERRED_LIB})
    cosmic_variant(CosmicRenderer ${STANDARD}/StandardDeferred.slang ${entry} ${entry}Coated
        "${uv_flags};-DCOSMIC_OUTPUT_CLEARCOAT=1" ${DEFERRED_LIB})
    cosmic_variant(CosmicRenderer ${STANDARD}/StandardDeferred.slang ${entry} ${entry}Optical
        "${uv_flags};-DCOSMIC_OUTPUT_OPTICAL=1" ${DEFERRED_LIB})
endforeach()
unset(uv_flags)
set(RAY_LIB Engine/Renderer/InstanceData.slang Engine/Renderer/Deferred.slang Engine/Renderer/GeometryStreams.slang ${LIGHTING_LIB} Engine/Renderer/Sampling.slang Engine/Renderer/Microfacet.slang Engine/Renderer/Sheen.slang Engine/Renderer/Film.slang Engine/Renderer/Coverage.slang ${NATIVE_TEXTURE_LIB} Engine/Renderer/Medium.slang
    Engine/Renderer/RayDomain.slang Engine/Renderer/Trace.slang ${STANDARD}/Standard.slang)
foreach(entry IN ITEMS clearVoxelsCS voxelizeCS integrateVoxelsCS)
    cosmic_shader(CosmicRenderer ${STANDARD}/VoxelLighting.slang ${entry} ${STANDARD}/IrradianceVolume.slang
        ${STANDARD}/VoxelSources.slang Engine/Renderer/PointSource.slang Engine/Renderer/EmitterShapes.slang Engine/Renderer/Sampling.slang
        Engine/Renderer/GeometryStreams.slang Engine/Renderer/Coverage.slang ${NATIVE_TEXTURE_LIB} Engine/Renderer/InstanceData.slang)
endforeach()
cosmic_variant(CosmicRenderer ${STANDARD}/Standard.slang standardPS voxelPS "-DCOSMIC_VOXEL=1"
    ${RAY_LIB} ${STANDARD}/IrradianceVolume.slang ${STANDARD}/LampVisibility.slang)
cosmic_variant(CosmicRenderer ${STANDARD}/StandardDeferred.slang lightingPS voxelLightingPS "-DCOSMIC_VOXEL=1"
    ${RAY_LIB} ${STANDARD}/IrradianceVolume.slang ${STANDARD}/LampVisibility.slang ${STANDARD}/MaterialChart.slang)
cosmic_ray_variant(CosmicRenderer ${STANDARD}/StandardDeferred.slang lightingPS rayLightingPS "" ${RAY_LIB})
cosmic_ray_variant(CosmicRenderer ${STANDARD}/Standard.slang standardPS rayOverlayPS "-DCOSMIC_PANE_DIRECT=1" ${RAY_LIB}
    Engine/Renderer/LightSampling.slang Engine/Renderer/Transport.slang ${STANDARD}/RayMaterial.slang)
cosmic_ray_variant(CosmicRenderer ${STANDARD}/StandardDeferred.slang lightingPS rayVoxelLightingPS "-DCOSMIC_VOXEL=1"
    ${RAY_LIB} ${STANDARD}/IrradianceVolume.slang ${STANDARD}/VolumeDirect.slang
    Engine/Renderer/EmitterStrata.slang Engine/Renderer/LightSampling.slang)
cosmic_ray_variant(CosmicRenderer ${STANDARD}/Standard.slang standardPS rayVoxelOverlayPS
    "-DCOSMIC_PANE_DIRECT=1;-DCOSMIC_VOXEL=1" ${RAY_LIB} ${STANDARD}/IrradianceVolume.slang ${STANDARD}/VolumeDirect.slang
    Engine/Renderer/EmitterStrata.slang Engine/Renderer/LightSampling.slang Engine/Renderer/Transport.slang
    ${STANDARD}/RayMaterial.slang Engine/Renderer/PaneTransport.slang)
set(TRANSPORT_LIB ${RAY_LIB} Engine/Renderer/Transport.slang ${STANDARD}/RayMaterial.slang)
cosmic_ray_variant(CosmicRenderer ${STANDARD}/Reference.slang referencePS referencePS "" ${TRANSPORT_LIB} ${STANDARD}/ReferenceMedium.slang
    ${STANDARD}/CameraPrimitives.slang Engine/Renderer/Iris.slang)
set(CACHE_LIB ${TRANSPORT_LIB} Engine/Renderer/SurfaceCache.slang ${STANDARD}/SurfaceLighting.slang
    Engine/Renderer/Scattering.slang Engine/Renderer/MediumProbes.slang
    Engine/Renderer/LightTargets.slang Engine/Renderer/LightSampling.slang ${STANDARD}/CacheComposite.slang)
# Reduce material and secondary lighting temporaries before driver compilation.
# Apply the same optimization to queued and fullscreen gathers.
set(CACHE_FLAGS "-DCOSMIC_CACHE=1;-O2")
cosmic_ray_variant(CosmicRenderer ${STANDARD}/MediumUpdate.slang mediumUpdateCS mediumUpdateCS
    "-DCOSMIC_UPDATE_CARDS=1;-DCOSMIC_MEDIUM_UPDATE=1;-O2" ${CACHE_LIB})
list(APPEND CACHE_LIB ${STANDARD}/SurfaceConstants.slang)
cosmic_variant(CosmicRenderer ${STANDARD}/SelectReceivers.slang selectReceiversCS selectMotionCS
    "-DCOSMIC_RAY_QUERY=1;-capability;spvRayQueryKHR;-DCOSMIC_SELECT_MOTION=1" ${TRANSPORT_LIB} ${STANDARD}/SurfaceConstants.slang)
cosmic_shader(CosmicRenderer ${STANDARD}/SelectReceivers.slang selectReceiversCS
    ${STANDARD}/SurfaceConstants.slang ${STANDARD}/Standard.slang ${LIGHTING_LIB})
cosmic_ray_variant(CosmicRenderer ${STANDARD}/SurfaceUpdate.slang surfaceCS surfaceCaptureCS
    "-DCOSMIC_CAPTURE_CARDS=1" ${CACHE_LIB} Engine/Renderer/SurfaceEmitters.slang Engine/Renderer/EmitterStrata.slang)
cosmic_ray_variant(CosmicRenderer ${STANDARD}/SurfaceUpdate.slang surfaceCS surfaceLookupCS
    "-DCOSMIC_UPDATE_CARDS=1;-DCOSMIC_LOOKUP_CARDS=1" ${CACHE_LIB})
cosmic_ray_variant(CosmicRenderer ${STANDARD}/SurfaceUpdate.slang surfaceCS surfaceTraceCS
    "-DCOSMIC_UPDATE_CARDS=1;-DCOSMIC_TRACE_CARDS=1" ${CACHE_LIB})
cosmic_ray_variant(CosmicRenderer ${STANDARD}/SurfaceUpdate.slang surfaceCS surfaceResolveCS
    "-DCOSMIC_UPDATE_CARDS=1;-DCOSMIC_RESOLVE_CARDS=1" ${CACHE_LIB})
cosmic_ray_variant(CosmicRenderer ${STANDARD}/SurfaceUpdate.slang surfaceCS surfaceResidentResolveCS
    "-DCOSMIC_UPDATE_CARDS=1;-DCOSMIC_RESOLVE_CARDS=1;-DCOSMIC_RESIDENT_MATERIALS=1" ${CACHE_LIB})
cosmic_ray_variant(CosmicRenderer ${STANDARD}/SurfaceUpdate.slang surfaceCS surfaceUpdateCS
    "-DCOSMIC_UPDATE_CARDS=1" ${CACHE_LIB})
cosmic_ray_variant(CosmicRenderer ${STANDARD}/StandardDeferred.slang lightingPS cacheLightingPS
    "${CACHE_FLAGS}" ${CACHE_LIB} ${STANDARD}/CacheGather.slang)
cosmic_ray_variant(CosmicRenderer ${STANDARD}/StandardDeferred.slang cacheInspectPS cacheInspectPS
    "${CACHE_FLAGS}" ${CACHE_LIB} ${STANDARD}/CacheGather.slang)
set(FILTER_DEFINES "${CACHE_FLAGS};-DCOSMIC_FILTER=1")
set(GROUPED_SOURCE ${STANDARD}/GroupedGather.slang)
set(GROUPED_LIB ${CACHE_LIB} ${STANDARD}/StandardDeferred.slang ${STANDARD}/CacheGather.slang)
set(GROUPED_FLAGS "-DCOSMIC_RAY_QUERY=1;-capability;spvRayQueryKHR;${FILTER_DEFINES}")
cosmic_variant(CosmicRenderer ${GROUPED_SOURCE} classifyCS classifyCS
    "${GROUPED_FLAGS};-DCOSMIC_BASE_GATHER=1" ${GROUPED_LIB} Engine/Renderer/DirectionProposal.slang)
cosmic_variant(CosmicRenderer ${GROUPED_SOURCE} groupedCS groupedCS
    "${GROUPED_FLAGS};-DCOSMIC_BASE_GATHER=1" ${GROUPED_LIB} Engine/Renderer/DirectionProposal.slang)
cosmic_variant(CosmicRenderer ${GROUPED_SOURCE} groupedCS groupedBroadCS
    "${GROUPED_FLAGS};-DCOSMIC_BASE_GATHER=1;-DCOSMIC_BROAD_GATHER=1" ${GROUPED_LIB} Engine/Renderer/DirectionProposal.slang)
cosmic_variant(CosmicRenderer ${GROUPED_SOURCE} groupedCS groupedFilmCS
    "${GROUPED_FLAGS};-DCOSMIC_FILM_GATHER=1" ${GROUPED_LIB})
cosmic_variant(CosmicRenderer ${GROUPED_SOURCE} groupedCS groupedSheetCS
    "${GROUPED_FLAGS};-DCOSMIC_FILM_GATHER=1;-DCOSMIC_BROAD_GATHER=1;-DCOSMIC_SHEET_DIFFUSE=1" ${GROUPED_LIB})
cosmic_variant(CosmicRenderer ${GROUPED_SOURCE} groupedCS groupedSharpCS
    "${GROUPED_FLAGS};-DCOSMIC_BASE_GATHER=1;-DCOSMIC_SHORT_GATHER=1" ${GROUPED_LIB} Engine/Renderer/DirectionProposal.slang)
cosmic_variant(CosmicRenderer ${GROUPED_SOURCE} groupedCS groupedSharpSheetCS
    "${GROUPED_FLAGS};-DCOSMIC_FILM_GATHER=1;-DCOSMIC_SHORT_GATHER=1;-DCOSMIC_SHEET_MIRROR=1" ${GROUPED_LIB})
cosmic_variant(CosmicRenderer ${GROUPED_SOURCE} groupedCS groupedCoatCS
    "${GROUPED_FLAGS};-DCOSMIC_FILM_GATHER=1;-DCOSMIC_SHORT_GATHER=1;-DCOSMIC_COAT_GATHER=1" ${GROUPED_LIB})
cosmic_ray_variant(CosmicRenderer ${STANDARD}/StandardDeferred.slang gatherPS gatherPS
    "${FILTER_DEFINES};-DCOSMIC_BASE_GATHER=1" ${CACHE_LIB} ${STANDARD}/CacheGather.slang Engine/Renderer/DirectionProposal.slang)
cosmic_ray_variant(CosmicRenderer ${STANDARD}/StandardDeferred.slang gatherPS gatherFilmPS
    "${FILTER_DEFINES};-DCOSMIC_FILM_GATHER=1" ${CACHE_LIB} ${STANDARD}/CacheGather.slang)
# Direct light uses a single draw across dry, wet and transmitting materials.
cosmic_ray_variant(CosmicRenderer ${STANDARD}/StandardDeferred.slang gatherDirectPS gatherDirectPS
    "${FILTER_DEFINES}" ${CACHE_LIB} ${STANDARD}/CacheGather.slang)
# Composition only reads reconstructed signals. The shared source also
# defines gather entry points, so allow their query syntax at compile
# time, but ship one ordinary fragment module for both backends.
cosmic_variant(CosmicRenderer ${STANDARD}/StandardDeferred.slang lightingPS filteredLightingPS
    "${GROUPED_FLAGS}" ${CACHE_LIB} ${STANDARD}/CacheGather.slang)
cosmic_ray_variant(CosmicRenderer ${STANDARD}/CacheOverlay.slang cacheOverlayPS cacheOverlayPS "${FILTER_DEFINES}" ${CACHE_LIB} ${STANDARD}/CacheGather.slang)
cosmic_ray_variant(CosmicRenderer ${STANDARD}/CacheOverlay.slang cacheOverlayPS rawCacheOverlayPS
    "${CACHE_FLAGS}" ${CACHE_LIB} ${STANDARD}/CacheGather.slang)
cosmic_ray_variant(CosmicRenderer ${STANDARD}/CacheOverlay.slang dualCacheOverlayPS dualCacheOverlayPS
    "${FILTER_DEFINES}" ${CACHE_LIB} ${STANDARD}/CacheGather.slang)
cosmic_ray_variant(CosmicRenderer ${STANDARD}/CacheOverlay.slang dualCacheOverlayPS dualRawCacheOverlayPS
    "${CACHE_FLAGS}" ${CACHE_LIB} ${STANDARD}/CacheGather.slang)

# Only the most expensive hardware ray-query programs have a separate
# base-map module. Retain the general variant for all other profiles.
set(BASE_MATERIAL_FLAGS "${GROUPED_FLAGS};-DCOSMIC_BASE_MAP_MATERIALS=1")
cosmic_variant(CosmicRenderer ${GROUPED_SOURCE} groupedCS groupedBasicCS
    "${BASE_MATERIAL_FLAGS};-DCOSMIC_BASE_GATHER=1" ${GROUPED_LIB} Engine/Renderer/DirectionProposal.slang)
cosmic_variant(CosmicRenderer ${GROUPED_SOURCE} groupedCS groupedBasicBroadCS
    "${BASE_MATERIAL_FLAGS};-DCOSMIC_BASE_GATHER=1;-DCOSMIC_BROAD_GATHER=1" ${GROUPED_LIB} Engine/Renderer/DirectionProposal.slang)
cosmic_variant(CosmicRenderer ${GROUPED_SOURCE} groupedCS groupedBasicSharpCS
    "${BASE_MATERIAL_FLAGS};-DCOSMIC_BASE_GATHER=1;-DCOSMIC_SHORT_GATHER=1" ${GROUPED_LIB} Engine/Renderer/DirectionProposal.slang)
cosmic_variant(CosmicRenderer ${STANDARD}/CacheOverlay.slang cacheOverlayPS basicCacheOverlayPS
    "${BASE_MATERIAL_FLAGS}" ${CACHE_LIB} ${STANDARD}/CacheGather.slang)
cosmic_variant(CosmicRenderer ${STANDARD}/CacheOverlay.slang dualCacheOverlayPS dualBasicCacheOverlayPS
    "${BASE_MATERIAL_FLAGS}" ${CACHE_LIB} ${STANDARD}/CacheGather.slang)
