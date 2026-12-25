# Release-only Windows development kit. It must not be installed in game packages.
include(CMakePackageConfigHelpers)
set(_sdk_config lib/cmake/Cosmic)
set(_sdk CONFIGURATIONS Release COMPONENT CosmicSDK EXCLUDE_FROM_ALL)
foreach(lib IN ITEMS Renderer Gallery Diagnostics Application Animation Audio AudioOutput Canvas Core Storage Scene SceneRenderer Content ContentRenderer Surfaces Panorama Cloth SpirvReflect)
    set_property(TARGET Cosmic${lib} PROPERTY EXPORT_NAME ${lib})
endforeach()
install(TARGETS CosmicRenderer CosmicApplication CosmicAnimation CosmicAudio CosmicAudioOutput CosmicCanvas CosmicCore CosmicStorage CosmicScene CosmicSceneRenderer CosmicContent CosmicContentRenderer
    CosmicSurfaces CosmicPanorama CosmicCloth CosmicSpirvReflect CosmicGallery CosmicDiagnostics
    EXPORT CosmicTargets ARCHIVE DESTINATION lib ${_sdk})
install(EXPORT CosmicTargets NAMESPACE Cosmic:: DESTINATION "${_sdk_config}" ${_sdk})
install(TARGETS CosmicImport BakeEnvironment RUNTIME DESTINATION bin ${_sdk})
install(DIRECTORY Engine/Animation Engine/Audio Engine/Application Engine/Assets Engine/Content Engine/Core Engine/Diagnostics Engine/Renderer Engine/Scene Engine/Simulation Engine/Storage Engine/UI
    DESTINATION include ${_sdk} FILES_MATCHING PATTERN "*.hpp" PATTERN "Vulkan" EXCLUDE)
install(FILES Engine/Core/RigidBody.h DESTINATION include/Core ${_sdk})
install(FILES Engine/Platform/Input.hpp Engine/Platform/Controls.hpp Engine/Platform/PublishFile.hpp
    DESTINATION include/Platform ${_sdk})

# SDL is a private build dependency exposed to games as Cosmic::Window. Preserve
# its Windows link list, but replace SDL's source-tree headers with the local copy.
get_target_property(_sdk_window_libs SDL3-static INTERFACE_LINK_LIBRARIES)
list(REMOVE_ITEM _sdk_window_libs SDL3::Headers "$<TARGET_NAME:SDL3::Headers>")
install(FILES "$<TARGET_FILE:SDL3-static>" DESTINATION lib RENAME SDL3-static.lib ${_sdk})
install(DIRECTORY "${sdl3_SOURCE_DIR}/include/SDL3" "${sdl3_BINARY_DIR}/include-revision/SDL3"
    "${glm_SOURCE_DIR}/glm" DESTINATION include ${_sdk}
    FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp" PATTERN "*.inl")
_cosmic_install_data(share/Cosmic/Assets share/Cosmic/licenses ${_sdk})

configure_package_config_file(cmake/CosmicConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/CosmicConfig.cmake" INSTALL_DESTINATION "${_sdk_config}")
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/CosmicConfigVersion.cmake"
    COMPATIBILITY ExactVersion)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/CosmicConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/CosmicConfigVersion.cmake"
    cmake/Applications.cmake DESTINATION "${_sdk_config}" ${_sdk})

# Installing the native libraries never requires the optional source examples.
option(COSMIC_SDK_EXAMPLES "Install the editable Lightwell SDK example" ${COSMIC_BUILD_SAMPLES})
if(COSMIC_SDK_EXAMPLES)
install(FILES Samples/Lightwell/Board.hpp Samples/Lightwell/Board.cpp Samples/Lightwell/Gallery.hpp
    Samples/Lightwell/Editing.cpp Samples/Lightwell/Editing.hpp Samples/Lightwell/EditChecks.cpp
    Samples/Lightwell/Gallery.cpp Samples/Lightwell/Gallery.level Samples/Lightwell/Main.cpp
    Samples/Lightwell/StudioLayout.cpp Samples/Lightwell/StudioLayout.hpp
    Samples/Lightwell/CMakeLists.txt Samples/Lightwell/Player.md DESTINATION examples/Lightwell ${_sdk})
install(FILES Samples/Common/Inset.hpp
    Samples/Common/Pointer.hpp DESTINATION examples/Common ${_sdk})
endif()
install(FILES Documentation/LocalSDK.md DESTINATION . RENAME README.md ${_sdk})
install(FILES Documentation/Content.md Documentation/AssetRevisions.md Documentation/Animation.md
    Documentation/Audio.md Documentation/Canvas.md Documentation/GameRendering.md Documentation/Particles.md
    DESTINATION . ${_sdk})
install(FILES Tools/CharacterStudy/Mica.py Tools/CharacterStudy/Aster.py DESTINATION examples/Mica ${_sdk})
add_custom_target(CosmicNativeSDK DEPENDS CosmicRuntime CosmicImport BakeEnvironment)
