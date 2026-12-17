find_package(Threads REQUIRED)
add_library(CosmicCore STATIC Engine/Core/WorkBatch.hpp Engine/Core/WorkBatch.cpp
    Engine/Core/JobScheduler.hpp Engine/Core/JobScheduler.cpp
    Engine/Core/Actions.hpp
    Engine/Core/Paths.hpp
    Engine/Core/Diagnostics.hpp Engine/Core/Diagnostics.cpp
    Engine/Core/ScratchArena.hpp Engine/Core/ScratchArena.cpp
    Engine/Core/Telemetry.hpp Engine/Core/Telemetry.cpp Engine/Core/TraceOutput.cpp
    Engine/Core/FailureJournal.hpp Engine/Core/FailureJournal.cpp
    Engine/Core/Playback.hpp Engine/Core/Playback.cpp
    Engine/Core/FixedStepClock.hpp Engine/Core/FixedStepClock.cpp
    Engine/Core/FrameScheduler.hpp Engine/Core/FrameScheduler.cpp)
target_compile_features(CosmicCore PUBLIC cxx_std_23)
target_link_libraries(CosmicCore PRIVATE Threads::Threads)
target_include_directories(CosmicCore PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/Engine>" "$<INSTALL_INTERFACE:include>")
add_library(Cosmic::Core ALIAS CosmicCore)

function(cosmic_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /MP)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wno-missing-field-initializers)
    endif()
endfunction()
cosmic_warnings(CosmicCore)

function(cosmic_core_test target name source)
    add_executable(${target} ${source})
    target_link_libraries(${target} PRIVATE Cosmic::Core)
    cosmic_warnings(${target})
    add_test(NAME ${name} COMMAND ${target})
    set_tests_properties(${name} PROPERTIES LABELS cpu TIMEOUT 30)
endfunction()

if(COSMIC_BUILD_TESTS)
    enable_testing()
    cosmic_core_test(CosmicCoreTests core.clock Tests/Core.cpp)
    cosmic_core_test(CosmicActionTests core.actions Tests/Actions.cpp)
    cosmic_core_test(CosmicFrameTests core.frames Tests/FrameScheduler.cpp)
    cosmic_core_test(CosmicPlaybackTests core.playback Tests/Playback.cpp)
    cosmic_core_test(CosmicDiagnosticsTests core.diagnostics Tests/Diagnostics.cpp)
    cosmic_core_test(CosmicTelemetryTests core.telemetry Tests/Telemetry.cpp)
    cosmic_core_test(CosmicJobTests core.jobs Tests/JobScheduler.cpp)
    cosmic_core_test(CosmicScratchTests core.scratch Tests/ScratchArena.cpp)
endif()
