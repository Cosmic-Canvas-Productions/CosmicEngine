function(compare_layers name backend)
    foreach(mode IN ITEMS full indexed)
        set(file "layers-${name}-${mode}.exr")
        execute_process(COMMAND "${SANDBOX}" --validation --offscreen --rays ${backend}
            --gi cache --card-layers ${mode} --no-optics --fps 30 ${ARGN} --capture "${file}"
            TIMEOUT 210 RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE errors)
        if(errors MATCHES "Hardware tracing requires|Surface GI requires|Grouped gather needs")
            message(STATUS "Skipping unavailable ${backend} layers in ${name}")
            return()
        endif()
        if(NOT status EQUAL 0 OR NOT log MATCHES "Validation errors: 0" OR
           errors MATCHES "VUID|undefined values" OR NOT log MATCHES "Rendered offscreen")
            message(FATAL_ERROR "${name} ${mode} failed (${status})\n${log}\n${errors}")
        endif()
        file(SHA256 "${file}" digest)
        if(mode STREQUAL "full")
            if(log MATCHES "Surface layer index:")
                message(FATAL_ERROR "Full comparison used the layer index")
            endif()
            set(reference "${digest}")
        else()
            if(NOT log MATCHES "Surface layer index: [1-9][0-9]* deep cells")
                message(FATAL_ERROR "Did not exercise indexed layer lookup")
            endif()
            if(NOT digest STREQUAL reference)
                message(FATAL_ERROR "Layer index changed linear HDR output of ${name}")
            endif()
            message(STATUS "Matching HDR for ${name} (${backend})")
        endif()
    endforeach()
endfunction()

# Cover both queue implementations, mist, moving receivers and GI misses.
compare_layers(garden hardware --quality high --size 641x361 --frames 29 --tour --at 5.7
    --gather grouped --sky atmosphere --fog .003 --wet .72 --puddles .88
    --garden both --fabric both --breeze 3.8 2.3)
compare_layers(raw hardware --quality balanced --size 339x191 --frames 11 --gather fragment
    --view 1 --cache-mib 64 --gbuffer)
compare_layers(fallback software --quality balanced --size 243x137 --frames 5 --view 2 --fog .002)
