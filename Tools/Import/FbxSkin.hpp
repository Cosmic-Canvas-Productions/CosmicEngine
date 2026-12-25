#pragma once

#include <Content/Detail.h>
#include <Content/OrderedSkin.hpp>
#include <Scene/Json.h>
#include <ufbx.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace cosmic::authoring {

// A normalized single skin borrows its original streams. For multiple deformers
// on one mesh, assemble a single palette without normalizing the weight
// of each group separately. FBX ViewScene's ComputeSkinDeformation selects
// the algorithm from the first deformer and visits all linked clusters.
class FbxSkin {
    using Mode=content::OrderedSkin::Mode;
    std::vector<ufbx_skin_cluster*> palette;
    std::vector<ufbx_skin_vertex> rows;
    std::vector<ufbx_skin_weight> entries;

    static Mode linkMode(const ufbx_skin_cluster& cluster) {
        using scene::json::require;
        const auto* node=cluster.element.dom_node;
        require(node,"Missing FBX cluster link metadata");
        const auto* mode=ufbx_dom_find(node,"Mode");
        if (!mode) return Mode::Normalize;
        require(mode->values.count==1 && mode->values.data[0].type==UFBX_DOM_VALUE_STRING,
                "Invalid FBX cluster link mode");
        const auto& text=mode->values.data[0].value_str;
        const std::string_view value(text.data,text.length);
        if (value=="Normalize") return Mode::Normalize;
        if (value=="Total1" || value=="TotalOne") return Mode::TotalOne;
        if (value=="Additive") return Mode::Additive;
        throw std::invalid_argument("Unknown FBX cluster link mode");
    }

public:
    static const ufbx_node* associate(const ufbx_skin_cluster& cluster) {
        using scene::json::require;
        // A bare TransformAssociateModel is only a matrix. Some exporters
        // write it for every bone, without actually linking another model.
        const ufbx_node* linked=nullptr;
        const auto add=[&](const ufbx_node* node) {
            require(!linked || linked==node,"Ambiguous FBX cluster associate model");
            linked=node;
        };
        const auto property=[](ufbx_string s) {
            return s.length && std::string_view(s.data,s.length)=="AssociateModel";
        };
        for (const auto& c:cluster.element.connections_dst) {
            const auto* source=ufbx_as_node(c.src);
            if (source && (property(c.dst_prop) || (!c.dst_prop.length && source!=cluster.bone_node))) add(source);
        }
        for (const auto& c:cluster.element.connections_src)
            if (property(c.src_prop)) if (const auto* model=ufbx_as_node(c.dst)) add(model);
        const auto* object=ufbx_dom_find(cluster.element.dom_node,"AssociateModel");
        if (!object) return linked;
        // Earlier files can identify the model by its qualified name.
        if (object->values.count && object->values.data[0].type==UFBX_DOM_VALUE_STRING) {
            const auto& value=object->values.data[0];
            std::string_view label(value.value_str.data,value.value_str.length);
            // Binary FBX qualifies names with a NUL and a type suffix.
            // ufbx sanitizes embedded NULs in the display string, so use
            // the retained bytes for this specific standard delimiter.
            const auto& raw=value.value_blob;
            const std::string_view bytes(static_cast<const char*>(raw.data),raw.size);
            constexpr std::string_view suffix("\0\1Model",7);
            if (bytes.ends_with(suffix)) label=bytes.substr(0,bytes.size()-suffix.size());
            else if (label.starts_with("Model::")) label.remove_prefix(7);
            if (!label.empty()) {
                const auto matches=[&](const ufbx_node& node) {
                    return node.name.length==label.size() && std::string_view(node.name.data,node.name.length)==label;
                };
                if (linked) require(matches(*linked),"Contradictory FBX associate model connection");
                else for (const auto* node:cluster.element.scene->nodes) if (matches(*node)) add(node);
            }
        }
        require(linked,"Missing FBX cluster associate model connection");
        return linked;
    }

