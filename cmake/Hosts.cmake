# The .NET player owns the scene bridge and renderer in one module.
# No C++ ownership or library views cross a DLL boundary. A regular
# C++ build still needs no CLR or NuGet packages.
add_library(CosmicOrbitHost SHARED EXCLUDE_FROM_ALL Player/Native/Player.cpp
    Engine/Interop/ScriptABI.h Engine/Interop/ScriptWorld.hpp Engine/Interop/ScriptWorld.cpp)
# Preserve the legacy build target and DLL name for previous launch scripts.
target_include_directories(CosmicOrbitHost PRIVATE Player/Native)
target_compile_definitions(CosmicOrbitHost PRIVATE CosmicNative_EXPORTS COSMIC_PLAYER)
target_sources(CosmicOrbitHost PRIVATE
    Player/Recording/Film.hpp Player/Recording/Film.cpp
    Engine/Interop/Runtime.h Engine/Interop/Runtime.cpp Engine/Interop/Play.hpp
    Player/Native/PlayerScene.hpp Engine/Interop/GameView.hpp
    Player/Native/PlayerStream.hpp Player/Native/PlayerStream.cpp
    Engine/Interop/SaveBridge.h Engine/Interop/SaveBridge.cpp)
target_sources(CosmicOrbitHost PRIVATE Engine/Interop/AudioBridge.h Engine/Interop/AudioBridge.cpp)
target_sources(CosmicOrbitHost PRIVATE Engine/UI/Flow.cpp)
target_compile_definitions(CosmicOrbitHost PRIVATE COSMIC_SOUND_OUTPUT)
target_link_libraries(CosmicOrbitHost PRIVATE Cosmic::Gallery Cosmic::Diagnostics
    Cosmic::ContentRenderer Cosmic::Application Cosmic::Storage Cosmic::AudioOutput)
cosmic_warnings(CosmicOrbitHost)
if(COSMIC_BUILD_TESTS)
    add_executable(CosmicFilmTests Tests/PlayerFilm.cpp Player/Recording/Film.cpp)
    target_link_libraries(CosmicFilmTests PRIVATE Cosmic::Scene SDL3::SDL3)
    cosmic_warnings(CosmicFilmTests)
    add_test(NAME player.film COMMAND CosmicFilmTests)
    set_tests_properties(player.film PROPERTIES LABELS "core;player" TIMEOUT 60)
endif()
# The optional editor can produce a playable folder without installing
# the native samples. Keep one list of runtime notices for both paths.
_cosmic_install_data(Assets licenses COMPONENT CosmicGameData EXCLUDE_FROM_ALL)
# Optional desktop editor. Its private copy of the scene bridge adds
# an in-process viewport while headless tools remain GPU independent.
add_library(CosmicStudioHost SHARED EXCLUDE_FROM_ALL
    Studio/Viewport/Viewport.h Studio/Viewport/Viewport.hpp Studio/Viewport/Viewport.cpp Studio/Viewport/Playback.hpp
    Studio/Viewport/Preview.cpp Studio/Viewport/MaterialBake.cpp
    Studio/Viewport/DragPreview.hpp Studio/Viewport/DragPreview.cpp
    Engine/Interop/Runtime.h Engine/Interop/Runtime.cpp Engine/Interop/Play.hpp
    Engine/Interop/ScriptABI.h Engine/Interop/ScriptWorld.hpp Engine/Interop/ScriptWorld.cpp)
target_compile_definitions(CosmicStudioHost PRIVATE CosmicNative_EXPORTS COSMIC_STUDIO)
target_include_directories(CosmicStudioHost PRIVATE Studio/Viewport)
target_sources(CosmicStudioHost PRIVATE Engine/Interop/SaveBridge.h Engine/Interop/SaveBridge.cpp)
target_sources(CosmicStudioHost PRIVATE Engine/Interop/AudioBridge.h Engine/Interop/AudioBridge.cpp)
target_sources(CosmicStudioHost PRIVATE Engine/UI/Flow.cpp)
target_compile_definitions(CosmicStudioHost PRIVATE COSMIC_SOUND_OUTPUT)
target_link_libraries(CosmicStudioHost PRIVATE Cosmic::Gallery CosmicPanorama Vulkan::Vulkan
    Cosmic::ContentRenderer Cosmic::Application Cosmic::Storage Cosmic::AudioOutput)
cosmic_warnings(CosmicStudioHost)
# Keep the importer current even for direct builds of the Studio host.
add_dependencies(CosmicStudioHost CosmicImport)

# Keep the editor's restricted workers out of the player and native SDK.
add_subdirectory(Studio/Restricted EXCLUDE_FROM_ALL)
add_custom_target(CosmicStudioWorkers DEPENDS CosmicGuard CosmicGuardCheck CosmicBitmap CosmicStl)
# Aggregate prerequisites in one MSBuild graph without selecting a sample.
add_custom_target(CosmicEditorHost DEPENDS CosmicStudioHost CosmicImport CosmicStudioWorkers)
add_custom_target(CosmicDesktopHosts DEPENDS CosmicEditorHost CosmicOrbitHost)
if(TARGET CosmicNativeSDK)
    add_custom_target(CosmicStudioPackage DEPENDS CosmicDesktopHosts CosmicNativeSDK)
    add_custom_target(CosmicPlayerPackage DEPENDS CosmicOrbitHost CosmicNativeSDK)
endif()
