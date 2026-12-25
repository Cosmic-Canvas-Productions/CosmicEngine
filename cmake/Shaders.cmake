# Record successful compilation separately from the embedded SPIR-V bytes.
# Build systems can then advance the dependency timestamp without invalidating
# a native consumer when a shader edit produces the same output.
function(cosmic_variant target source entry symbol definitions)
    set(dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    file(MAKE_DIRECTORY "${dir}")
    set(base "${dir}/${symbol}")
    set(finish "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/FinishShader.cmake")
    set(flags -I "${CMAKE_CURRENT_SOURCE_DIR}/Engine/Renderer"
        -entry ${entry} -target spirv -profile spirv_1_5 -matrix-layout-column-major -default-image-format-unknown
        ${definitions} -source-embed-style u32 -source-embed-name ${symbol})
    # Explicit recipe changes also invalidate generators that do not track
    # changes to a custom command's command line.
    file(GENERATE OUTPUT "${base}.recipe" CONTENT "${SLANGC}\n${source}\n${flags}\n${ARGN}\n")
    if(NOT EXISTS "${base}.refresh")
        file(TOUCH "${base}.refresh")
    endif()
    add_custom_command(OUTPUT "${base}.stamp"
        BYPRODUCTS "${base}.h"
        COMMAND ${CMAKE_COMMAND} -E touch "${base}.started"
        COMMAND "${SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/${source}" ${flags}
            -o "${base}.h" -depfile "${base}.d"
        COMMAND ${CMAKE_COMMAND} "-DBASE=${base}" -P "${finish}"
        DEPFILE "${base}.d"
        DEPENDS "${source}" "${SLANGC}" "${finish}" "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ShaderDigest.cmake" "${base}.recipe" "${base}.refresh" ${ARGN}
        COMMENT "Compiling shader ${symbol}"
        VERBATIM)
    target_sources(${target} PRIVATE "${base}.stamp")
    set_property(TARGET ${target} APPEND PROPERTY COSMIC_SHADERS "${symbol}")
endfunction()

function(cosmic_shader_inputs target)
    set(dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    get_property(names TARGET ${target} PROPERTY COSMIC_SHADERS)
    file(GENERATE OUTPUT "${dir}/${target}.list" CONTENT "${names}")
    # Visual Studio only tracks the primary output of a custom command.
    # Run one integrity pass per requested library before MSBuild evaluates
    # the rules. Refresh only damaged or missing outputs.
    add_custom_target(${target}ShaderInputs
        COMMAND ${CMAKE_COMMAND} "-DDIR=${dir}" "-DTARGET_NAME=${target}"
            -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/CheckShaders.cmake"
        VERBATIM)
    add_dependencies(${target} ${target}ShaderInputs)
    target_include_directories(${target} PRIVATE "${dir}")
endfunction()