    // The cluster DOM lives in file coordinates. Apply the same unit,
    // axis and handedness conversion as ufbx applied to TransformLink.
    static ufbx_matrix associateBind(const ufbx_skin_cluster& cluster,const ufbx_node& node) {
        using scene::json::require;
        const auto* dom=cluster.element.dom_node;
        const auto* field=ufbx_dom_find(dom,"TransformAssociateModel");
        if (const auto* object=ufbx_dom_find(dom,"AssociateModel")) {
            const auto* nested=ufbx_dom_find(object,"Transform");
            if (field && nested) {
                const auto a=ufbx_dom_as_real_list(field),b=ufbx_dom_as_real_list(nested);
                require(a.count==16 && b.count==16 && std::ranges::equal(a,b),
                        "Conflicting FBX associate bind matrices");
            } else if (nested) field=nested;
        }
        if (!field) {
            if (node.bind_pose && node.bind_pose->is_bind_pose)
                if (const auto* found=ufbx_get_bone_pose(node.bind_pose,&node)) return found->bone_to_world;
            throw std::invalid_argument("Additive FBX associate models require a separate reference bind matrix");
        }
        const auto raw=ufbx_dom_as_real_list(field);
        require(raw.count==16 && raw.data[3]==0 && raw.data[7]==0 && raw.data[11]==0 && raw.data[15]==1,
                "Invalid FBX associate bind matrix");
        ufbx_matrix matrix{};
        for (size_t i=0;i<4;++i) for (size_t k=0;k<3;++k) {
            const auto v=raw.data[4*i+k];
            require(std::isfinite(v),"Invalid FBX associate bind component");
            matrix.cols[i].v[k]=v;
        }
        const auto& meta=cluster.element.scene->metadata;
        ufbx_transform root{};
        root.rotation=meta.root_rotation;
        root.scale={meta.root_scale,meta.root_scale,meta.root_scale};
        const auto axes=ufbx_transform_to_matrix(&root);
        auto converted=ufbx_matrix_mul(&axes,&matrix);
        for (auto& value:converted.cols[3].v) value*=meta.geometry_scale;
        if (meta.mirror_axis!=UFBX_MIRROR_AXIS_NONE) {
            const auto axis=uint32_t(meta.mirror_axis)-1;
            for (auto& value:converted.cols[axis].v) value=-value;
            for (auto& column:converted.cols) column.v[axis]=-column.v[axis];
        }
        return converted;
    }

    // Autodesk ViewScene, ComputeClusterDeformation. The FBX Transform
    // field already maps the mesh node to the link. Retain the adjusted
    // reference, link and associate geometric offsets at bind only.
    static content::AssociateFrame associateFrame(const ufbx_skin_cluster& cluster,
                                                   const ufbx_node& node,uint32_t joint,uint32_t reference) {
        const auto mesh=ufbx_matrix_mul(&cluster.bind_to_world,&cluster.geometry_to_bone);
        const auto link=ufbx_matrix_mul(&cluster.bind_to_world,&cluster.bone_node->geometry_to_node);
        const auto bind=associateBind(cluster,node);
        const auto other=ufbx_matrix_mul(&bind,&node.geometry_to_node);
        const auto inverseMesh=ufbx_matrix_invert(&mesh);
        const auto inverseLink=ufbx_matrix_invert(&link);
        const auto coefficients=[](const ufbx_matrix& m) {
            glm::dmat4x3 result;
            for (int c=0;c<4;++c) for (int r=0;r<3;++r) {
                scene::json::require(std::isfinite(m.cols[c].v[r]),"Invalid FBX relative cluster frame");
                result[c][r]=m.cols[c].v[r];
            }
            return result;
        };
        return {joint,reference,coefficients(ufbx_matrix_mul(&inverseMesh,&other)),
                               coefficients(ufbx_matrix_mul(&inverseLink,&mesh))};
    }

