#include "GltfReader.h"

#include <draco/compression/decode.h>
#include <draco/compression/point_cloud/point_cloud_decoder.h>
#include <draco/core/varint_decoding.h>
#include <draco/metadata/metadata_decoder.h>
#include <meshoptimizer.h>
#include <algorithm>
#include <cstring>

namespace cosmic::content::detail {
namespace {
using Payload = std::vector<uint8_t>;

void reserveDecoded(uint64_t& used,uint64_t size) {
    require(size && size<=maxSource && size<=maxCooked-used,
            "Expanded glTF streams exceed the conversion budget");
    used+=size;
}

void decodeView(Payload& output,const cgltf_meshopt_compression& codec,Bytes source) {
    const auto count=codec.count, stride=codec.stride;
    int status{};
    switch (codec.mode) {
    case cgltf_meshopt_compression_mode_attributes:
        require(stride%4==0 && stride<=256 &&
                (codec.is_khr || meshopt_decodeVertexVersion(source.data(),source.size())==0),
                "Invalid meshopt attribute stride or codec version");
        status=meshopt_decodeVertexBuffer(output.data(),count,stride,source.data(),source.size());
        break;
    case cgltf_meshopt_compression_mode_triangles:
        require((stride==2 || stride==4) && count%3==0 && !codec.filter,"Invalid meshopt triangle view");
        status=meshopt_decodeIndexBuffer(output.data(),count,stride,source.data(),source.size());
        break;
    case cgltf_meshopt_compression_mode_indices:
        require((stride==2 || stride==4) && !codec.filter,"Invalid meshopt index view");
        status=meshopt_decodeIndexSequence(output.data(),count,stride,source.data(),source.size());
        break;
    default: throw std::invalid_argument("Unknown meshopt mode");
    }
    require(!status,"Cannot decode compressed meshopt data");
    switch (codec.filter) {
    case cgltf_meshopt_compression_filter_none: break;
    case cgltf_meshopt_compression_filter_octahedral:
        require(stride==4 || stride==8,"Invalid meshopt octahedral stride");
        meshopt_decodeFilterOct(output.data(),count,stride);
        break;
    case cgltf_meshopt_compression_filter_quaternion:
        require(stride==8,"Invalid meshopt quaternion stride");
        meshopt_decodeFilterQuat(output.data(),count,stride);
        break;
    case cgltf_meshopt_compression_filter_exponential:
        meshopt_decodeFilterExp(output.data(),count,stride);
        break;
    case cgltf_meshopt_compression_filter_color:
        require(codec.is_khr && (stride==4 || stride==8),"Invalid meshopt color filter");
        meshopt_decodeFilterColor(output.data(),count,stride);
        break;
    default: throw std::invalid_argument("Unknown meshopt filter");
    }
}

draco::DataType dracoType(cgltf_component_type code) {
    switch (code) {
    case cgltf_component_type_r_8: return draco::DT_INT8;
    case cgltf_component_type_r_8u: return draco::DT_UINT8;
    case cgltf_component_type_r_16: return draco::DT_INT16;
    case cgltf_component_type_r_16u: return draco::DT_UINT16;
    case cgltf_component_type_r_32u: return draco::DT_UINT32;
    case cgltf_component_type_r_32f: return draco::DT_FLOAT32;
    default: throw std::invalid_argument("Unsupported Draco component type");
    }
}

// Read the connectivity dimensions before the decoder sizes a corner
// table. Reject an inconsistent descriptor before allocating geometry.
// Draco glTF uses the 2.2 bitstream for both supported mesh encodings.
uint32_t dimensions(Bytes bytes,const cgltf_primitive& part,size_t count) {
    draco::DecoderBuffer input;
    input.Init(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    draco::DracoHeader header{};
    require(draco::PointCloudDecoder::DecodeHeader(&input,&header).ok() &&
            header.encoder_type==draco::TRIANGULAR_MESH &&
            header.version_major==draco::kDracoMeshBitstreamVersionMajor &&
            header.version_minor==draco::kDracoMeshBitstreamVersionMinor,
            "Expected a Draco glTF 2.2 triangle bitstream");
    input.set_bitstream_version(draco::kDracoMeshBitstreamVersion);
    if (header.flags & METADATA_FLAG_MASK) {
        draco::MetadataDecoder parser;
        draco::GeometryMetadata metadata;
        require(parser.DecodeGeometryMetadata(&input,&metadata),"Invalid Draco metadata");
    }
    uint32_t faces{},vertices{};
    if (header.encoder_method==draco::MESH_SEQUENTIAL_ENCODING) {
        require(draco::DecodeVarint(&faces,&input) && draco::DecodeVarint(&vertices,&input) &&
                vertices==count,"Invalid Draco sequential dimensions");
    } else {
        uint8_t mode{};
        require(header.encoder_method==draco::MESH_EDGEBREAKER_ENCODING && input.Decode(&mode) &&
                draco::DecodeVarint(&vertices,&input) && draco::DecodeVarint(&faces,&input) &&
                vertices>0 && vertices<=count,"Invalid Draco Edgebreaker dimensions");
    }
    require(faces>0 && count<=maxSource/sizeof(Vertex) && faces<=maxSource/(3*sizeof(uint32_t)),
            "Excessive Draco mesh dimensions");
    if (part.indices) {
        const auto& index=*part.indices;
        require(!index.is_sparse && !index.normalized && index.type==cgltf_type_scalar &&
                (index.component_type==cgltf_component_type_r_8u || index.component_type==cgltf_component_type_r_16u ||
                 index.component_type==cgltf_component_type_r_32u) &&
                (part.type==cgltf_primitive_type_triangles ? index.count==faces*3u : index.count>=faces+2u),
                "Draco face count or index format disagrees with the accessor");
    } else {
        require(part.type==cgltf_primitive_type_triangles ? count==faces*3u : count>=faces+2u,
                "Invalid non-indexed Draco face count");
    }
    return faces;
}

void unpackAttribute(const draco::Mesh& mesh,uint32_t id,const cgltf_accessor& accessor,Payload& output) {
    const auto* source=mesh.GetAttributeByUniqueId(id);
    const auto count=accessor.count;
    const auto width=cgltf_num_components(accessor.type);
    const auto stride=width*cgltf_component_size(accessor.component_type);
    require(source && source->num_components()==width && source->data_type()==dracoType(accessor.component_type) &&
            source->byte_stride()==int64_t(stride) && source->byte_offset()==0 &&
            source->buffer() && source->size()<=source->buffer()->data_size()/stride &&
            (source->is_mapping_identity() || source->indices_map_size()==count),
            "Draco attribute does not match the glTF accessor");
    output.resize(stride*count);
    for (uint32_t i=0;i<count;++i) {
        const auto index=source->mapped_index(draco::PointIndex(i));
        require(index.value()<source->size(),"Invalid Draco point mapping");
        source->GetValue(index,output.data()+stride*i);
    }
}
} // namespace

Bytes Gltf::compressed(const cgltf_buffer_view& descriptor,Provenance& origin) {
    const auto& codec=descriptor.meshopt_compression;
    require(codec.buffer && codec.size && codec.count && codec.stride && codec.count<=maxSource/codec.stride &&
            codec.count*codec.stride==descriptor.size && codec.offset<=codec.buffer->size &&
            codec.size<=codec.buffer->size-codec.offset,"Invalid compressed meshopt range");
    // Record the compressed sidecar on each consumer, even on a cache hit.
    const auto input=buffer(*codec.buffer,origin).subspan(codec.offset,codec.size);
    auto [slot,fresh]=expandedViews.try_emplace(&descriptor);
    if (fresh) {
        reserveDecoded(expandedBytes,descriptor.size);
        slot->second.resize(descriptor.size);
        decodeView(slot->second,codec,input);
    }
    return slot->second;
}

std::unique_ptr<DecodedPrimitive> Gltf::compressed(const cgltf_primitive& part,Provenance& origin) {
    const auto& extension=part.draco_mesh_compression;
    require(extension.buffer_view && !extension.buffer_view->stride &&
            (part.type==cgltf_primitive_type_triangles || part.type==cgltf_primitive_type_triangle_strip),
            "Expected triangle or strip geometry with a Draco buffer view");
    const auto attributes=std::span(extension.attributes,extension.attributes_count);
    const auto hasFallback=[](const cgltf_accessor* field) {
        return field && (field->buffer_view || field->is_sparse);
    };
    if (!dracoRequired && (!part.indices || hasFallback(part.indices)) &&
        std::ranges::all_of(attributes,[&](const auto& a){return hasFallback(a.data);})) return {};

    const auto* positions=cgltf_find_accessor(&part,cgltf_attribute_type_position,0);
    const auto& ids=dracoAttributes.at(&part);
    require(positions && !attributes.empty() && attributes.size()==ids.size(),"Missing Draco geometry description");
    for (const auto& attribute:attributes) {
        const auto* field=attribute.data;
        require(field && !field->is_sparse && field->count==positions->count &&
                field->type>=cgltf_type_scalar && field->type<=cgltf_type_vec4,
                "Invalid glTF attribute for a Draco mesh");
        const auto stride=cgltf_num_components(field->type)*cgltf_component_size(field->component_type);
        require(stride && field->count<=maxSource/stride,"Excessive Draco attribute size");
        reserveDecoded(expandedBytes,stride*field->count);
    }
    const auto input=view(*extension.buffer_view,origin);
    const auto faces=dimensions(input,part,positions->count);
    reserveDecoded(expandedBytes,faces*3ull*sizeof(uint32_t));

    draco::DecoderBuffer stream;
    stream.Init(reinterpret_cast<const char*>(input.data()),input.size());
    draco::Decoder decoder;
    draco::Mesh mesh;
    require(decoder.DecodeBufferToGeometry(&stream,&mesh).ok() && mesh.num_faces()==faces &&
            mesh.num_points()==positions->count,"Draco stream is corrupt or disagrees with the glTF accessors");
    auto result=std::make_unique<DecodedPrimitive>();
    for (size_t i=0;i<attributes.size();++i) {
        const auto* target=attributes[i].data;
        auto [slot,fresh]=result->values.try_emplace(target);
        require(fresh,"Two Draco attributes share the same destination accessor");
        unpackAttribute(mesh,ids[i],*target,slot->second);
    }
    // Both strip and triangle inputs decode to explicit Draco triangles.
    // Feed the ordinary geometry checks without recasting a strip twice.
    auto& indices=result->indices;
    indices.type=cgltf_type_scalar;
    indices.component_type=cgltf_component_type_r_32u;
    indices.count=3*faces;
    indices.stride=sizeof(uint32_t);
    auto& raw=result->values[&indices];
    raw.resize(indices.count*indices.stride);
    const auto width=part.indices ? cgltf_component_size(part.indices->component_type) : 4;
    const auto limit=UINT32_MAX>>(32-8*width);
    for (uint32_t i=0;i<faces;++i) {
        const auto& face=mesh.face(draco::FaceIndex(i));
        for (size_t c=0;c<3;++c) {
            const uint32_t index=face[c].value();
            require(index<mesh.num_points() && index<limit,"Draco index is outside the declared range");
            std::memcpy(raw.data()+(3*i+c)*sizeof(index),&index,sizeof(index));
        }
    }
    return result;
}

} // namespace cosmic::content::detail
