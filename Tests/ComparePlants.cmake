# Cross-check the same frame through the GPU pose, CPU pose and both
# traversal backends. Also exercise a direct cloth upload in the batch.
string(RANDOM LENGTH 12 ALPHABET abcdef0123456789 id)
set(prefix "${CMAKE_CURRENT_BINARY_DIR}/plants-${id}-")
function(render variant)
    if(variant MATCHES "^fixed")
        set(camera --view 1)
    else()
        set(camera --eye 2.71 1.64 0.62 --target 4.25 1.42 1.84 --fov 66)
    endif()
    execute_process(COMMAND "${SANDBOX}" --validation --profile --garden both --breeze 3.8 2.3 --quality high --fps 12 --frames 13 --size 448x252 --no-optics --taa off
        ${camera} ${ARGN} --capture "${prefix}${variant}.exr" TIMEOUT 200
        RESULT_VARIABLE rc OUTPUT_VARIABLE log ERROR_VARIABLE errors)
    if(errors MATCHES "Hardware tracing requires|Software tracing requires|Software geometry exceeds|Surface GI requires|Visibility requires|Storage range")
        message(STATUS "Garden motion comparison unavailable")
        set(unsupported TRUE PARENT_SCOPE)
    elseif(NOT rc EQUAL 0 OR NOT log MATCHES "Validation errors: 0" OR errors MATCHES "VUID|undefined values")
        message(FATAL_ERROR "${variant} failed\n${log}\n${errors}")
    endif()
    if(variant STREQUAL "sampled" AND NOT log MATCHES "moving lamps [1-9][0-9]+ x 8")
        message(FATAL_ERROR "No systematic sampling on moving receivers")
    elseif(variant STREQUAL "dense" AND log MATCHES "moving lamps")
        message(FATAL_ERROR "Ultra must evaluate all emitters")
    endif()
    if(variant STREQUAL "local")
        if(NOT log MATCHES "resident ([0-9]+)/([0-9]+) capacity ([0-9]+)")
            message(FATAL_ERROR "Missing surface residency")
        endif()
        if(NOT CMAKE_MATCH_1 EQUAL CMAKE_MATCH_2 OR CMAKE_MATCH_1 LESS 3000000)
            message(FATAL_ERROR "Missing animated receiver")
        endif()
    endif()
    if(variant STREQUAL "local" OR variant STREQUAL "full" OR variant STREQUAL "sun" OR variant STREQUAL "night" OR variant STREQUAL "shade")
        if(log MATCHES "iteration 16 [^\n]*moving lamps [0-9]+ x 4[.][.]8" OR
           NOT log MATCHES "iteration 17 [^\n]*moving lamps [0-9]+ x 4[.][.]8" OR
           NOT log MATCHES "iteration 33 [^\n]*moving lamps [0-9]+ x 4[.][.]8 [^\n]*fixed bounces 1/4" OR
           log MATCHES "iteration 32 [^\n]*fixed bounces")
            message(FATAL_ERROR "Missing fixed receiver cadence or incomplete warmup")
        endif()
    elseif(variant STREQUAL "shadeBalanced")
        if(NOT log MATCHES "iteration 13 [^\n]*moving lamps [0-9]+ x 4 .weak down to 1/4 rate" OR
           log MATCHES "iteration 12 [^\n]*fixed bounces")
            message(FATAL_ERROR "Incorrect Balanced emitter cadence")
        endif()
    elseif(log MATCHES "fixed bounces")
        message(FATAL_ERROR "Unexpected fixed receiver cadence for ${variant}")
    endif()
    if(variant STREQUAL "hw" AND NOT log MATCHES "BLAS refits 30")
        message(FATAL_ERROR "Missing plant acceleration updates\n${log}")
    endif()
    if(variant STREQUAL "velocity" AND NOT log MATCHES "GPU skin [1-9][0-9]+")
        message(FATAL_ERROR "Skin compute path was not exercised\n${log}")
    endif()
