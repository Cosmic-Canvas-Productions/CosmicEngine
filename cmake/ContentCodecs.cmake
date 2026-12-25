# Private glTF decoders only. Keep upstream projects, tools and package
# installation rules out of the parent build. The SDK links these objects
# into CosmicContent so downstream games can also link their own codecs.
cosmic_archive(cosmic_draco draco-1.5.9.zip SOURCE_SUBDIR cosmic-manual-build)
cosmic_archive(cosmic_meshopt meshoptimizer-1.3.zip SOURCE_SUBDIR cosmic-manual-build)
FetchContent_MakeAvailable(cosmic_draco cosmic_meshopt)

# Matches DRACO_GLTF_BITSTREAM in Draco's draco_options.cmake.
file(MAKE_DIRECTORY "${import_dir}/draco")
file(CONFIGURE OUTPUT "${import_dir}/draco/draco_features.h" CONTENT [=[
#pragma once
#define DRACO_MESH_COMPRESSION_SUPPORTED
#define DRACO_NORMAL_ENCODING_SUPPORTED
#define DRACO_STANDARD_EDGEBREAKER_SUPPORTED
]=])
set(draco_sources
    attributes/attribute_octahedron_transform.cc
    attributes/attribute_quantization_transform.cc
    attributes/attribute_transform.cc
    attributes/geometry_attribute.cc
    attributes/point_attribute.cc
    compression/attributes/attributes_decoder.cc
    compression/attributes/sequential_attribute_decoder.cc
    compression/attributes/sequential_attribute_decoders_controller.cc
    compression/attributes/sequential_integer_attribute_decoder.cc
    compression/attributes/sequential_normal_attribute_decoder.cc
    compression/attributes/sequential_quantization_attribute_decoder.cc
    compression/bit_coders/adaptive_rans_bit_decoder.cc
    compression/bit_coders/direct_bit_decoder.cc
    compression/bit_coders/rans_bit_decoder.cc
    compression/bit_coders/symbol_bit_decoder.cc
    compression/decode.cc
    compression/draco_compression_options.cc
    compression/entropy/symbol_decoding.cc
    compression/mesh/mesh_decoder.cc
    compression/mesh/mesh_edgebreaker_decoder.cc
    compression/mesh/mesh_edgebreaker_decoder_impl.cc
    compression/mesh/mesh_sequential_decoder.cc
    compression/point_cloud/point_cloud_decoder.cc
    core/bit_utils.cc
    core/data_buffer.cc
    core/decoder_buffer.cc
    core/divide.cc
    core/draco_types.cc
    core/hash_utils.cc
    core/options.cc
    core/quantization_utils.cc
    mesh/corner_table.cc
    mesh/mesh.cc
    mesh/mesh_attribute_corner_table.cc
    metadata/geometry_metadata.cc
    metadata/metadata.cc
    metadata/metadata_decoder.cc
    point_cloud/point_cloud.cc)
list(TRANSFORM draco_sources PREPEND "${cosmic_draco_SOURCE_DIR}/src/draco/")
add_library(CosmicMeshDecoders OBJECT ${draco_sources}
    "${cosmic_meshopt_SOURCE_DIR}/src/indexcodec.cpp"
    "${cosmic_meshopt_SOURCE_DIR}/src/vertexcodec.cpp"
    "${cosmic_meshopt_SOURCE_DIR}/src/vertexfilter.cpp")
target_compile_features(CosmicMeshDecoders PRIVATE cxx_std_17)
set_target_properties(CosmicMeshDecoders PROPERTIES POSITION_INDEPENDENT_CODE ON)
set(codec_includes "${import_dir}" "${cosmic_meshopt_SOURCE_DIR}/src" "${cosmic_draco_SOURCE_DIR}/src")
target_include_directories(CosmicMeshDecoders SYSTEM PRIVATE ${codec_includes})

# Prefix the decoder namespace and the C entry points exported from the
# three meshoptimizer translation units. Keep all aliases private.
set(codec_symbols draco=cosmic_private_draco)
foreach(symbol IN ITEMS encodeVertexBufferLevel encodeVertexBuffer encodeVertexBufferBound
    encodeVertexVersion decodeVertexVersion decodeVertexBuffer encodeIndexBuffer encodeIndexBufferBound
    encodeIndexVersion decodeIndexVersion decodeIndexBuffer encodeIndexSequence encodeIndexSequenceBound
    decodeIndexSequence decodeFilterOct decodeFilterQuat decodeFilterExp decodeFilterColor
    encodeFilterOct encodeFilterQuat encodeFilterExp encodeFilterColor)
    list(APPEND codec_symbols "meshopt_${symbol}=cosmic_meshopt_${symbol}")
endforeach()
target_compile_definitions(CosmicMeshDecoders PRIVATE ${codec_symbols})
target_include_directories(CosmicContent SYSTEM PRIVATE ${codec_includes})
set_property(SOURCE Engine/Content/Compression.cpp APPEND PROPERTY COMPILE_DEFINITIONS ${codec_symbols})
target_sources(CosmicContent PRIVATE $<TARGET_OBJECTS:CosmicMeshDecoders>)
configure_file("${cosmic_draco_SOURCE_DIR}/LICENSE" "${import_dir}/draco.txt" COPYONLY)
configure_file("${cosmic_meshopt_SOURCE_DIR}/LICENSE.md" "${import_dir}/meshoptimizer.txt" COPYONLY)
set_property(TARGET CosmicContent APPEND PROPERTY COSMIC_IMPORT_LICENSES
    "${import_dir}/draco.txt" "${import_dir}/meshoptimizer.txt")

include("${CMAKE_CURRENT_LIST_DIR}/TextureCodecs.cmake")
