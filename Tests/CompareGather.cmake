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

# Four partial regions of unequal size, including a 65 by 33 corner.
# Exercise short histories, both material queues, wet reflections and a
# camera cut with all rays scheduled before history becomes available.
compare_gather(regions 2113x1057 --quality high --frames 15 --tour --at 24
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
execute_process(COMMAND "${COMPARE}" --check-gather gather RESULT_VARIABLE status)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "Grouped ray queues changed the image")
endif()
