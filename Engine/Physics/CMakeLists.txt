cmake_minimum_required(VERSION 3.28)
project(CosmicPhysics LANGUAGES C CXX)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
if(MSVC)
    # Jolt otherwise appends /Zi even to Release. Embedded records avoid a
    # shared compiler PDB and keep symbols in debug and development builds.
    set(CMAKE_POLICY_DEFAULT_CMP0141 NEW)
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
    set(GENERATE_DEBUG_SYMBOLS OFF)
endif()
include(CTest)
include(FetchContent)

# Only the physics module links Jolt. Its allocator, factory, build
# settings and types stay private to this binary.
set(JPH_BUILD_SHARED_LIBS OFF)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY ON)
set(CPP_EXCEPTIONS_ENABLED ON)
set(CPP_RTTI_ENABLED ON)
set(OVERRIDE_CXX_FLAGS OFF)
set(ENABLE_INSTALL OFF)
set(INTERPROCEDURAL_OPTIMIZATION OFF)
set(CROSS_PLATFORM_DETERMINISTIC ON)
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF)
set(PROFILER_IN_DEBUG_AND_RELEASE OFF)
set(ENABLE_ALL_WARNINGS OFF)
set(ENABLE_OBJECT_STREAM OFF)
set(JPH_USE_DX12 OFF)
set(JPH_USE_VK OFF)
set(JPH_USE_MTL OFF)
set(JPH_USE_CPU_COMPUTE OFF)

# Use the x64 baseline. Never deploy a library compiled for the build
# PC's instruction set by accident.
foreach(feature SSE4_1 SSE4_2 AVX AVX2 AVX512 LZCNT TZCNT F16C FMADD)
    set(USE_${feature} OFF)
endforeach()
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../cmake/Inputs.cmake")
    include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/Inputs.cmake")
    cosmic_archive(JoltPhysics jolt-5.7.0.zip SOURCE_SUBDIR Build)
else()
    # Also support a standalone copy of this module.
    FetchContent_Declare(JoltPhysics
        URL "https://codeload.github.com/jrouwe/JoltPhysics/zip/refs/tags/v5.7.0"
        URL_HASH SHA256=e98f1c5b3e7227a96e7aef9c7ffc25fb35bb1cfe16c69207442bd4c1a447d924
        TLS_VERIFY ON
        SOURCE_SUBDIR Build
        EXCLUDE_FROM_ALL SYSTEM)
endif()
FetchContent_MakeAvailable(JoltPhysics)
configure_file("${joltphysics_SOURCE_DIR}/LICENSE" "${CMAKE_CURRENT_BINARY_DIR}/Jolt.txt" COPYONLY)

function(cosmic_physics_target name)
    target_compile_features(${name} PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(${name} PRIVATE /W4 /WX /permissive- /utf-8 /EHsc /fp:precise)
    else()
        target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic -ffp-contract=off)
    endif()
endfunction()

add_library(CosmicPhysics SHARED Physics.cpp)
target_compile_definitions(CosmicPhysics PRIVATE COSMIC_PHYSICS_BUILD)
target_link_libraries(CosmicPhysics PRIVATE Jolt::Jolt)
cosmic_physics_target(CosmicPhysics)
set_target_properties(CosmicPhysics PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN TRUE)

if(BUILD_TESTING)
    add_executable(CosmicPhysicsClient Client.c)
    target_compile_features(CosmicPhysicsClient PRIVATE c_std_17)
    target_link_libraries(CosmicPhysicsClient PRIVATE CosmicPhysics)
    add_test(NAME physics.client COMMAND CosmicPhysicsClient)

    add_executable(CosmicPhysicsTests Tests.cpp)
    target_link_libraries(CosmicPhysicsTests PRIVATE CosmicPhysics)
    cosmic_physics_target(CosmicPhysicsTests)
    foreach(check validation mechanics geometry collision sensors sphere limits sleep membership bulk delta storage queries motion determinism parallel)
        add_test(NAME physics.${check} COMMAND CosmicPhysicsTests ${check})
        set_tests_properties(physics.${check} PROPERTIES TIMEOUT 180)
    endforeach()

    # Replacement allocation hooks stay out of the shipped library.
    add_executable(CosmicPhysicsProbe Probe.cpp Physics.cpp)
    target_compile_definitions(CosmicPhysicsProbe PRIVATE COSMIC_PHYSICS_STATIC COSMIC_PHYSICS_PROBE)
    target_link_libraries(CosmicPhysicsProbe PRIVATE Jolt::Jolt)
    cosmic_physics_target(CosmicPhysicsProbe)
    add_test(NAME physics.allocations COMMAND CosmicPhysicsProbe --check)
endif()
