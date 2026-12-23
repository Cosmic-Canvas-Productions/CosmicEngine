# Current and previous reference frames describe both the soft boundary
# and pixels that have gone completely from light to shadow (or back).
string(RANDOM LENGTH 12 ALPHABET abcdef0123456789 id)
set(dir "${CMAKE_CURRENT_BINARY_DIR}/penumbra-${id}")
function(sequence label)
    foreach(view IN ITEMS filtered-sun sun-reference)
        execute_process(COMMAND "${SANDBOX}" --validation --size 451x257 --fps 30 --frames 26
            --quality high
            --rays hardware --gi cache --taa off --ao off --no-optics --debug ${view} ${ARGN}
            --sequence-exr "${dir}/${label}-${view}" TIMEOUT 150
            RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE errors)
        if(errors MATCHES "Hardware tracing requires|Surface GI requires|Atmospheric sky requires")
            message(STATUS "Solar ray reference unavailable")
            set(unavailable TRUE PARENT_SCOPE)
            return()
        endif()
        if(NOT status EQUAL 0 OR NOT log MATCHES "Validation errors: 0" OR errors MATCHES "VUID|undefined values")
            message(FATAL_ERROR "${label} ${view} failed\n${log}\n${errors}")
        endif()
    endforeach()
endfunction()
set(sun --sun-time 2026-06-21T11:24:00Z)
sequence(fast ${sun} --day-rate 960)
if(unavailable)
    return()
endif()
sequence(slow ${sun} --day-rate 240)
sequence(cloth ${sun} --day-rate 1440 --fabric both --breeze 3.8 2.3)
sequence(still --sky atmosphere --view 1)
# A changing world under a fixed sun must retain both still edges and
# fast shadows. The orbit cases above force a separate response.
sequence(casters --sky atmosphere --view 1 --garden both --fabric both --breeze 3.8 2.3)
# Verify final HDR as well. Temporal color reconstruction can reintroduce
# a delayed shadow after the visibility filter has already tracked it.
function(lighting name)
    execute_process(COMMAND "${SANDBOX}" --validation --size 451x257 --fps 30 --quality high
        --sun-time 2026-06-21T11:24:00Z --day-rate 960 --rays hardware --no-optics --ev100 10
        ${ARGN} --capture "${dir}/${name}.exr" TIMEOUT 150
        RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE errors)
    if(NOT status EQUAL 0 OR NOT log MATCHES "Validation errors: 0" OR errors MATCHES "VUID|undefined values")
        message(FATAL_ERROR "${name} lighting failed\n${log}\n${errors}")
    endif()
endfunction()
lighting(reference --path-trace --spp 8 --subframes 32 --first-frame 25 --frames 1 --seed 237)
lighting(native --gi cache --taa on --frames 26)
lighting(upscaled --gi cache --taa on --render-scale .6666667 --frames 26)
execute_process(COMMAND "${COMPARE}" --check-penumbra "${dir}" RESULT_VARIABLE status)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "Moving sun visibility diverged from the disk integral")
endif()
