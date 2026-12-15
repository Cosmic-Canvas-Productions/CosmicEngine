cmake_minimum_required(VERSION 3.28)
project(CosmicComponentStudy LANGUAGES C CXX)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
set(CMAKE_CXX_EXTENSIONS OFF)
find_package(Cosmic CONFIG REQUIRED)
include(FetchContent)
set(FLECS_SHARED OFF)
set(FLECS_STATIC ON)
set(FLECS_TESTS OFF)
FetchContent_Declare(flecs
    URL "https://codeload.github.com/SanderMertens/flecs/zip/refs/tags/v4.2.0"
    URL_HASH SHA256=24ca87fa8f1d771266389bac3e97ff2fe3a0680b97ada490558e266b70f0dd45
    TLS_VERIFY ON EXCLUDE_FROM_ALL SYSTEM)
FetchContent_MakeAvailable(flecs)

add_library(CosmicYardStudy SHARED Simulation.cpp)
target_compile_features(CosmicYardStudy PRIVATE cxx_std_23)
target_link_libraries(CosmicYardStudy PRIVATE Cosmic::Scene Cosmic::Storage flecs::flecs_static)
target_compile_definitions(CosmicYardStudy PRIVATE COSMIC_GAMEPLAY_FAMILIES=64)
if(MSVC)
    target_compile_options(CosmicYardStudy PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
endif()
