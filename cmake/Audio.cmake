add_library(CosmicAudio STATIC
    Engine/Audio/Clip.hpp Engine/Audio/Clip.cpp
    Engine/Audio/Mixer.hpp Engine/Audio/Mixer.cpp
    Engine/Audio/Transport.hpp Engine/Audio/Transport.cpp)
add_library(Cosmic::Audio ALIAS CosmicAudio)
target_link_libraries(CosmicAudio PUBLIC CosmicCore)
cosmic_warnings(CosmicAudio)

function(cosmic_audio_test target name source)
    add_executable(${target} ${source})
    target_link_libraries(${target} PRIVATE Cosmic::Audio)
    cosmic_warnings(${target})
    add_test(NAME ${name} COMMAND ${target})
    set_tests_properties(${name} PROPERTIES TIMEOUT 90 LABELS cpu)
endfunction()

if(COSMIC_BUILD_SAMPLES)
    cosmic_audio_test(CosmicClipTests audio.clip Tests/AudioClip.cpp)
    cosmic_audio_test(CosmicMixerTests audio.mixer Tests/AudioMixer.cpp)
    cosmic_audio_test(CosmicTransportTests audio.transport Tests/AudioTransport.cpp)
endif()
