# Exercise both fenced slots. The last capture has a known 1-second pose
# and a previous pose one twelfth of a second earlier.
string(RANDOM LENGTH 12 ALPHABET abcdef0123456789 id)
set(prefix "${CMAKE_CURRENT_BINARY_DIR}/cloth-${id}-")
function(render variant)
    execute_process(COMMAND "${SANDBOX}" --validation --size 448x252 --quality high
        --fabric both --breeze 3.8 2.3 --fps 12 --frames 13 --taa off --no-optics
        --eye 5.2 4.12 -.53 --target 3.92 4.49 -2.37 --fov 64
        ${ARGN} --capture "${prefix}${variant}.exr" TIMEOUT 180
        RESULT_VARIABLE rc OUTPUT_VARIABLE log ERROR_VARIABLE errors)
    if(errors MATCHES "Hardware tracing requires|Software tracing requires|Software geometry exceeds|Surface GI requires|Visibility requires")
        message(STATUS "Deformation comparison unavailable")
        set(unsupported TRUE PARENT_SCOPE)
    elseif(NOT rc EQUAL 0 OR NOT log MATCHES "Validation errors: 0" OR errors MATCHES "VUID|undefined values")
        message(FATAL_ERROR "${variant} failed\n${log}\n${errors}")
    endif()
    if(variant STREQUAL "local" AND NOT log MATCHES "linked capture")
        message(FATAL_ERROR "No reuse of stationary occluders\n${log}")
    endif()
    if(variant STREQUAL "hw" AND NOT log MATCHES "BLAS refits 7")
        message(FATAL_ERROR "No in-place acceleration updates\n${log}")
    endif()
endfunction()
render(hw --rays hardware --debug ray-depth --profile)
if(unsupported)
    return()
endif()
render(sw --rays software --debug ray-depth)
if(unsupported)
    return()
endif()
render(raster --rays off --debug depth)
render(velocity --rays off --debug velocity --visibility)
if(unsupported)
    return()
endif()
render(gbuffer --rays off --debug velocity --gbuffer)
render(coverage --rays hardware --debug coverage)
if(unsupported)
    return()
endif()
foreach(mode IN ITEMS local full)
    render(${mode} --rays hardware --debug cache-indirect --cache-update ${mode} --profile)
endforeach()
# At rest a side banner is completely outside the frustum. Its lower edge
# enters the frame as the cloth bends. Updating the topology alone misses it.
set(edge --eye -0.68 3.65 -0.85 --target 3.15 4.35 0.41 --fov 68 --fps 30 --frames 31
    --rays off --debug velocity --visibility)
render(edge-direct ${edge} --direct)
render(edge-count ${edge})
render(edge-fixed ${edge} --fixed-indirect)
render(edge-seek ${edge} --first-frame 24 --frames 7)
# Match subpixel sampling to an independent instantaneous reference in
# the same world pose. The motion mask excludes uncovered sky.
set(atSpeed --rays hardware --fps 30 --frames 31)
render(flow ${atSpeed} --debug velocity --visibility)
# In this fixed camera, identify the background revealed when the cloth
# moves away between frames 29 and 30. Exclude the sky and folds that
# still belong to moving material.
set(mask --rays off --visibility --fps 30)
render(old-flow ${mask} --first-frame 28 --frames 2 --debug velocity)
render(old-depth ${mask} --first-frame 29 --frames 1 --debug depth)
render(new-depth ${mask} --first-frame 30 --frames 1 --debug depth)
render(moving ${atSpeed} --taa on)
render(reconstructed ${atSpeed} --taa on --render-scale .6666667)
render(truth --rays hardware --path-trace --spp 8 --seed 237 --scene-time 1 --frames 64)
execute_process(COMMAND "${COMPARE}" --check-textiles "${prefix}" RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Animated cloth regression at ${prefix}")
endif()
