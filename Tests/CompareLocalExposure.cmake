function(render name)
    execute_process(COMMAND "${SANDBOX}" --validation --size 385x217 --ev100 11
        --rays off --taa off --ao off --vignette 0 --bloom 0 ${ARGN}
        --capture "local-exposure-${name}.exr"
        RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE errors TIMEOUT 65)
    if(errors MATCHES "Local exposure requires 16x16|Automatic exposure requires|Query local exposure volume")
        message(STATUS "Local exposure unavailable")
        set(unsupported TRUE PARENT_SCOPE)
    elseif(NOT status EQUAL 0 OR NOT log MATCHES "Validation errors: 0" OR errors MATCHES "VUID|undefined values")
        message(FATAL_ERROR "${name} failed\n${log}\n${errors}")
    endif()
endfunction()

# Both partial cells are one pixel wide. Compare the meter and raw image
# with identical settings before testing independent halves of the curve.
render(raw --local-exposure 1 --meter auto)
if(unsupported)
    return()
endif()
render(source --no-optics)
render(neutral --local-exposure 1 --local-contrast 1 1 --capture-lens)
render(auto --meter auto --capture-lens)
render(local --meter auto --local-exposure 1 --capture-lens)
render(manual --local-exposure 0.72 --local-contrast 0.4 0.24 --capture-lens)
render(highlights --local-exposure 1 --local-contrast 1 0.25 --capture-lens)
render(shadows --local-exposure 1 --local-contrast 0.35 1 --capture-lens)
execute_process(COMMAND "${COMPARE}" --check-local-exposure local-exposure RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Bilateral exposure regression")
endif()