    struct Link { Mode mode; bool associate; };
    static std::vector<Link> links(const ufbx_scene& source) {
        std::vector<Link> result;
        result.reserve(source.skin_clusters.count);
        for (const auto* c:source.skin_clusters) {
            const auto mode=linkMode(*c);
            result.push_back({mode,mode==Mode::Additive && associate(*c)});
        }
        return result;
    }

private:
    void combine(const ufbx_mesh& mesh,const ufbx_skin_deformer& first,std::span<const Link> modes) {
        using scene::json::require;
        using content::detail::maxBinary;
        std::size_t capacity{};
        Mode mode{};
        for (const auto* skin:mesh.skin_deformers) {
            require(skin->vertices.count>=mesh.num_vertices,"No weights for FBX vertex");
            require(skin->clusters.count<=65536-palette.size(),"Invalid FBX joint count");
            require(skin->weights.count<=maxBinary/sizeof(ufbx_skin_weight)-capacity,
                    "Oversized FBX joint stream");
            capacity+=skin->weights.count;
            for (auto* cluster:skin->clusters) {
                const auto link=modes[cluster->typed_id];
                if (palette.empty()) mode=link.mode;
                require(mode==link.mode,"Inconsistent FBX cluster link modes");
                palette.push_back(cluster);
            }
        }
        require(mesh.num_vertices<=maxBinary/sizeof(ufbx_skin_vertex),"Oversized FBX vertex stream");
        rows.reserve(mesh.num_vertices);
        entries.reserve(capacity);
        for (size_t p=0;p<mesh.num_vertices;++p) {
            const auto begin=entries.size();
            const auto fraction=first.skinning_method==UFBX_SKINNING_METHOD_DUAL_QUATERNION ? 1. :
                dual ? first.vertices.data[p].dq_weight : 0.;
            require(fraction>=0 && fraction<=1,"Invalid FBX dual quaternion weight");
            size_t active=begin;
            uint32_t base{};
            double sum{};
            for (const auto* skin:mesh.skin_deformers) {
                const auto& v=skin->vertices.data[p];
                const auto start=entries.size();
                for (uint32_t i=0;i<v.num_weights;++i) {
                    const auto& w=skin->weights.data[v.weight_begin+i];
                    require(w.cluster_index<skin->clusters.count && std::isfinite(w.weight) &&
                            (w.weight>=0 || mode==Mode::Additive),"Invalid FBX skin weight");
                    if (!w.weight) continue;
                    entries.push_back({base+w.cluster_index,w.weight});
                    sum+=std::abs(w.weight);
                }
                // Restore cluster order from ufbx's descending weight order.
                // A positive cluster zero starts a new DQ sum at this point.
                // Linear weights and total mass still span all deformers.
                if ((fraction || mode==Mode::Additive) && start!=entries.size()) {
                    std::sort(entries.begin()+start,entries.end(),[](auto a,auto b) {
                        return a.cluster_index<b.cluster_index;
                    });
                    if (entries[start].cluster_index==base) active=start;
                }
                base+=uint32_t(skin->clusters.count);
            }
            require(std::isfinite(sum),"Invalid FBX skin weights");
            const auto count=entries.size()-begin;
            if (!sum) rigid=true;
            else if (fraction || mode==Mode::Additive || (mode==Mode::TotalOne && sum>1)) {
                // A weighted matrix product, a running DQ sum or a signed
                // residual cannot be represented by normalized linear weights.
                // Keep the source mass and the mesh frame for evaluation.
                require(count<=palette.size(),"Repeated FBX cluster influence");
                if (ordered.empty()) ordered.resize(mesh.num_vertices);
                if (mode==Mode::Additive && fraction) active=entries.size()-1;
                ordered[p]={0,uint32_t(count),uint32_t(palette.size()),
                            uint16_t(fraction ? active-begin : 0),mode};
                rigid=true;
            } else if (mode==Mode::TotalOne && sum<1) {
                entries.push_back({uint32_t(palette.size()),1.-sum});
                rigid=true;
            }
            require(entries.size()<=maxBinary/sizeof(ufbx_skin_weight),"Oversized FBX joint stream");
            rows.push_back({uint32_t(begin),uint32_t(entries.size()-begin),sum ? fraction : 0.});
        }
        clusters={palette.data(),palette.size()};
        vertices={rows.data(),rows.size()};
        weights={entries.data(),entries.size()};
    }

public:
    ufbx_skin_cluster_list clusters{};
    ufbx_skin_vertex_list vertices{};
    ufbx_skin_weight_list weights{};
    uint64_t id{};
    std::vector<content::OrderedSkin> ordered;
    bool dual{},rigid{};

    bool precise() const { return dual || !ordered.empty(); }

    FbxSkin(const ufbx_mesh& mesh,std::span<const Link> modes) {
        const auto& first=*mesh.skin_deformers.data[0];
        const auto method=first.skinning_method;
        scene::json::require(method==UFBX_SKINNING_METHOD_LINEAR || method==UFBX_SKINNING_METHOD_RIGID ||
                            method==UFBX_SKINNING_METHOD_DUAL_QUATERNION ||
                            method==UFBX_SKINNING_METHOD_BLENDED_DQ_LINEAR,"Invalid FBX skinning method");
        dual=method==UFBX_SKINNING_METHOD_DUAL_QUATERNION || first.num_dq_weights;
        if (mesh.skin_deformers.count==1 && std::ranges::all_of(first.clusters,[&](const auto* cluster){
                return modes[cluster->typed_id].mode==Mode::Normalize;
            })) {
            clusters=first.clusters;
            vertices=first.vertices;
            weights=first.weights;
            id=first.typed_id;
            rigid=std::ranges::any_of(vertices,[&](const auto& point) {
                return !point.num_weights || weights.data[point.weight_begin].weight==0;
            });
        } else {
            id=(uint64_t(1)<<32)|mesh.typed_id;
            dual=method==UFBX_SKINNING_METHOD_DUAL_QUATERNION ||
                 (method==UFBX_SKINNING_METHOD_BLENDED_DQ_LINEAR && first.num_dq_weights);
            combine(mesh,first,modes);
        }
        if (dual) dual=std::ranges::any_of(vertices,[&](const auto& v){
            return v.num_weights && v.dq_weight!=0 && weights.data[v.weight_begin].weight>0;
        });
    }
    FbxSkin(const FbxSkin&)=delete;
    FbxSkin& operator=(const FbxSkin&)=delete;
};

} // namespace cosmic::authoring
