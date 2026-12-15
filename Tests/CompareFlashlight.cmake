# Follow the attached light for 48 frames. Reproduce its final camera
# pose and beam with a static 512-sample path-traced reference.
string(RANDOM LENGTH 12 ALPHABET abcdef0123456789 id)
set(dir "${CMAKE_CURRENT_BINARY_DIR}/beam-${id}")
file(MAKE_DIRECTORY "${dir}")
function(draw file)
    execute_process(COMMAND "${SANDBOX}" --validation --offscreen --rays hardware --quality high
        --size 641x361 --fps 30 --lighting night --lamp-scale .12 --flashlight 2650
        --wet .72 --puddles .88 --ev100 4.82 ${ARGN} --capture "${dir}/${file}.exr"
        TIMEOUT 150 RESULT_VARIABLE rc OUTPUT_VARIABLE log ERROR_VARIABLE errors)
    if(errors MATCHES "Hardware tracing requires|Surface GI requires|Path tracing requires lit mode")
        message(STATUS "Beam comparison unavailable")
        set(unsupported TRUE PARENT_SCOPE)
    elseif(NOT rc EQUAL 0 OR NOT log MATCHES "Validation errors: 0" OR errors MATCHES "VUID|undefined values")
        message(FATAL_ERROR "${file} failed (${rc})\n${log}\n${errors}")
    endif()
endfunction()
# Include a close encounter with a lit window seam (488) and a distant
# group of fixtures moving through only a few pixels (800).
set(frames 80 488 620 675 800)
set(seconds 2.6666666666666665 16.266666666666666 20.666666666666668 22.5 26.666666666666668)
foreach(index time IN ZIP_LISTS frames seconds)
    math(EXPR start "${index}-47")
    draw(${index}-live --tour --gi cache --first-frame ${start} --frames 48)
    if(unsupported)
        return()
    endif()
    draw(${index}-ref --at ${time} --path-trace --spp 8 --bounces 5 --frames 64)
    if(unsupported)
        return()
    endif()
endforeach()
execute_process(COMMAND "${COMPARE}" --check-moving-lights "${dir}" RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "Moving light quality regression in ${dir}")
endif()