endfunction()
render(hw --rays hardware --debug ray-depth)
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
render(cpu --rays off --debug velocity --visibility --cpu-skinning)
render(normal --rays off --debug normal --visibility)
render(cpuNormal --rays off --debug normal --visibility --cpu-skinning)
render(coverage --rays hardware --debug coverage)
if(unsupported)
    return()
endif()
render(sampled --lighting night --sun-lux 0 --ev100 4.5 --rays hardware --debug cache-direct)
render(dense --lighting night --sun-lux 0 --ev100 4.5 --rays hardware --debug cache-direct --quality ultra)
# Cross the 32-frame warmup with both direct visibility algorithms. They
# must agree exactly, even when indirect work is distributed over frames.
set(mixed --fabric both --rays hardware --debug cache-indirect --fps 30 --frames 45)
foreach(mode IN ITEMS local full)
    render(${mode} ${mixed} --cache-update ${mode})
endforeach()
render(every ${mixed} --bounce-sampling full)
# Frame 44 is 44/30 seconds into the animation. Isolate moving pixels at
# that exact instant and compare each schedule with a converged pose.
render(movingMask --rays off --debug velocity --fabric both --fps 30 --first-frame 43 --frames 2)
render(converged ${mixed} --bounce-sampling full --scene-time 1.4666666666666666 --frames 192)
# Isolate the moving solar term. Keep the fixture list resident but at
# negligible power so the two shadow budgets see the same direct field.
set(day --fabric both --rays hardware --debug cache-direct --fps 30 --frames 45
    --sun-lux 85000 --sun-angle 195 64 --lamp-scale .000001)
render(sun ${day})
render(sunFull ${day} --bounce-sampling full)
# A zero solar budget cannot hide a local lamp. Every receiver must
# retain its original stratification at night, even after warmup.
set(dark --lighting night --sun-lux 0 --ev100 4.5 --rays hardware --debug cache-direct --frames 45)
render(night ${dark})
render(nightFull ${dark} --bounce-sampling full)
file(SHA256 "${prefix}night.exr" adaptive)
file(SHA256 "${prefix}nightFull.exr" fixed)
if(NOT adaptive STREQUAL fixed)
    message(FATAL_ERROR "Adaptive motion sampling changed lamp-only radiance")
endif()
# Point the artificial sun into the floor. Keep the daytime proposal
# threshold active but expose the shaded receivers for lamp light.
set(shaded --lighting night --sun-lux 85000 --sun-angle 0 -90 --ev100 4.5
    --rays hardware --debug cache-direct --frames 53)
render(shade ${shaded})
render(shadeDense ${shaded} --quality ultra)
render(shadeBalanced ${shaded} --quality balanced)
render(shadeVelocity --rays off --debug velocity --first-frame 51 --frames 2)
# A held pose gives both passes the same four samples on moving cards.
# Only fixed mesh lighting may differ. Test with the sun below the floor.
set(held ${shaded} --scene-time 1 --frames 2 --fabric both)
render(fixed ${held})
render(fixedDense ${held} --bounce-sampling full)
# Holding a pose must finish its direct integration exactly once, then
# resume stochastic sampling when animation starts again.
execute_process(COMMAND "${SANDBOX}" --validation --profile --smoke --garden citrus
    --breeze 3.8 2.3 --quality high --rays hardware --gi cache
    RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE errors TIMEOUT 150)
string(REGEX MATCHALL "settled lamps [1-9][0-9]+" holds "${log}")
list(LENGTH holds settled)
if(NOT status EQUAL 0 OR NOT log MATCHES "Validation errors: 0" OR errors MATCHES "VUID|undefined values" OR
   NOT settled EQUAL 1 OR NOT log MATCHES "moving lamps .*settled lamps .*moving lamps")
    message(FATAL_ERROR "Moving surface pause failed\n${log}\n${errors}")
endif()
execute_process(COMMAND "${COMPARE}" --check-plants "${prefix}" RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Garden motion regression at ${prefix}")
endif()
