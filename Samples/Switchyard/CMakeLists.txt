cmake_minimum_required(VERSION 3.28)
project(CosmicSwitchyard LANGUAGES C CXX)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
set(CMAKE_CXX_EXTENSIONS OFF)

# Only this external game needs Flecs. No dependency is exported to the
# engine, native SDK, managed player or other projects.
include(FetchContent)
set(FLECS_SHARED OFF)
set(FLECS_STATIC ON)
set(FLECS_TESTS OFF)
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../cmake/Inputs.cmake")
    include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/Inputs.cmake")
    cosmic_archive(flecs flecs-4.2.0.zip)
else()
    # Also support a standalone copy of this module.
    FetchContent_Declare(flecs
        URL "https://codeload.github.com/SanderMertens/flecs/zip/refs/tags/v4.2.0"
        URL_HASH SHA256=24ca87fa8f1d771266389bac3e97ff2fe3a0680b97ada490558e266b70f0dd45
        TLS_VERIFY ON
        EXCLUDE_FROM_ALL SYSTEM)
endif()
FetchContent_MakeAvailable(flecs)
configure_file("${flecs_SOURCE_DIR}/LICENSE" "${CMAKE_CURRENT_BINARY_DIR}/Flecs.txt" COPYONLY)

function(switchyard_target name)
    target_compile_features(${name} PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(${name} PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
    endif()
endfunction()

add_library(Switchyard SHARED Switchyard.cpp)
target_compile_definitions(Switchyard PRIVATE SY_EXPORTS)
target_link_libraries(Switchyard PRIVATE flecs::flecs_static)
switchyard_target(Switchyard)
set_target_properties(Switchyard PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN TRUE)

include(CTest)
if(BUILD_TESTING)
    add_executable(SwitchyardTests Tests.cpp)
    target_link_libraries(SwitchyardTests PRIVATE Switchyard)
    switchyard_target(SwitchyardTests)
    add_test(NAME switchyard.simulation COMMAND SwitchyardTests)
    add_test(NAME switchyard.parallel COMMAND SwitchyardTests parallel)
    set_tests_properties(switchyard.simulation switchyard.parallel PROPERTIES TIMEOUT 180)

    add_executable(SwitchyardClient Client.c)
    target_compile_features(SwitchyardClient PRIVATE c_std_17)
    target_link_libraries(SwitchyardClient PRIVATE Switchyard)
    add_test(NAME switchyard.client COMMAND SwitchyardClient)

    # Compile a private copy into the allocation probe. Replacement new
    # and access to Flecs counters stay entirely outside the shipped DLL.
    add_executable(SwitchyardProbe Probe.cpp Switchyard.cpp)
    target_compile_definitions(SwitchyardProbe PRIVATE SY_STATIC)
    target_link_libraries(SwitchyardProbe PRIVATE flecs::flecs_static)
    switchyard_target(SwitchyardProbe)
    add_test(NAME switchyard.probe COMMAND SwitchyardProbe --check)
endif()
