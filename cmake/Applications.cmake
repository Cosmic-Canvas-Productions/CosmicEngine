# Link a native windowed application to Cosmic without importing a sample.
# SDL's headers and static runtime are part of the window contract.
function(cosmic_target_runtime target)
    target_link_libraries(${target} PRIVATE Cosmic::Application Cosmic::Renderer Cosmic::Window)
    get_target_property(runtime Cosmic::Renderer COSMIC_RUNTIME_DIR)
    if(runtime)
        set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded)
        set(display "${runtime}/Assets/Display.clut")
    else()
        set(display "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Engine/Renderer/Display.clut")
    endif()
    # Keep the display transform next to the executable even on a
    # multi-config generator or after a data-only rebuild.
    add_custom_target(${target}Display
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${target}>/Assets"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${display}" "$<TARGET_FILE_DIR:${target}>/Assets/Display.clut"
        DEPENDS "${display}"
        VERBATIM)
    add_dependencies(${target} ${target}Display)
endfunction()

# The display transform and license notices are shared by all clients in a
# package. FetchContent records source paths globally, including superbuilds.
function(cosmic_install_runtime)
    get_target_property(runtime Cosmic::Renderer COSMIC_RUNTIME_DIR)
    if(runtime)
        install(DIRECTORY "${runtime}/Assets" "${runtime}/licenses" DESTINATION .)
    else()
        _cosmic_install_data(Assets licenses)
    endif()
endfunction()

function(_cosmic_install_data assets licenses)
    include(FetchContent)
    foreach(dep IN ITEMS SDL3 glm VulkanMemoryAllocator)
        FetchContent_GetProperties(${dep})
    endforeach()
    set(root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/..")
    install(FILES "${root}/Engine/Renderer/Display.clut" DESTINATION "${assets}" ${ARGN})
    install(FILES "${root}/Documentation/Licenses/SPIRV-Reflect.txt"
                  "${root}/Documentation/Licenses/Display.md" DESTINATION "${licenses}" ${ARGN})
    install(FILES "${sdl3_SOURCE_DIR}/LICENSE.txt" DESTINATION "${licenses}" ${ARGN} RENAME SDL3.txt)
    install(FILES "${glm_SOURCE_DIR}/copying.txt" DESTINATION "${licenses}" ${ARGN} RENAME GLM.txt)
    get_target_property(jsonLicense Cosmic::Scene COSMIC_JSON_LICENSE)
    install(FILES "${jsonLicense}" DESTINATION "${licenses}" ${ARGN} RENAME yyjson.txt)
    get_target_property(contentLicenses Cosmic::Content COSMIC_IMPORT_LICENSES)
    install(FILES ${contentLicenses} DESTINATION "${licenses}" ${ARGN})
    install(FILES "${vulkanmemoryallocator_SOURCE_DIR}/LICENSE.txt" DESTINATION "${licenses}" ${ARGN} RENAME VulkanMemoryAllocator.txt)
endfunction()
