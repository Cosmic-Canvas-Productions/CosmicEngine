#include "Accessor.h"
#include "SkinDecode.h"

namespace cosmic::content::detail {
namespace {
using namespace accessor;

// Validate before quantization. Integer weights have an exact sum on disk.
// Preserve palette order, including repeated unused lanes written by exporters.
Influence decodeInfluence(const Stream& joints, const Stream& weights, uint32_t limit, uint32_t row) {
    const auto* j=joints.get(row);
    const auto* w=weights.get(row);
    const uint32_t unit=weights.width==1 ? 255u : 65535u;
    Influence out;
    uint32_t sum{};
    double total{};
    for (unsigned i=0;i<4;++i) {
        const auto joint=integer(j+i*joints.width,joints.width);
        require(joint<limit,"Joint index outside the skin palette");
        float value{};
        if (weights.width==4) value=load<float>(w+i*4);
        else {
            const auto code=integer(w+i*weights.width,weights.width);
            sum+=code;
            value=float(code)/float(unit);
        }
        require(value>=0 && value<=1,"Invalid skin weight");
        if (value>0) for (unsigned k=0;k<i;++k)
            require(joint!=out.joints[k] || out.weights[k]==0,"Repeated non-zero joint influence");
        total+=value;
        out.joints[i]=joint;
        out.weights[i]=value;
    }
    require(weights.width==4 ? std::abs(total-1.0)<=1e-4 : sum==unit,"Skin weights must sum to one");
    out.weights/=float(total);
    return out;
}

struct Section {
    Stream positions, normals, uv, uv1, indices, joints, weights;
    uint32_t firstVertex{}, firstIndex{}, count{}, vertices{};

