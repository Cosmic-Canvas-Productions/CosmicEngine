# Isolate the same unoccluded light integral in the actual Sponza scene.
# The reference visits 512 triangle samples per source at a small extent.
function(draw name)
    execute_process(COMMAND "${SANDBOX}" --validation --size 480x270 --frames 1 --ev100 6
        --quality high --sun-lux 0 --sky-lux 0 --rays off --taa off --no-optics
        ${ARGN} --capture "raster-light-${name}.exr"
        RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE errors TIMEOUT 90)
    if(NOT status EQUAL 0 OR NOT log MATCHES "Validation errors: 0" OR errors MATCHES "VUID|undefined values")
        message(FATAL_ERROR "${name} failed\n${log}\n${errors}")
    endif()
endfunction()
function(study name)
    draw(${name} ${ARGN})
    draw(${name}-dense ${ARGN} --raster-light-samples 512)
    draw(${name}-fixed ${ARGN} --raster-light-samples 24)
endfunction()
study(arcade --view 3)
study(lamp --eye 1.825 2.92 -3.8 --target 2.284 4.02 -4.92 --fov 47)
study(wet --view 1 --wet .65 --puddles .95)
study(textile --fabric both --eye 5.2 4.12 -.53 --target 3.92 4.49 -2.37 --fov 64)
execute_process(COMMAND "${COMPARE}" --check-raster-lights raster-light RESULT_VARIABLE status)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "Unoccluded mesh-light comparison failed")
endif()
