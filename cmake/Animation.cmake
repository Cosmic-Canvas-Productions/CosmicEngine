add_library(CosmicAnimation STATIC
    Engine/Animation/Rig.hpp Engine/Animation/Rig.cpp)
add_library(Cosmic::Animation ALIAS CosmicAnimation)
target_link_libraries(CosmicAnimation PUBLIC CosmicCore "$<BUILD_INTERFACE:glm::glm>")
target_compile_definitions(CosmicAnimation PUBLIC GLM_FORCE_DEPTH_ZERO_TO_ONE)
cosmic_warnings(CosmicAnimation)

if(COSMIC_BUILD_SAMPLES)
    add_executable(CosmicRigTests Tests/Rig.cpp)
    target_link_libraries(CosmicRigTests PRIVATE Cosmic::Animation)
    cosmic_warnings(CosmicRigTests)
    add_test(NAME animation.rig COMMAND CosmicRigTests)
    set_tests_properties(animation.rig PROPERTIES TIMEOUT 90 LABELS cpu)
endif()
