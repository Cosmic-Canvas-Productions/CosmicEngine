function(compare_gather name extent)
    foreach(path IN ITEMS grouped fragment)
        execute_process(COMMAND "${SANDBOX}" --validation --size ${extent} --no-optics
            --rays hardware --gi cache --gather ${path} --ev100 10 --fps 30 ${ARGN}
            --capture "gather-${name}-${path}.exr"
            TIMEOUT 210 RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE errors)
        if(errors MATCHES "Hardware tracing requires|Surface GI requires|Grouped gather needs")
            message(STATUS "Grouped gather unavailable")
            set(unavailable TRUE PARENT_SCOPE)
            return()
        endif()
        if(NOT status EQUAL 0 OR NOT log MATCHES "Validation errors: 0" OR
           NOT log MATCHES "Indirect gather: ${path}" OR errors MATCHES "VUID|undefined values")
            message(FATAL_ERROR "${name} ${path} failed (${status})\n${log}\n${errors}")
        endif()
    endforeach()
endfunction()

# Two full-width bands with an odd width and a 65-row final band.
# Exercise short histories, both material queues, wet reflections and a
# camera cut with all rays scheduled before history becomes available.
compare_gather(regions 3105x1409 --quality high --frames 15 --tour --at 24
    --garden both --fabric both --breeze 3.8 2.3 --wet 0.6 --puddles 0.9 --fog .003)
if(unavailable)
    return()
endif()
compare_gather(cut 385x217 --quality balanced --tour --at 5.9 --frames 4 --sky atmosphere)
compare_gather(budget 385x217 --quality high --view 1 --frames 36 --debug ray-budget)
compare_gather(balanced 451x257 --quality balanced --tour --frames 36
    --garden citrus --fabric both --breeze 3.8 2.3)
compare_gather(spatial 513x297 --quality high --cut-sampling adaptive --tour --at 23.9 --frames 4
    --fabric both --wet 0.7 --puddles 0.9)
compare_gather(close 451x257 --quality ultra --frames 6 --sampling fixed --gbuffer
    --fabric both --breeze 3.8 2.3 --eye 5.2 4.12 -.53 --target 3.92 4.49 -2.37 --fov 64)
# The approach fills both layered lists. With fixed sampling the
# grouped and fragment paths must agree even at partial tile edges.
compare_gather(sheets 641x361 --quality high --sampling fixed --frames 17 --tour --at 28.5
    --garden both --fabric both --breeze 3.8 2.3 --sky atmosphere --fog .003)
function(capture_reflections name)
    execute_process(COMMAND "${SANDBOX}" --validation --offscreen --rays hardware --gi cache --gather grouped
        --size 2560x1440 --fps 30 --quality high --fog .003 --cut-sampling adaptive
        --garden both --fabric both --breeze 3.8 2.3 --sky atmosphere ${ARGN} --capture gather-${name}.exr
        TIMEOUT 210 RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE errors)
    if(NOT status EQUAL 0 OR NOT log MATCHES "Validation errors: 0" OR errors MATCHES "VUID|undefined values")
        message(FATAL_ERROR "${name} reflection capture failed (${status})\n${log}\n${errors}")
    endif()
endfunction()

# Exercise a settled FP16 history and a moving camera at the native High target.
capture_reflections(night --lighting night --sun-lux 0 --ev100 4.5 --view 3 --frames 181)
capture_reflections(wet --tour --at 6 --wet .58 --puddles .86 --ev100 11 --frames 61)
foreach(ev IN ITEMS 10 2)
    execute_process(COMMAND "${SANDBOX}" --validation --offscreen --rays hardware --gi cache --gather grouped
        --size 384x216 --fps 30 --quality high --frames 48 --taa off --no-optics --sky atmosphere --view 1
        --sampling fixed --debug variance --ev100 ${ev} --capture gather-ev${ev}.exr
        TIMEOUT 210 RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE errors)
    if(NOT status EQUAL 0 OR NOT log MATCHES "Validation errors: 0" OR errors MATCHES "VUID|undefined values")
        message(FATAL_ERROR "Diffuse variance at EV${ev} failed (${status})\n${log}\n${errors}")
    endif()
endforeach()
execute_process(COMMAND "${COMPARE}" --check-gather gather RESULT_VARIABLE status)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "Grouped ray queues changed the image")
endif()
