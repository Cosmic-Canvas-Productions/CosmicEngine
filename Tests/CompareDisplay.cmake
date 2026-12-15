foreach(view IN ITEMS aces agx)
    execute_process(COMMAND "${SANDBOX}" --validation --orrery --tonemap "${view}" --color-chart --capture "${view}-chart.png"
        RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE errors TIMEOUT 90)
    if(NOT status EQUAL 0 OR NOT log MATCHES "Validation errors: 0" OR errors MATCHES "VUID")
        message(FATAL_ERROR "Display chart failed\n${log}\n${errors}")
    endif()
endforeach()
execute_process(COMMAND "${COMPARE}" --display-reference "${CMAKE_CURRENT_LIST_DIR}/DisplayReference.rgb"
    aces-chart.png agx-chart.png RESULT_VARIABLE status)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "Display comparison failed")
endif()
