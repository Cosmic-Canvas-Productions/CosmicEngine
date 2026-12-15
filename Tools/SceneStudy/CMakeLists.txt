cmake_minimum_required(VERSION 3.28)
project(CosmicSceneStudy LANGUAGES C CXX)

# A separate SDK consumer keeps this evaluation and its dependency out of
# the engine, sample players, CPU-only configuration and installed kit.
find_package(Cosmic CONFIG REQUIRED)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
set(FLECS_SHARED OFF)
set(FLECS_STATIC ON)
set(FLECS_TESTS OFF)
FetchContent_Declare(flecs
    URL "https://codeload.github.com/SanderMertens/flecs/zip/refs/tags/v4.2.0"
    URL_HASH SHA256=24ca87fa8f1d771266389bac3e97ff2fe3a0680b97ada490558e266b70f0dd45
    TLS_VERIFY ON
    EXCLUDE_FROM_ALL SYSTEM)
FetchContent_MakeAvailable(flecs)

add_executable(CosmicSceneStudy Main.cpp)
target_link_libraries(CosmicSceneStudy PRIVATE Cosmic::Renderer Cosmic::Scene flecs::flecs_static)
target_compile_features(CosmicSceneStudy PRIVATE cxx_std_23)
if(MSVC)
    target_compile_options(CosmicSceneStudy PRIVATE /W4 /permissive- /utf-8)
endif()

enable_testing()
foreach(backend IN ITEMS dense parent childof cosmic cosmic4)
    add_test(NAME scene.study.${backend} COMMAND CosmicSceneStudy ${backend} --check)
    set_tests_properties(scene.study.${backend} PROPERTIES TIMEOUT 60)
endforeach()
