# Isolate temporal reconstruction from ray noise. Render the same two
# camera moves twice, at native and at 16 subpixel samples per pixel.
string(RANDOM LENGTH 12 ALPHABET abcdef0123456789 id)
set(dir "${CMAKE_CURRENT_BINARY_DIR}/temporal-${id}")
file(MAKE_DIRECTORY "${dir}")
function(draw start mode size aa)
    execute_process(COMMAND "${SANDBOX}" --validation --offscreen --rays off --gi off --ao off
        --quality high --tour --fps 30 --size ${size} --lighting night --lamp-scale .12
        --flashlight 2650 --wet .72 --puddles .88 --ev100 4.82 --frames 30
        --first-frame ${start} --taa ${aa} --sequence-exr "${dir}/${mode}${start}"
        TIMEOUT 120 RESULT_VARIABLE rc OUTPUT_VARIABLE log ERROR_VARIABLE errors)
    if(NOT rc EQUAL 0 OR NOT log MATCHES "Validation errors: 0" OR errors MATCHES "VUID|undefined values")
        message(FATAL_ERROR "${mode} ${start} failed (${rc})\n${log}\n${errors}")
    endif()
endfunction()
foreach(start 247 791)
    draw(${start} live 384x216 on)
    draw(${start} ref 1536x864 off)
endforeach()
execute_process(COMMAND "${COMPARE}" --check-temporal-hdr "${dir}" RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "Temporal highlights regression in ${dir}")
endif()

# Keep failed captures for diagnosis. Reclaim the large frame sequences
# created by this run after a successful comparison.
foreach(start 247 791)
    foreach(mode live ref)
        math(EXPR last "${start}+29")
        foreach(frame RANGE ${start} ${last})
            file(REMOVE "${dir}/${mode}${start}/frame-000${frame}.exr")
        endforeach()
    endforeach()
endforeach()