    void write(Geometry& out, SkinDecode* skin, std::stop_token stop) const {
        const auto writeSkin=[&](uint32_t dst, uint32_t src) {
            if (skin) skin->weights[firstVertex+dst]=decodeInfluence(joints,weights,skin->jointCount,src);
        };
        const auto vertex = [&](uint32_t index) {
            const auto p = load<glm::vec3>(positions.get(index));
            const auto n = normals.count ? load<glm::vec3>(normals.get(index)) : glm::vec3(0);
            return Vertex{p,n,uv.uv(index),uv1.uv(index)};
        };
        auto* data = out.vertices.data()+firstVertex;
        if (normals.count)
            for (uint32_t i = 0; i < vertices; ++i) {
                if (!(i&65535)) checkStop(stop);
                data[i] = vertex(i);
                writeSkin(i,i);
            }
        for (uint32_t i = 0; i < count; ++i) {
            if (!(i&65535)) checkStop(stop);
            const auto index = indices.count ? integer(indices.get(i),indices.width) : i;
            require(index < positions.count && (!indices.count || index != (UINT32_MAX >> (32-indices.width*8))),
                    "Invalid glTF primitive index");
            out.indices[firstIndex+i] = firstVertex+(normals.count ? index : i);
            if (!normals.count) {
                // glTF specifies flat normals when the attribute is absent.
                // Split shared corners so adjacent faces remain independent.
                data[i] = vertex(index);
                writeSkin(i,index);
                if (i%3 != 2) continue;
                const auto p = data[i-2].position;
                const auto cross = glm::cross(data[i-1].position-p,data[i].position-p);
                const auto length = glm::length(cross);
                require(length > 0 && std::isfinite(length),"Cannot infer a normal for a degenerate triangle");
                data[i].normal = data[i-1].normal = data[i-2].normal = cross/length;
            }
        }
    }
};
} // namespace

Mesh geometry(Builder& output, Gltf& scene, const Selection& selection, std::span<const Part> parts,
              SkinDecode* skin) {
    Mesh mesh{selection.id,selection.materials};
    mesh.origin.files.push_back(scene.file);
    Hasher hash;
    hash.field(skin ? "Skinned triangle mesh 1" : "Rigid triangle mesh 1");
    Reader read{scene,mesh.origin,hash};
    std::vector<Section> sections;
    sections.reserve(parts.size());
    uint32_t vertices{}, indices{};
    bool colored{};
    for (auto part : parts) {
        checkStop(output.stop);
        const auto& p = *part.primitive;
        require(p.type == cgltf_primitive_type_triangles && !p.has_draco_mesh_compression && !p.targets_count,
                "Select uncompressed triangle lists without morph targets");
        for (const auto& a : std::span(p.attributes,p.attributes_count)) {
            const std::string_view name(a.name);
            if (a.type == cgltf_attribute_type_color) colored = true;
            else require(name == "TEXCOORD_0" || name == "TEXCOORD_1" || name == "POSITION" ||
                         name == "NORMAL" || name == "TANGENT" || a.type == cgltf_attribute_type_custom ||
                         (skin && (name == "JOINTS_0" || name == "WEIGHTS_0")),
                         "Unsupported vertex attribute");
        }
        const auto* positions = cgltf_find_accessor(&p,cgltf_attribute_type_position,0);
        const auto* normals = cgltf_find_accessor(&p,cgltf_attribute_type_normal,0);
        const auto* uv = cgltf_find_accessor(&p,cgltf_attribute_type_texcoord,0);
        const auto* uv1 = cgltf_find_accessor(&p,cgltf_attribute_type_texcoord,1);
        require(positions && (!part.textured || uv),"Missing position or texture coordinates");
        const auto count = p.indices ? p.indices->count : positions->count;
        const auto vertexCount = normals ? positions->count : count;
        require(count && count%3 == 0 && count <= UINT32_MAX-indices && vertexCount <= UINT32_MAX-vertices,
                "Invalid triangle list size");
        checkSize(output.used,vertexCount*sizeof(Vertex)+count*sizeof(uint32_t)+sizeof(MeshRange));
        auto& next = sections.emplace_back();
        next.positions = read.read(positions,cgltf_type_vec3);
        next.normals = read.read(normals,cgltf_type_vec3);
        next.uv = read.read(uv,cgltf_type_vec2);
        next.uv1 = read.read(uv1,cgltf_type_vec2);
        next.indices = read.read(p.indices,cgltf_type_scalar);
        if (skin) {
            const auto* joints=cgltf_find_accessor(&p,cgltf_attribute_type_joints,0);
            const auto* weights=cgltf_find_accessor(&p,cgltf_attribute_type_weights,0);
            require(joints && weights && joints->count==positions->count && weights->count==positions->count,
                    "Expected one set of four joints and weights for each position");
            skin->charge(vertexCount*sizeof(Influence));
            next.joints=read.read(joints,cgltf_type_vec4,Use::Joints);
            next.weights=read.read(weights,cgltf_type_vec4,Use::Weights);
        }
        next.firstVertex = vertices;
        next.firstIndex = indices;
        next.count = uint32_t(count);
        next.vertices = uint32_t(vertexCount);
        vertices += next.vertices;
        indices += next.count;
    }
    if (colored) output.loss(selection.name+" omits vertex colors");
    mesh.origin.inputs = hash.finish();
    if (const auto* old = output.previous ? output.previous->mesh(mesh.id) : nullptr;
        old && old->origin.inputs == mesh.origin.inputs) {
        mesh.data = old->data;
        ++output.stats.meshesReused;
        if (output.shared) {
            const auto first = output.shared->geometry.try_emplace(mesh.origin.inputs.bytes,mesh.data).first;
            mesh.data = first->second;
        }
        return mesh;
    }
    if (output.shared) {
        const auto& known = output.shared->geometry;
        if (auto it = known.find(mesh.origin.inputs.bytes); it != known.end()) {
            mesh.data = it->second;
            return mesh;
        }
    }
    auto data = std::make_shared<Geometry>();
    if (skin) skin->weights.resize(vertices);
    data->vertices.resize(vertices);
    data->indices.resize(indices);
    data->sections.reserve(sections.size());
    for (const auto& section : sections) data->sections.push_back({section.firstIndex,section.count});
    if (indices >= 65536 && sections.size() > 1)
        output.run(sections.size(),[&](size_t i) { sections[i].write(*data,skin,output.stop); });
    else for (const auto& section : sections) section.write(*data,skin,output.stop);
    mesh.data = std::move(data);
    if (output.shared) output.shared->geometry.emplace(mesh.origin.inputs.bytes,mesh.data);
    return mesh;
}

} // namespace cosmic::content::detail
