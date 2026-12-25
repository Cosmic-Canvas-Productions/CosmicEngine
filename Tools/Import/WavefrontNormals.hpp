#pragma once

#include <Content/Detail.h>
#include <ufbx.h>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cosmic::authoring {

// The OBJ reader reduces smoothing to a flag. Keep the actual 's' groups
// alongside the source polygons. Lines and points are independent primitives,
// and a triangulated polygon contributes its area exactly once at each corner.
class WavefrontNormals {
    using Group=uint32_t;
    struct Vertex {
        const ufbx_vec3* position;
        Group group;
        bool operator==(const Vertex&) const=default;
    };
    struct Hash {
        size_t operator()(Vertex key) const noexcept {
            return std::hash<const ufbx_vec3*>{}(key.position)^(size_t(key.group)*0x9e3779b9u);
        }
    };
    std::unordered_map<std::string,Group> names;
    std::vector<Group> polygons;
    std::vector<std::vector<Group>> groups;
    std::unordered_map<Vertex,glm::dvec3,Hash> normals;
    Group active{};
    size_t count{};

    // ufbx shares the original position array between OBJ meshes with
    // overlapping source indices. UV seams and object or material splits
    // retain this identity. Distinct indices at identical positions do not.
    static Vertex key(const ufbx_mesh& mesh,uint32_t corner,Group group) {
        const auto point=mesh.vertex_indices.data[corner];
        scene::json::require(point<mesh.vertices.count,"OBJ refers to a missing control point");
        return {mesh.vertices.data+point,group};
    }
    static bool authored(const ufbx_mesh& mesh,uint32_t corner) {
        const auto& attr=mesh.vertex_normal;
        if (!attr.exists || corner>=attr.indices.count) return false;
        const auto row=attr.indices.data[corner];
        if (row>=attr.values.count) return false;
        const auto n=attr.values.data[row];
        return n.x!=0 || n.y!=0 || n.z!=0;
    }
public:
    void select(std::string_view name) {
        if (name.empty()) return;
        if (name=="on") name="1";
        if (name.starts_with('+') && name.size()>1) name.remove_prefix(1);
        if (name.find_first_not_of("0123456789")==name.npos)
            while (name.size()>1 && name.front()=='0') name.remove_prefix(1);
        if (name=="off" || name=="0") {active=0;return;}
        scene::json::require(name.size()<=2048 && names.size()<content::detail::maxEdges,
                             "Excessive OBJ smoothing groups");
        active=names.try_emplace(std::string(name),Group(names.size()+1)).first->second;
    }
    void polygon(std::string_view args) {
        // Point/line records may also be written as short f records.
        for (size_t i=0;i<2;++i) {
            const auto next=args.find_first_not_of(" \t",args.find_first_of(" \t"));
            if (next==args.npos) return;
            args.remove_prefix(next);
        }
        ++count;
        if (active) {
            polygons.resize(count);
            polygons.back()=active;
        }
    }
    void prepare(const ufbx_scene& source) {
        if (polygons.empty()) return;
        groups.resize(source.meshes.count);
        size_t polygon{};
        for (const auto* mesh:source.meshes) {
            auto& local=groups[mesh->typed_id];
            for (size_t i=0;i<mesh->faces.count;++i) {
                const auto f=mesh->faces.data[i];
                if (f.num_indices<3) continue;
                const auto group=polygon<polygons.size() ? polygons[polygon] : 0;
                ++polygon;
                if (!group) continue;
                if (local.empty()) local.resize(mesh->faces.count);
                local[i]=group;
                for (uint32_t j=0;j<f.num_indices;++j) {
                    const auto corner=f.index_begin+j;
                    const auto k=key(*mesh,corner,group);
                    if (!authored(*mesh,corner)) normals.try_emplace(k,0.0);
                }
            }
        }
        scene::json::require(polygon==count,"OBJ smoothing groups do not match the polygon stream");
        if (normals.empty()) return;
        // An adjacent face may author a custom normal at a shared vertex.
        // Include its geometry in the average for missing corners only.
        for (const auto* mesh:source.meshes) {
            const auto& local=groups[mesh->typed_id];
            for (size_t i=0;i<local.size();++i) if (const auto group=local[i]) {
                const auto f=mesh->faces.data[i];
                const auto n=ufbx_get_weighted_face_normal(&mesh->vertex_position,f);
                for (uint32_t j=0;j<f.num_indices;++j) {
                    const auto it=normals.find(key(*mesh,f.index_begin+j,group));
                    if (it!=normals.end()) it->second+=glm::dvec3(n.x,n.y,n.z);
                }
            }
        }
        for (auto& [k,n]:normals) if (glm::dot(n,n)>0) n=glm::normalize(n);
    }
    glm::vec3 get(const ufbx_mesh& mesh,uint32_t face,uint32_t corner,glm::vec3 flat) const {
        if (normals.empty()) return flat;
        const auto& local=groups[mesh.typed_id];
        if (local.empty() || !local[face]) return flat;
        const auto it=normals.find(key(mesh,corner,local[face]));
        return it!=normals.end() && it->second!=glm::dvec3(0) ? glm::vec3(it->second) : flat;
    }
};
} // namespace cosmic::authoring
