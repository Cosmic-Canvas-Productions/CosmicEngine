# The .NET player owns the scene bridge and renderer in one module.
# No C++ ownership or library views cross a DLL boundary. A regular
# C++ build still needs no CLR or NuGet packages.
add_library(CosmicOrbitHost SHARED EXCLUDE_FROM_ALL Samples/Orbit/Player.cpp Samples/Common/Benchmark.cpp
    Samples/Lightwell/Gallery.cpp Samples/Lightwell/Board.cpp
    Engine/Managed/ScriptABI.h Engine/Managed/ScriptWorld.hpp Engine/Managed/ScriptWorld.cpp)
target_compile_definitions(CosmicOrbitHost PRIVATE CosmicNative_EXPORTS COSMIC_PLAYER)
target_sources(CosmicOrbitHost PRIVATE
    Player/Recording/Film.hpp Player/Recording/Film.cpp
    Engine/Managed/Runtime.h Engine/Managed/Runtime.cpp Engine/Managed/Play.hpp
    Engine/Managed/PlayerScene.hpp Engine/Managed/GameView.hpp
    Engine/Managed/PlayerStream.hpp Engine/Managed/PlayerStream.cpp
    Engine/Managed/SaveBridge.h Engine/Managed/SaveBridge.cpp)
target_sources(CosmicOrbitHost PRIVATE Engine/Managed/AudioBridge.h Engine/Managed/AudioBridge.cpp)
target_compile_definitions(CosmicOrbitHost PRIVATE COSMIC_SOUND_OUTPUT)
target_link_libraries(CosmicOrbitHost PRIVATE Cosmic::ContentRenderer Cosmic::Application Cosmic::Storage Cosmic::AudioOutput)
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
    Tools/Studio/Viewport.h Tools/Studio/Viewport.hpp Tools/Studio/Viewport.cpp Tools/Studio/Playback.hpp
    Tools/Studio/DragPreview.hpp Tools/Studio/DragPreview.cpp
    Samples/Lightwell/Gallery.cpp Samples/Lightwell/Board.cpp
    Engine/Managed/Runtime.h Engine/Managed/Runtime.cpp Engine/Managed/Play.hpp
    Engine/Managed/ScriptABI.h Engine/Managed/ScriptWorld.hpp Engine/Managed/ScriptWorld.cpp)
target_compile_definitions(CosmicStudioHost PRIVATE CosmicNative_EXPORTS COSMIC_STUDIO)
target_include_directories(CosmicStudioHost PRIVATE Tools/Studio)
target_sources(CosmicStudioHost PRIVATE Engine/Managed/SaveBridge.h Engine/Managed/SaveBridge.cpp)
target_sources(CosmicStudioHost PRIVATE Engine/Managed/AudioBridge.h Engine/Managed/AudioBridge.cpp)
target_compile_definitions(CosmicStudioHost PRIVATE COSMIC_SOUND_OUTPUT)
target_link_libraries(CosmicStudioHost PRIVATE Cosmic::ContentRenderer Cosmic::Application Cosmic::Storage Cosmic::AudioOutput)
cosmic_warnings(CosmicStudioHost)
