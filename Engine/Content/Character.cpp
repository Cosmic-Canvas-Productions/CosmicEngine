#include "Accessor.h"
#include "SkinDecode.h"
#include "OrderedSkinValidation.h"
#include "Revision.hpp"
#include "StreamDetail.h"

#include <Animation/DualQuaternion.hpp>
#include <Animation/WeightCurves.hpp>
#include <Assets/MaterialPose.hpp>
#include <Platform/PublishFile.hpp>
#include <Platform/FilePath.h>
#include <glm/gtc/type_ptr.hpp>
#include <cstring>
#include <map>
#include <numeric>
#include <random>
#include <tuple>
#include <unordered_map>

namespace cosmic::content {
namespace detail {
using namespace animation;

// A connected set of skins with common joints forms an actor by default.
// Mesh IDs, pose slots and node indices are separate namespaces. Explicit
// node selection still extracts a single actor from a larger scene.
void selectParts(const Gltf& gltf,std::span<const uint8_t> active,const CharacterOptions& options,
                 SkinDecode& skin,std::stop_token stop) {
    const auto& data=gltf.data();
    require(active.size()==data.nodes_count,"Invalid character scene selection");
    require(options.firstMesh,"A character needs a nonzero starting mesh ID");
    skin.firstMesh=options.firstMesh;
    auto append=[&](uint32_t node) -> SkinDecode::Part& {
        require(skin.parts.size()<maxMeshes && skin.parts.size()<=UINT64_MAX-options.firstMesh,
                "Too many animated meshes or insufficient mesh ID range");
        auto& next=skin.parts.emplace_back();
        next.binding.mesh=options.firstMesh+skin.parts.size()-1;
        next.binding.node=node;
        return next;
    };
    std::vector<uint32_t> owners(data.nodes_count,none), groups;
    std::vector<uint32_t> moving(data.nodes_count,none);
    auto root=[&](uint32_t slot) {
        while (groups[slot]!=slot) {
            groups[slot]=groups[groups[slot]];
            slot=groups[slot];
        }
        return slot;
    };
    uint64_t jointWork=0;
    for (uint32_t i=0;i<data.nodes_count;++i) {
        if (!(i&65535)) checkStop(stop);
        const auto& item=data.nodes[i];
        if (!active[i] || !item.skin || !item.mesh || (options.node && *options.node!=i)) continue;
        const auto slot=uint32_t(skin.parts.size());
        append(i);
        groups.push_back(slot);
        const auto& source=*item.skin;
        require(source.joints_count && source.joints_count<=std::min<size_t>(data.nodes_count,Rig::maxNodes),
                "Invalid character dimensions");
        jointWork+=source.joints_count;
        require(jointWork<=skin.limit/sizeof(uint32_t),"Character palette mapping budget exceeded");
        for (auto* joint:std::span(source.joints,source.joints_count)) {
            require(joint && active[joint-data.nodes],"Skin joint outside the selected scene");
            auto& owner=owners[joint-data.nodes];
            if (owner==none) owner=slot;
            else {
                const auto a=root(slot),b=root(owner);
                groups[std::max(a,b)]=std::min(a,b);
            }
        }
    }
    const bool rigidOnly=skin.parts.empty();
    // Only shared joints connect skins. A mesh node can itself be
    // another skin's joint, so assigning mesh owners during the union
    // would make grouping depend on the source node order.
    std::unordered_map<uint32_t,uint32_t> anchors;
    for (uint32_t i=0;i<groups.size();++i) {
        const auto group=root(i);
        auto& part=skin.parts[i].binding;
        if (group!=i) part.parent=skin.parts[group].binding.mesh;
        if (owners[part.node]==none) owners[part.node]=group;
        // An explicit skeleton root can be a pivot above the palette.
        // Its rigid children share that actor unless independent skins
        // use the same broad scene root. Never merge actors at a pivot.
        if (const auto* pivot=data.nodes[part.node].skin->skeleton) {
            auto [entry,first]=anchors.emplace(uint32_t(pivot-data.nodes),group);
            if (!first && entry->second!=group) entry->second=none;
        }
    }
    for (const auto& [pivot,group]:anchors)
        if (owners[pivot]==none) owners[pivot]=group;
    if (options.withScenery || rigidOnly) {
        for (const auto& group:gltf.targetNodes)
            for (const auto* node:group) {
                const auto target=uint32_t(node-data.nodes);
                moving[target]=target;
            }
        for (const auto& clip:std::span(data.animations,data.animations_count))
            for (const auto& channel:std::span(clip.channels,clip.channels_count))
                if (channel.target_node) {
                    const auto target=uint32_t(channel.target_node-data.nodes);
                    moving[target]=target;
                }
    }
    // Propagate the nearest actor and top moving ancestor once, including
    // transform-only nodes. Keep stationary scenery in the ordinary graph.
    std::vector<uint32_t> order;
    order.reserve(data.nodes_count);
    for (uint32_t i=0;i<data.nodes_count;++i)
        if (active[i] && !data.nodes[i].parent) order.push_back(i);
    for (size_t cursor=0;cursor<order.size();++cursor) {
        if (!(cursor&65535)) checkStop(stop);
        const auto i=order[cursor];
        const auto& item=data.nodes[i];
        for (const auto* child:std::span(item.children,item.children_count)) {
            const auto c=uint32_t(child-data.nodes);
            if (!active[c]) continue;
            if (owners[c]==none) owners[c]=owners[i];
            if (moving[i]!=none) moving[c]=moving[i];
            order.push_back(c);
        }
    }
    std::unordered_map<uint32_t,scene::AssetId> assemblies;
    for (uint32_t i=0;i<data.nodes_count;++i) {
        if (!(i&65535)) checkStop(stop);
        const auto& item=data.nodes[i];
        if (!active[i] || !item.mesh || item.skin || (owners[i]==none && moving[i]==none) ||
            (rigidOnly && options.node && *options.node!=i)) continue;
        auto& part=append(i);
        if (owners[i]!=none) part.binding.parent=skin.parts[root(owners[i])].binding.mesh;
        else {
            // Moving rigid pieces under one authored pivot play together.
            const auto [first,inserted]=assemblies.emplace(moving[i],part.binding.mesh);
            if (!inserted) part.binding.parent=first->second;
        }
    }
    // A component directly on a mesh or on its joints follows that
    // actor. A moving source branch without a unique such owner gets its
    // own transform controller. Group by authored animation root, never by
    // the order in which unrelated meshes happened to be imported.
    if (options.withScenery && (data.lights_count || data.cameras_count)) {
        for (const auto& part:skin.parts) {
            const auto group=moving[part.binding.node];
            if (group==none) continue;
            const auto anchor=part.binding.parent ? part.binding.parent : part.binding.mesh;
            auto [entry,first]=assemblies.emplace(group,anchor);
            if (!first && entry->second!=anchor) entry->second=0;
        }
        std::vector<uint32_t> branches;
        for (auto i:order) {
            const auto& item=data.nodes[i];
            if ((!item.light && !item.camera) || (owners[i]==none && moving[i]==none)) continue;
            const auto link=assemblies.find(moving[i]);
            const auto owner=owners[i]!=none ? skin.parts[root(owners[i])].binding.mesh :
                link!=assemblies.end() ? link->second : 0;
            skin.components.push_back({i,owner});
            if (!owner) branches.push_back(moving[i]);
        }
        std::ranges::sort(skin.components,{},&SkinDecode::Component::source);
        std::ranges::sort(branches);
        branches.erase(std::ranges::unique(branches).begin(),branches.end());
        skin.charge(branches.size()*sizeof(CharacterTrack));
        for (const auto node:branches) skin.tracks.push_back({0,node});
        for (auto& item:skin.components) if (!item.owner)
            item.track=uint32_t(std::ranges::lower_bound(branches,moving[item.source])-branches.begin());
    }
    if (!options.withScenery || options.node)
        require(!skin.parts.empty(),"No matching animated mesh node in this scene");
    if (skin.parts.size()!=1 || options.firstMesh!=Character::legacyMesh)
        skin.charge(skin.parts.size()*sizeof(CharacterPart));
}

std::vector<uint32_t> rigIndices(const cgltf_data& data,SkinDecode& skin,
                                 std::span<const uint8_t> active,uint32_t& nodeCount) {
    // Compact the union of the selected skins, attachments, channels and
    // their ancestors in source order. Other scenes cannot contribute.
    std::vector<uint32_t> remap(data.nodes_count,none);
    auto include = [&](const cgltf_node* node) {
        require(node && active[node-data.nodes],"Skin joint outside the selected scene");
        for (; node; node=node->parent) {
            auto& target=remap[node-data.nodes];
            if (target!=none) break;
            target=0;
        }
    };
    for (const auto& part:skin.parts) {
        const auto* node=data.nodes+part.binding.node;
        include(node);
        if (node->skin)
            for (auto* joint:std::span(node->skin->joints,node->skin->joints_count)) include(joint);
    }
    for (const auto& item:skin.components) include(data.nodes+item.source);
    nodeCount=0;
    for (auto& index:remap) if (index!=none) index=nodeCount++;
    for (auto& track:skin.tracks) track.rigNode=remap[track.node];
    for (auto& item:skin.components) {
        uint32_t reference{};
        if (item.track==none) {
            const auto owner=std::ranges::lower_bound(skin.parts,item.owner,{},[](const auto& part) {
                return part.binding.mesh;
            });
            require(owner!=skin.parts.end() && owner->binding.mesh==item.owner,"Missing actor node owner");
            reference=remap[owner->binding.node];
        } else reference=skin.tracks.at(item.track).rigNode;
        const auto delta=int64_t(remap[item.source])-reference;
        require(delta>=INT32_MIN && delta<=INT32_MAX,"Actor node outside the rig");
        item.offset=int32_t(delta);
    }
    return remap;
}

} // namespace detail

namespace {
using namespace detail;
using namespace animation;
using namespace accessor;

glm::vec4 rotation(const Stream& stream, cgltf_component_type type, uint32_t row, bool tangent) {
    const auto* value=stream.get(row);
    if (!stream.normalized) {
        auto q=stream.color(row);
        // Keep derivative vectors unchanged. Round-trip canonical keys
        // exactly; correct only authored length drift during source import.
        if (!tangent) {
            const glm::dvec4 vector(q);
            const auto length=glm::length(vector);
            require(std::abs(length-1)<=gltfQuaternionTolerance,"Expected a unit animation quaternion");
            if (std::abs(length-1)>std::numeric_limits<float>::epsilon()) q=glm::vec4(vector/length);
        }
        return q;
    }
    const bool sign=type==cgltf_component_type_r_8 || type==cgltf_component_type_r_16;
    const auto divisor=stream.width==1 ? (sign ? 127.f : 255.f) : (sign ? 32767.f : 65535.f);
    glm::vec4 result;
    for (unsigned i=0;i<4;++i) {
        const auto* p=value+i*stream.width;
        const auto code=sign ? (stream.width==1 ? int(load<int8_t>(p)) : int(load<int16_t>(p)))
                             : int(integer(p,stream.width));
        result[i]=std::max(-1.f,float(code)/divisor);
    }
    // A unit vector rounded componentwise by half a quantization step
    // can differ in length by one step. Cubic tangents are derivatives.
    if (!tangent) {
        const auto length=glm::length(result);
        require(std::abs(length-1.f)<=1.f/divisor+1.e-6f,"Non-unit integer rotation key");
        result/=length;
    }
    return result;
}

void decodeChannel(Reader& reader, SkinDecode& skin, Channel& track, const cgltf_animation_channel& input,
                   uint32_t& available,uint32_t width,const Parameter* parameter,const Channel* previous,
                   std::stop_token stop) {
    require((input.target_node || parameter) && input.sampler,"Missing animation channel target or sampler");
    if (parameter) track.property=Property::Parameter;
    else switch (input.target_path) {
    case cgltf_animation_path_type_translation: track.property=Property::Translation; break;
    case cgltf_animation_path_type_rotation: track.property=Property::Rotation; break;
    case cgltf_animation_path_type_scale: track.property=Property::Scale; break;
    case cgltf_animation_path_type_weights: track.property=Property::Weights; break;
    default: throw std::invalid_argument("Unsupported glTF animation target");
    }
    const auto& sampler=*input.sampler;
    switch (sampler.interpolation) {
    case cgltf_interpolation_type_step: track.interpolation=Interpolation::Step; break;
    case cgltf_interpolation_type_linear: track.interpolation=Interpolation::Linear; break;
    case cgltf_interpolation_type_cubic_spline: track.interpolation=Interpolation::Cubic; break;
    default: throw std::invalid_argument("Invalid glTF animation interpolation");
    }
    const bool angles=track.property==Property::Rotation;
    const bool cubic=track.interpolation==Interpolation::Cubic;
    const bool morph=track.property==Property::Weights;
    const auto* address=reader.scene.pointer(input);
    if (address && address->element!=none) {
        require(morph && address->element<width,"Invalid curve element");
        track.element=address->element;
        width=1;
    }
    const auto stride=morph ? (width+3)/4 : 1;
    require(sampler.input && sampler.output && sampler.input->count<=available &&
            sampler.output->count==sampler.input->count*(cubic?3:1)*(morph?width:1),
            "Invalid or excessive key count");
    const bool boolean=parameter && parameter->nodeSwitch();
    if (boolean) require(track.interpolation==Interpolation::Step &&
                         sampler.output->component_type==cgltf_component_type_r_8u,
                         "A glTF boolean channel requires unsigned bytes and step interpolation");
    const auto vectors=sampler.input->count*(cubic?3:1)*stride;
    available-=uint32_t(sampler.input->count);
    const auto* curves=reader.scene.animationCurves(input);
    // Even redundant source tracks count against the input key limit.
    // Only the canonical track lives in the rig and its packed budget.
    if (previous) {
        require(sampler.input->count==previous->times.size() &&
                (curves ? curves->size==previous->curves.size() : vectors==previous->values.size()),
                "Conflicting animation samplers for one target");
    } else {
        skin.charge(sizeof(Channel)+sampler.input->count*sizeof(float)+
                    (curves ? curves->size : vectors*sizeof(glm::vec4)));
    }
    const auto time=reader.read(sampler.input,cgltf_type_scalar,Use::Key);
    constexpr std::array shapes{cgltf_type_invalid,cgltf_type_scalar,cgltf_type_vec2,cgltf_type_vec3,cgltf_type_vec4};
    const auto shape=parameter ? shapes.at(parameter->width()) :
        morph ? cgltf_type_scalar : angles ? cgltf_type_vec4 : cgltf_type_vec3;
    const auto output=reader.read(sampler.output,shape,address ? Use::Parameter : morph ? Use::MorphWeight : angles ? Use::Rotation : Use::Key);
    track.times.resize(time.count);
    for (uint32_t i=0;i<time.count;++i) {
        if (!(i&65535)) checkStop(stop);
        track.times[i]=load<float>(time.get(i));
    }
    if (curves) {
        const bool transform=track.property==Property::Translation;
        const bool property=parameter && parameter->parameterCurves();
        if (property) width=parameter->width();
        require((morph || transform || property) && time.count && time.count<=2 && track.times.front()==0 &&
                std::isfinite(track.times.back()) && (time.count==1 || track.times.back()>0),
                "Invalid animation curve time range");
        const auto bytes=reader.scene.view(*curves,reader.origin);
        const auto keys=transform ? validateTransformCurves(bytes,track.times.back()) :
                                    validateWeightCurves(bytes,width,track.times.back());
        require(keys<=available,"Excessive scalar animation key count");
        available-=keys;
        // The channel's linear fallback identifies the exact endpoints.
        // Reject stale or mismatched private payloads before publication.
        if (transform) {
            for (uint32_t i=0;i<time.count;++i)
                require(sampleTransformCurves(bytes,track.times[i]).translation==output.xyz(i),
                        "Wrong transform curve boundary translation");
            track.interpolation=Interpolation::TransformCurves;
        } else {
            std::vector<float> sample(width);
            for (uint32_t i=0;i<time.count;++i) {
                sampleWeightCurves(bytes,track.times[i],sample);
                for (uint32_t j=0;j<width;++j)
                    require(sample[j]==output.component(property ? output.get(i)+j*output.width : output.get(i*width+j)),
                            "Wrong animation curve boundary value");
            }
            track.interpolation=Interpolation::WeightCurves;
        }
        track.curves.assign(bytes.begin(),bytes.end());
        return;
    }
    track.values.resize(vectors,glm::vec4(0));
    for (uint32_t i=0;i<output.count;++i) {
        if (!(i&65535)) checkStop(stop);
        if (parameter) {
            for (unsigned lane=0;lane<parameter->width();++lane)
                track.values[i][lane]=output.component(output.get(i)+lane*output.width);
            if (boolean) track.values[i].x=track.values[i].x!=0 ? 1.f : 0.f;
            continue;
        }
        if (morph) {
            const auto group=i/width,component=i%width;
            track.values[group*stride+component/4][component%4]=output.component(output.get(i));
            continue;
        }
        track.values[i]=angles ? rotation(output,sampler.output->component_type,i,cubic && i%3!=1)
                               : glm::vec4(output.xyz(i),0);
    }
}

Rig decodeRig(Reader& reader,const Source& document,SkinDecode& skin,std::span<const uint8_t> active,std::stop_token stop) {
    const auto& data=reader.scene.data();
    uint32_t nodeCount{};
    const auto remap=rigIndices(data,skin,active,nodeCount);
    require(nodeCount<=Rig::maxNodes,"Too many nodes in the selected rig");
    skin.charge(nodeCount*sizeof(Node));
    std::vector<Node> nodes(nodeCount);
    bool preciseLocals=false,preciseBinds=false,orderedLocals=false;
    for (const auto& part:skin.parts) {
        const auto& item=data.nodes[part.binding.node];
        if (!item.skin) continue;
        for (size_t i=0;i<item.mesh->primitives_count;++i) {
            const auto& primitive=item.mesh->primitives[i];
            if (!reader.scene.dualWeights(primitive) && !reader.scene.orderedWeights(primitive)) continue;
            preciseLocals=true;
            preciseBinds|=reader.scene.dualBind(*item.skin)!=nullptr;
            orderedLocals|=reader.scene.orderedWeights(primitive)!=nullptr;
        }
    }
    std::vector<RestBasis> restBases;
    SourceOrigins origins;
    for (uint32_t i=0;i<remap.size();++i) {
        if (remap[i]==none) continue;
        const auto& n=data.nodes[i];
        auto& dst=nodes[remap[i]];
        dst.nodeFlags=reader.scene.bindings.restrictions(i);
        if (n.name) {
            skin.charge(std::strlen(n.name));
            dst.name=n.name;
        }
        if (n.parent) dst.parent=remap[n.parent-data.nodes];
        if (n.has_matrix) dst.matrix=glm::make_mat4(n.matrix);
        if (n.has_translation) dst.rest.translation=glm::make_vec3(n.translation);
        if (n.has_rotation) dst.rest.rotation=glm::make_vec4(n.rotation);
        if (n.has_scale) dst.rest.scale=glm::make_vec3(n.scale);
        if (const auto* view=reader.scene.dualLocal(n); preciseLocals && view) {
            const auto payload=reader.scene.view(*view,reader.origin);
            skin.charge(sizeof(RestBasis));
            restBases.push_back({remap[i],load<glm::dvec4>(payload.data()),
                                  load<glm::dvec3>(payload.data()+4*sizeof(double))});
            if (orderedLocals && payload.size()==10*sizeof(double)) {
                skin.charge(sizeof(SourceOrigin));
                origins.nodes.push_back({remap[i],load<glm::dvec3>(payload.data()+7*sizeof(double))});
            }
        }
    }
    std::vector<Joint> joints;
    static_assert(sizeof(glm::dmat3)==9*sizeof(double));
    std::vector<glm::dmat3> bindBases;
    std::vector<uint32_t> seen(nodeCount,none),palette(nodeCount,none),roots(nodeCount,none);
    uint32_t commonRoot=none;
    bool separate=false;
    const auto addNode=[&](uint32_t parent) {
        require(nodes.size()<Rig::maxNodes,"Too many joints or inverse bind variants");
        skin.charge(sizeof(Node));
        nodes.emplace_back().parent=parent;
        return uint32_t(nodes.size()-1);
    };
    auto bind=[&](uint32_t index,const glm::mat4& matrix,glm::dmat3 basis=glm::dmat3(1),
                  bool isolated=false,std::optional<glm::dvec3> origin={}) {
        const auto original=index;
        while (roots[index]==none && nodes[index].parent!=none) index=nodes[index].parent;
        const auto top=roots[index]==none ? index : roots[index];
        for (index=original;index!=none && roots[index]==none;index=nodes[index].parent) roots[index]=top;
        if (commonRoot==none) commonRoot=top;
        else if (commonRoot!=top) separate=true;
        auto& primary=palette[original];
        if (!isolated && primary!=none && joints[primary].inverseBind==matrix &&
            (!preciseBinds || bindBases[primary]==basis)) {
            const auto* exact=origins.bind(primary);
            if (exact ? origin && *exact==*origin : !origin) return primary;
        }
        // Clothing can use a different inverse bind on a shared bone. A
        // private identity child keeps its palette entry distinct while
        // the animated parent and every local override remain shared.
        const auto target=!isolated && primary==none ? original : addNode(original);
        skin.charge(sizeof(Joint));
        const auto next=uint32_t(joints.size());
        joints.push_back({target,matrix});
        if (preciseBinds) {
            skin.charge(sizeof(glm::dmat3));
            bindBases.push_back(basis);
        }
        if (origin) {
            skin.charge(sizeof(SourceOrigin));
            origins.joints.push_back({next,*origin});
        }
        if (!isolated && primary==none) primary=next;
        return next;
    };
    std::vector<uint32_t> byNode(nodeCount,none);
    bool instancedRigid=false;
    for (uint32_t ordinal=0;ordinal<skin.parts.size();++ordinal) {
        checkStop(stop);
        auto& part=skin.parts[ordinal];
        const auto& item=data.nodes[part.binding.node];
        part.binding.rigNode=remap[part.binding.node];
        byNode[part.binding.rigNode]=ordinal;
        if (!item.skin) {
            // The instance transform precedes the node transform. Keep
            // this shared stream in mesh space, including during morphs.
            // Applying the sampled node once per placement avoids an
            // inverse matrix even when an animated scale crosses zero.
            if (item.has_mesh_gpu_instancing) instancedRigid=true;
            else part.rigid=bind(part.binding.rigNode,glm::mat4(1));
            continue;
        }
        const auto& source=*item.skin;
        const auto* matrices=source.inverse_bind_matrices;
        require(!matrices || (matrices->count>=source.joints_count && matrices->count<=Rig::maxNodes),
                "Wrong inverse bind matrix count");
        const auto binds=reader.read(matrices,cgltf_type_mat4,Use::Bind);
        const auto* exact=reader.scene.dualBind(source);
        const auto bases=exact ? reader.scene.view(*exact,reader.origin) : Bytes{};
        const auto bindStride=bases.empty() ? 0 : bases.size()/source.joints_count;
        const auto* auxiliary=reader.scene.associateBind(source);
        const auto relative=auxiliary ? reader.scene.view(*auxiliary,reader.origin) : Bytes{};
        const auto frames=relative.size()/sizeof(AssociateFrame);
        auto& table=skin.influences.associates;
        require(frames<=Rig::maxNodes-table.size(),"Excessive associate joint count");
        skin.charge(relative.size());
        const auto begin=table.size();
        if (frames) {
            table.resize(begin+frames);
            std::memcpy(table.data()+begin,relative.data(),relative.size());
            uint32_t minimum=0;
            for (const auto& frame:std::span(table).subspan(begin)) {
                require(frame.joint>=minimum && frame.joint<source.joints_count &&
                        frame.reference<source.joints_count && frame.reference!=frame.joint,
                        "Invalid associate frame joint index");
                minimum=frame.joint+1;
            }
        }
        size_t next=begin;
        uint32_t top=none;
        part.joints.reserve(source.joints_count);
        for (uint32_t i=0;i<source.joints_count;++i) {
            const auto* node=source.joints[i];
            const auto local=remap[node-data.nodes];
            require(seen[local]!=ordinal,"Repeated joint within a skin");
            seen[local]=ordinal;
            if (source.skeleton) {
                const cgltf_node* parent=node;
                while (parent && parent!=source.skeleton) parent=parent->parent;
                require(parent,"Skeleton root must be an ancestor of every joint");
            }
            const auto matrix=matrices ? load<glm::mat4>(binds.get(i)) : glm::mat4(1);
            const auto basis=exact ? load<glm::dmat3>(bases.data()+i*bindStride) : glm::dmat3(matrix);
            std::optional<glm::dvec3> origin;
            if (orderedLocals && bindStride==12*sizeof(double)) {
                const auto t=load<glm::dvec3>(bases.data()+i*bindStride+9*sizeof(double));
                require(glm::vec3(t)==glm::vec3(matrix[3]),"Precise inverse bind origin mismatch");
                if (t!=glm::dvec3(matrix[3])) origin=t;
            }
            // The ordinary glTF inverse bind is a fallback for tools
            // without associate links. This joint's reference lives in
            // another world frame, so keep its unbound world transform
            // in a dedicated palette entry through pose evaluation.
            if (next<table.size() && table[next].joint==i) {
                for (int c=0;c<4;++c) for (int r=0;r<4;++r)
                    require(std::isfinite(matrix[c][r]) && (r!=3 || matrix[c][r]==float(c==3)),
                            "Invalid associate link fallback matrix");
                require(glm::mat3(basis)==glm::mat3(matrix),"Associate link fallback basis mismatch");
                ++next;
                part.joints.push_back(bind(local,glm::mat4(1),glm::dmat3(1),true));
            } else part.joints.push_back(bind(local,matrix,basis,false,origin));
            if (top==none) top=roots[local];
            require(top==roots[local],"All joints of a skin need a common ancestor");
        }
        for (auto& frame:std::span(table).subspan(begin)) {
            frame.joint=part.joints[frame.joint];
            frame.reference=part.joints[frame.reference];
        }
    }
    if (separate || instancedRigid) {
        const auto sceneRoot=addNode(none);
        for (uint32_t i=0;i<nodeCount;++i)
            if (nodes[i].parent==none) nodes[i].parent=sceneRoot;
        if (instancedRigid) {
            skin.charge(sizeof(Joint));
            const auto identity=uint32_t(joints.size());
            joints.push_back({sceneRoot,glm::mat4(1)});
            if (preciseBinds) {
                skin.charge(sizeof(glm::dmat3));
                bindBases.emplace_back(1.);
            }
            for (auto& part:skin.parts) {
                const auto& item=data.nodes[part.binding.node];
                if (!item.skin && item.has_mesh_gpu_instancing) part.rigid=identity;
            }
        }
    }
    skin.jointCount=uint32_t(joints.size());
    MorphLayout layout;
    // Resolve shared definitions once per selected scene. A camera
    // placed on many nodes can have many independent property curves.
    // Avoid repeatedly walking placements in excluded scenes.
    std::vector<std::vector<cgltf_node*>> groups(reader.scene.targetNodes.size());
    for (size_t g=0;g<groups.size();++g)
        for (auto* node:reader.scene.targetNodes[g])
            if (remap[node-data.nodes]!=none) groups[g].push_back(node);
    // Each material has one sampler per clip. Retain one copy of it
    // even on heavily instanced meshes. The view selects a different
    // sample of that sampler for each independent controller.
    for (const auto& address:reader.scene.bindings.pointers)
        if (Parameter{0,address.target}.material()) {
            auto& nodesForMaterial=groups[address.group];
            if (nodesForMaterial.size()>1) nodesForMaterial.resize(1);
        }
    auto targets=[&](const cgltf_animation_channel& channel) -> std::span<cgltf_node* const> {
        require(channel.sampler,"Missing animation sampler");
        if (channel.target_node) return {&channel.target_node,1};
        const auto* address=reader.scene.pointer(channel);
        require(address && address->group<groups.size(),"Missing animation channel target");
        return groups[address->group];
    };
    auto selected=[&](const cgltf_animation_channel& channel,const cgltf_node* node) {
        const auto target=remap[node-data.nodes];
        // An explicitly selected actor can have a different mesh on
        // one of its joints. That joint's TRS still moves the actor, but
        // its mesh-local weights belong only to the omitted placement.
        return target!=none && (channel.target_path!=cgltf_animation_path_type_weights || byNode[target]!=none);
    };
    std::vector<std::pair<const cgltf_animation*,uint32_t>> selectedClips;
    uint32_t remaining=Rig::maxChannels, keys=Rig::maxKeys;
    for (const auto& clip:std::span(data.animations,data.animations_count)) {
        checkStop(stop);
        uint32_t count{};
        for (const auto& channel:std::span(clip.channels,clip.channels_count))
            for (const auto* node:targets(channel)) {
                if (!selected(channel,node)) continue;
                require(count<remaining,"Excessive actor channels");
                if (channel.target_path==cgltf_animation_path_type_weights) {
                    if (layout.offsets.empty()) {
                        skin.charge((nodes.size()+1)*sizeof(uint32_t));
                        layout.offsets.resize(nodes.size()+1);
                    }
                    const auto target=remap[node-data.nodes];
                    const auto width=reader.scene.morphWidth(node->mesh);
                    require(width,"Weight channel has no morph targets");
                    skin.parts[byNode[target]].morphCount=width;
                    layout.offsets[target+1]=width;
                }
                ++count;
            }
        if (!count) continue;
        require(selectedClips.size()<Rig::maxClips && count<=remaining,"Excessive actor clips or channels");
        remaining-=count;
        skin.charge(sizeof(Clip)+(clip.name ? std::strlen(clip.name) : 0));
        selectedClips.emplace_back(&clip,count);
    }
    if (!layout.offsets.empty()) {
        for (size_t i=1;i<layout.offsets.size();++i) {
            require(layout.offsets[i]<=Rig::maxWeights-layout.offsets[i-1],"Too many animated morph weights");
            layout.offsets[i]+=layout.offsets[i-1];
        }
        skin.charge(layout.offsets.back()*(sizeof(float)+sizeof(uint32_t)));
        layout.rest.resize(layout.offsets.back());
        layout.targetOrder.resize(layout.rest.size());
        for (auto& part:skin.parts) {
            if (!part.morphCount) continue;
            const auto& node=data.nodes[part.binding.node];
            // A reordered set of uniquely named shapes still represents
            // the same controls. Never guess a correspondence from repeated
            // or missing names. Those groups retain their exact slot order.
            auto slots=std::span(layout.targetOrder).subspan(layout.offsets[part.binding.rigNode],part.morphCount);
            std::iota(slots.begin(),slots.end(),0u);
            if (node.mesh->target_names_count==part.morphCount) {
                const auto name=[&](uint32_t slot) {
                    const auto* label=node.mesh->target_names[slot];
                    return std::string_view(label ? label : "");
                };
                std::ranges::sort(slots,{},name);
                part.namedTargets=!name(slots.front()).empty() &&
                    std::ranges::adjacent_find(slots,{},name)==slots.end();
                if (!part.namedTargets) std::iota(slots.begin(),slots.end(),0u);
            }
            part.targetOrder=slots;
            const auto rest=node.weights_count ? std::span(node.weights,node.weights_count)
                                               : std::span(node.mesh->weights,node.mesh->weights_count);
            require(rest.empty() || rest.size()==part.morphCount,"Invalid morph rest weight count");
            std::ranges::copy(rest,layout.rest.begin()+layout.offsets[part.binding.rigNode]);
        }
    }
    const auto materialIds=motionMaterials(reader.scene,document);
    std::vector<Parameter> parameters;
    std::map<decltype(Parameter{}.key()),uint32_t> parameterIds;
    std::vector<Clip> clips(selectedClips.size());
    for (size_t i=0;i<clips.size();++i) {
        auto [clip,count]=selectedClips[i];
        auto& dst=clips[i];
        if (clip->name) dst.name=clip->name;
        // Some exporters repeat shared texture transform channels in a
        // single clip using distinct accessors. Compare decoded samples,
        // including cubic tangents, before coalescing any duplicates.
        using Target=std::tuple<uint32_t,cgltf_animation_path_type,uint32_t,uint32_t>;
        std::map<Target,size_t> indices;
        dst.channels.reserve(count);
        for (const auto& channel:std::span(clip->channels,clip->channels_count))
            for (const auto* node:targets(channel)) {
                if (!selected(channel,node)) continue;
                checkStop(stop);
                Channel track;
                track.node=remap[node-data.nodes];
                const Parameter* parameter=nullptr;
                const auto* address=reader.scene.pointer(channel);
                if (address && address->target!=TargetProperty{}) {
                    Parameter binding{track.node,address->target};
                    if (binding.target==TargetProperty::VisibilityWeight || binding.target==TargetProperty::LightKind ||
                        binding.lightControl())
                        binding.reference=address->rest;
                    else if (binding.material()) {
                        binding.resource=materialIds.at(address->index);
                        require(binding.resource,"Animated material is absent from the source selection");
                        if (binding.target==TargetProperty::AlphaCutoff &&
                            data.materials[address->index].alpha_mode==cgltf_alpha_mode_mask)
                            binding.reference.x=1;
                        if (binding.target==TargetProperty::Emission || binding.target==TargetProperty::EmissiveStrength) {
                            const auto& m=data.materials[address->index];
                            const auto power=m.has_emissive_strength ? m.emissive_strength.emissive_strength : 1.f;
                            binding.reference=glm::vec4(glm::make_vec3(m.emissive_factor),power);
                        }
                    } else if (binding.light()) {
                        const auto& lamp=*node->light;
                        binding.reference=glm::vec4(glm::make_vec3(lamp.color),lamp.intensity);
                    }
                    const auto [it,inserted]=parameterIds.try_emplace(binding.key(),uint32_t(parameters.size()));
                    if (inserted) {
                        skin.charge(sizeof(Parameter));
                        parameters.push_back(binding);
                    }
                    track.parameter=it->second;
                    parameter=&parameters[track.parameter];
                }
                const Target key{track.node,channel.target_path,address ? address->element : none,track.parameter};
                const auto [it,first]=indices.try_emplace(key,dst.channels.size());
                const auto* previous=first ? nullptr : &dst.channels[it->second];
                decodeChannel(reader,skin,track,channel,keys,reader.scene.morphWidth(node->mesh),parameter,previous,stop);
                if (previous) {
                    require(track.property==previous->property && track.interpolation==previous->interpolation &&
                            track.times==previous->times && track.values==previous->values && track.curves==previous->curves,
                            "Conflicting animation samplers for one target");
                } else dst.channels.emplace_back(std::move(track));
            }
        if (dst.channels.size()!=count) dst.channels.shrink_to_fit();
    }
    return {std::move(nodes),std::move(joints),std::move(clips),std::move(layout),std::move(bindBases),
            std::move(restBases),std::move(parameters),std::move(origins)};
}
} // namespace

// The standard loader and the stand-alone character path decode the same
// bindings. Only geometry and placement differ between the two callers.
namespace detail {
Rig decodeMotion(Gltf& gltf,const Source& source,SkinDecode& skin,std::span<const uint8_t> active,std::stop_token stop) {
    Hasher digest;
    Provenance origin;
    accessor::Reader reader{gltf,origin,digest};
    auto rig=decodeRig(reader,source,skin,active,stop);
    rig.validateMotion(stop);
    return rig;
}

namespace {
// Construction is private to the checked source loader. A motion never
// owns the library, so a library can retain it without a reference cycle.
class SourceMotion final : public CharacterMotion {
public:
    SourceMotion(Rig rig,InfluenceTable table,std::vector<CharacterPart> parts,uint64_t bytes,
                 std::vector<CharacterSource> sources={},MorphShapes shapes={},std::vector<CharacterTrack> roots={})
        : CharacterMotion(std::move(rig),std::move(table),std::move(parts),bytes,{},std::move(sources),
                          std::move(shapes),std::move(roots)) {}
};

using MotionPtr=std::shared_ptr<const CharacterMotion>;

// Combine all pending sources in one pass after selection. The former
// revision, if any, is the first entry. Its indices and offsets are fixed.
MotionPtr compose(std::span<const MotionPtr> input,uint64_t budget,std::stop_token stop) {
    const bool addRoot=input.front()->sources().empty();
    const auto root=addRoot ? uint32_t(input.front()->rig().nodes().size())
                            : input.front()->sources()[1].firstNode-1;
    uint64_t countNodes=uint64_t(addRoot),countJoints{},countClips{},countParts{},countSources{};
    uint64_t ordinaryBinds{},ordinaryRows{},rawWeightCount{},associateCount{};
    uint64_t countVertices{},countExtra{},narrowRows{},linearRows{},tracks{},keys{},countMorphs{};
    uint64_t bytes=countNodes*sizeof(Node);
    scene::AssetId last{};
    for (const auto& source:input) {
        checkStop(stop);
        const auto& rig=source->rig();
        const auto& table=source->influenceTable();
        require(!last || source->sources().empty(),"Unexpected nested character assembly");
        const auto bindings=source->parts();
        const auto anchors=source->nodeTracks();
        require(!bindings.empty() || !anchors.empty(),"Missing animation targets");
        require((bindings.empty() || bindings.front().mesh>last) && (anchors.empty() || anchors.front().id>last),
                "The animation target IDs must increase across models");
        if (!bindings.empty()) last=bindings.back().mesh;
        if (!anchors.empty()) last=std::max(last,anchors.back().id);
        countNodes+=rig.nodes().size();
        countJoints+=rig.joints().size();
        if (rig.inverseBindBases().empty()) ordinaryBinds+=rig.joints().size();
        countClips+=rig.clips().size();
        countParts+=source->parts().size();
        countSources+=std::max<size_t>(1,source->sources().size());
        countVertices+=table.rows.size();
        countExtra+=table.extra.size();
        countMorphs+=rig.morphs().rest.size();
        if (table.ends.empty()) narrowRows+=table.rows.size();
        if (table.dual.empty()) linearRows+=table.rows.size();
        if (table.ordered.empty()) ordinaryRows+=table.rows.size();
        rawWeightCount+=table.rawWeights.size();
        associateCount+=table.associates.size();
        for (const auto& clip:rig.clips()) {
            tracks+=clip.channels.size();
            for (const auto& channel:clip.channels) {
                keys+=channel.times.size();
                if (channel.interpolation==Interpolation::WeightCurves)
                    keys+=validateWeightCurves(channel.curves,channel.property==Property::Parameter ?
                                               rig.parameters()[channel.parameter].width() :
                                               uint32_t(rig.restWeights(channel.node).size()),
                                               channel.times.back());
                if (channel.interpolation==Interpolation::TransformCurves)
                    keys+=validateTransformCurves(channel.curves,channel.times.back());
            }
        }
        bytes+=source->motionBytes()-rig.morphs().offsets.size()*sizeof(uint32_t);
        if (source->sources().empty()) bytes+=sizeof(CharacterSource);
        if (source->parts().size()==1 && source->parts().front().mesh==Character::legacyMesh && table.extra.empty()
            && table.dual.empty() && table.ordered.empty() && source->nodeTracks().empty() && rig.morphs().rest.empty()
            && rig.parameters().empty() && !hasTransformCurves(rig))
            bytes+=sizeof(CharacterPart);
    }
    require(countNodes<=Rig::maxNodes && countJoints<=countNodes && countClips<=Rig::maxClips &&
            countParts<=maxMeshes && countSources<maxFiles && countVertices<=UINT32_MAX &&
            countExtra<=UINT32_MAX && tracks<=Rig::maxChannels && keys<=Rig::maxKeys && countMorphs<=Rig::maxWeights,
            "The combined models exceed animation capacity");
    // All parts need end offsets once any vertex has a fifth weight.
    if (countExtra) bytes+=narrowRows*sizeof(uint32_t);
    if (linearRows<countVertices) bytes+=linearRows*sizeof(float);
    if (ordinaryRows<countVertices) bytes+=ordinaryRows*sizeof(OrderedSkin);
    require(rawWeightCount<=UINT32_MAX,"Too many combined ordered skin weights");
    if (ordinaryBinds<countJoints) bytes+=ordinaryBinds*sizeof(glm::dmat3);
    if (countMorphs) bytes+=(countNodes+1)*sizeof(uint32_t);
    require(bytes<=budget,"Character motion budget exceeded");

    std::vector<Node> nodes;
    std::vector<Joint> joints;
    std::vector<glm::dmat3> bindBases;
    if (ordinaryBinds<countJoints) bindBases.reserve(countJoints);
    std::vector<RestBasis> restBases;
    SourceOrigins origins;
    std::vector<Clip> clips;
    std::vector<Parameter> parameters;
    std::vector<CharacterPart> parts;
    std::vector<CharacterSource> sources;
    std::vector<CharacterTrack> roots;
    MorphLayout layout;
    MorphShapes morphs;
    if (countMorphs) {
        layout.offsets.reserve(countNodes+1);
        layout.offsets.push_back(0);
        layout.rest.reserve(countMorphs);
        layout.targetOrder.reserve(countMorphs);
    }
    InfluenceTable weights;
    nodes.reserve(countNodes);
    joints.reserve(countJoints);
    clips.reserve(countClips);
    parts.reserve(countParts);
    sources.reserve(countSources);
    weights.rows.reserve(countVertices);
    weights.extra.reserve(countExtra);
    if (countExtra) weights.ends.reserve(countVertices);
    if (linearRows<countVertices) weights.dual.reserve(countVertices);
    if (ordinaryRows<countVertices) {
        weights.ordered.reserve(countVertices);
        weights.rawWeights.reserve(rawWeightCount);
        weights.associates.reserve(associateCount);
    }
    for (const auto& source:input) {
        checkStop(stop);
        const auto& rig=source->rig();
        const auto& table=source->influenceTable();
        const CharacterSource base{uint32_t(nodes.size()),uint32_t(joints.size()),
                                   uint32_t(clips.size()),uint32_t(parts.size())};
        const auto vertex=uint32_t(weights.rows.size()),extra=uint32_t(weights.extra.size());
        const bool single=source->sources().empty();
        if (single) sources.push_back(base);
        else sources.assign(source->sources().begin(),source->sources().end());
        for (auto node:rig.nodes()) {
            if (node.parent!=none) node.parent+=base.firstNode;
            else if (single) node.parent=root;
            nodes.push_back(std::move(node));
        }
        // Insert once. A fixed matrix cannot be overridden by a joint
        // channel or local TRS edit, even when node names collide.
        if (addRoot && !base.firstNode) nodes.emplace_back().matrix=glm::mat4(1);
        if (countMorphs) {
            const auto& local=rig.morphs();
            const auto prior=uint32_t(layout.rest.size());
            for (size_t i=1;i<local.offsets.size();++i) layout.offsets.push_back(prior+local.offsets[i]);
            layout.rest.insert(layout.rest.end(),local.rest.begin(),local.rest.end());
            layout.targetOrder.insert(layout.targetOrder.end(),local.targetOrder.begin(),local.targetOrder.end());
            // Fill static nodes and the synthetic composition root.
            layout.offsets.resize(nodes.size()+1,uint32_t(layout.rest.size()));
            const auto& shapes=MorphAccess::shapes(*source);
            morphs.insert(morphs.end(),shapes.begin(),shapes.end());
        }
        for (auto joint:rig.joints()) {
            joint.node+=base.firstNode;
            joints.push_back(joint);
        }
        if (ordinaryBinds<countJoints) {
            const auto exact=rig.inverseBindBases();
            if (exact.empty()) {
                for (const auto& joint:rig.joints()) bindBases.emplace_back(joint.inverseBind);
            } else bindBases.insert(bindBases.end(),exact.begin(),exact.end());
        }
        for (auto entry:rig.restBases()) {
            entry.node+=base.firstNode;
            restBases.push_back(entry);
        }
        for (auto entry:rig.sourceOrigins().nodes) {
            entry.slot+=base.firstNode;
            origins.nodes.push_back(entry);
        }
        for (auto entry:rig.sourceOrigins().joints) {
            entry.slot+=base.firstJoint;
            origins.joints.push_back(entry);
        }
        const auto firstParameter=uint32_t(parameters.size());
        for (auto entry:rig.parameters()) {
            entry.node+=base.firstNode;
            parameters.push_back(entry);
        }
        for (const auto& clip:rig.clips()) {
            checkStop(stop);
            auto& target=clips.emplace_back(clip);
            for (auto& channel:target.channels) {
                channel.node+=base.firstNode;
                if (channel.parameter!=none) channel.parameter+=firstParameter;
            }
        }
        for (auto track:source->nodeTracks()) {
            track.rigNode+=base.firstNode;
            roots.push_back(track);
        }
        for (auto part:source->parts()) {
            part.rigNode+=base.firstNode;
            part.firstVertex+=vertex;
            parts.push_back(part);
        }
        if (linearRows<countVertices) {
            if (table.dual.empty()) weights.dual.insert(weights.dual.end(),table.rows.size(),0.f);
            else weights.dual.insert(weights.dual.end(),table.dual.begin(),table.dual.end());
        }
        if (ordinaryRows<countVertices) weights.appendOrdered(table,table.rows.size(),base.firstJoint);
        for (auto row:table.rows) {
            if (!(weights.rows.size()&65535)) checkStop(stop);
            row.joints+=base.firstJoint;
            weights.rows.push_back(row);
        }
        if (countExtra) {
            if (table.ends.empty()) weights.ends.insert(weights.ends.end(),table.rows.size(),extra);
            else for (auto end:table.ends) weights.ends.push_back(extra+end);
            for (auto item:table.extra) {
                if (!(weights.extra.size()&65535)) checkStop(stop);
                item.joint+=base.firstJoint;
                weights.extra.push_back(item);
            }
        }
    }
    Rig rig{std::move(nodes),std::move(joints),std::move(clips),std::move(layout),std::move(bindBases),
            std::move(restBases),std::move(parameters),std::move(origins)};
    rig.validateMotion(stop);
    validateOrderedFrames(rig,parts,weights,stop);
    validateMorphs(rig,parts,morphs,stop);
    return std::make_shared<SourceMotion>(std::move(rig),std::move(weights),std::move(parts),bytes,
                                           std::move(sources),std::move(morphs),std::move(roots));
}
} // namespace

void appendMotion(Builder& output,SkinDecode&& skin,Rig&& rig) {
    checkStop(output.stop);
    require(!skin.parts.empty() || !skin.tracks.empty(),"Missing animated model targets");
    if ((!skin.tracks.empty() || !skin.influences.extra.empty() || !skin.influences.dual.empty() ||
          !skin.influences.ordered.empty() || !skin.shapes.empty() ||
          !rig.parameters().empty() || hasTransformCurves(rig)) && skin.parts.size()==1 &&
        skin.parts.front().binding.mesh==Character::legacyMesh)
        skin.charge(sizeof(CharacterPart)); // Extended packs include an explicit part table.
    require(skin.used<=remainingMotion(output),"Character motion budget exceeded");
    std::vector<CharacterPart> parts;
    parts.reserve(skin.parts.size());
    for (const auto& item:skin.parts) parts.push_back(item.binding);
    validateOrderedFrames(rig,parts,skin.influences,output.stop);
    validateMorphs(rig,parts,skin.shapes,output.stop);
    output.pendingMotion.push_back(std::make_shared<SourceMotion>(std::move(rig),std::move(skin.influences),
        std::move(parts),skin.used,std::vector<CharacterSource>{},std::move(skin.shapes),std::move(skin.tracks)));
    output.motionReserved+=skin.used;
}

void finishMotion(Builder& output) {
    (void)remainingMotion(output);
    auto& pending=output.pendingMotion;
    if (pending.empty()) return;
    if (output.motion) pending.insert(pending.begin(),output.motion);
    output.motion=pending.size()==1 ? std::move(pending.front()) : compose(pending,output.motionLimit,output.stop);
    pending.clear();
    output.motionReserved=0;
}
// Use the same section boundaries as the uploader. A gap before the
// first referenced vertex, or padding on the final extended joint pair,
// can change the charge even when two meshes have the same vertex count.
static SkinUpload measureSkin(const CharacterMotion& actor,const Geometry& data,
        const CharacterPart& binding,bool morph,std::stop_token stop,auto section,auto select,bool* precise=nullptr) {
    require(binding.vertices==data.vertices.size(),"Character influence count differs from the selected geometry");
    const auto& weights=actor.influenceTable();
    require(binding.firstVertex<=weights.rows.size() &&
            binding.vertices<=weights.rows.size()-binding.firstVertex,"Invalid character influence range");
    uint64_t rows{},extraWords{};
    for (const auto& range:data.sections) {
        checkStop(stop);
        require(validElements(data.topology(size_t(&range-data.sections.data())),range.indexCount) &&
                range.firstIndex<=data.indices.size() &&
                range.indexCount<=data.indices.size()-range.firstIndex,"Invalid character section size");
        auto indices=std::span(data.indices).subspan(range.firstIndex,range.indexCount);
        uint32_t low=UINT32_MAX,high{};
        while (!indices.empty()) {
            checkStop(stop);
            const auto part=indices.first(std::min<size_t>(indices.size(),65536));
            const auto bounds=std::ranges::minmax(part);
            low=std::min(low,bounds.min);
            high=std::max(high,bounds.max);
            indices=indices.subspan(part.size());
        }
        require(high<binding.vertices,"Invalid character section range");
        section(high-low+1);
        if (morph) continue; // Morph sections consume the bind influences directly.
        rows+=high-low+1;
        uint64_t expanded{};
        for (uint32_t index=low;index<=high;++index) {
            if (!(index&65535)) checkStop(stop);
            const auto vertex=binding.firstVertex+index;
            const auto& row=weights.rows[vertex];
            for (unsigned k=0;k<4;++k) if (row.weights[k]!=0) select(row.joints[k]);
            const auto extra=weights.additional(vertex);
            if (weights.dualWeight(vertex)>0) {
                if (precise) *precise=true;
                for (int k=0;k<4;++k) if (row.weights[k]>0) ++expanded;
                expanded+=extra.size();
            } else if (!extra.empty()) expanded+=4+extra.size();
            for (const auto& w:extra) select(w.joint);
        }
        extraWords+=(expanded+1)/2;
    }
    require(rows<=binding.vertices && extraWords<=UINT32_MAX,"Unaddressable skin upload");
    return {uint32_t(rows),uint32_t(extraWords),!morph && !data.tangents.empty(),morph};
}

std::vector<SkinUpload> skinUploads(const Library& library,const CharacterMotion* motion,std::stop_token stop) {
    if (!motion) return {};
    const auto shapes=library.meshes();
    // Older single-part exports implicitly animated mesh 1. Other IDs
    // must travel in the index so planning never guesses from mesh order.
    bool needed=std::ranges::any_of(motion->parts(),[](const auto& part) {
        return part.mesh!=Character::legacyMesh;
    });
    if (!needed && motion->influenceTable().extra.empty() && motion->influenceTable().dual.empty() &&
        motion->influenceTable().ordered.empty() &&
        std::ranges::none_of(shapes,[](const Mesh& mesh) { return !mesh.data->tangents.empty(); })) return {};
    std::vector<SkinUpload> costs(shapes.size());
    const auto ignore=[](uint32_t){};
    for (size_t i=0;i<shapes.size();++i) {
        const auto& mesh=shapes[i];
        const auto* part=motion->part(mesh.id);
        if (!part) continue;
        require(mesh.storage.owner==i,"Skinned meshes need distinct deformation streams");
        costs[i]=measureSkin(*motion,*mesh.data,*part,motion->usesPosedVertices(mesh.id),stop,ignore,ignore);
        // A single legacy mesh with a direct pose needs no per-mesh
        // cost record. The index already implies its animated binding.
        needed=needed || costs[i].tangents || costs[i].extraWords!=0;
    }
    if (!needed) costs.clear();
    return costs;
}
} // namespace detail

void InfluenceTable::appendOrdered(const InfluenceTable& source,size_t count,uint32_t firstJoint,
                                   std::span<const uint32_t> remap) {
    require(source.ordered.empty() || source.ordered.size()==count,"Wrong number of ordered skin rows");
    require(source.rawWeights.size()<=UINT32_MAX-rawWeights.size(),"Too many ordered skin weights");
    if (ordered.empty()) ordered.resize(rows.size());
    if (source.ordered.empty()) {
        ordered.resize(rows.size()+count);
        return;
    }
    const auto offset=uint32_t(rawWeights.size());
    for (auto v:source.ordered) {
        if (v.count) {
            v.first+=offset;
            if (remap.empty()) v.frame+=firstJoint;
            else {
                require(v.frame<remap.size(),"Invalid ordered skin mesh frame");
                v.frame=remap[v.frame];
            }
        }
        ordered.push_back(v);
    }
    rawWeights.insert(rawWeights.end(),source.rawWeights.begin(),source.rawWeights.end());
    // Associate mappings are per skin and belong to the decoded actor.
    // Individual geometry streams do not own these links.
    require(remap.empty() || source.associates.empty(),"Unexpected associate metadata in a primitive");
    for (auto v:source.associates) {
        v.joint+=firstJoint;
        v.reference+=firstJoint;
        associates.push_back(v);
    }
}

void InfluenceTable::validateOrdered(size_t vertex,uint32_t jointCount) const {
    if (ordered.empty()) return;
    const auto& op=ordered[vertex];
    if (!op.count) {
        require(op==OrderedSkin{},"Invalid empty ordered skin row");
        return;
    }
    using Mode=OrderedSkin::Mode;
    require(op.frame<jointCount && op.count<=jointCount && op.firstDual<op.count &&
            op.mode>=Mode::Normalize && op.mode<=Mode::Additive &&
            op.first<=rawWeights.size() && op.count<=rawWeights.size()-op.first &&
            (dualWeight(vertex) ? op.mode!=Mode::Additive || op.firstDual==op.count-1 : !op.firstDual),
            "Invalid ordered skin operation");
    const auto raw=std::span(rawWeights).subspan(op.first,op.count);
    double sum{};
    for (double w:raw) {
        require(w>0 || (op.mode==Mode::Additive && w<0),"Invalid ordered skin weight");
        sum+=std::abs(w);
    }
    require(std::isfinite(sum),"Invalid ordered skin weight total");
    size_t cursor{};
    const auto check=[&](uint32_t joint,float weight) {
        require(joint!=op.frame && cursor<raw.size() &&
                std::abs(std::abs(raw[cursor])/sum-weight)<=4*std::numeric_limits<float>::epsilon(),
                "Ordered skin weights do not match normalized influences");
        ++cursor;
    };
    const auto& row=rows[vertex];
    for (int i=0;i<4;++i) if (row.weights[i]>0) check(row.joints[i],row.weights[i]);
    for (const auto& w:additional(vertex)) check(w.joint,w.weight);
    require(cursor==raw.size(),"Invalid ordered skin influence count");
}

bool CharacterMotion::usesPosedVertices(scene::AssetId mesh) const noexcept {
    if (hasMorphs(mesh)) return true;
    const auto& rows=influenceTable().ordered;
    if (rows.empty()) return false;
    const auto* binding=part(mesh);
    return binding && std::ranges::any_of(std::span(rows).subspan(binding->firstVertex,binding->vertices),
                                         [](const auto& row){return row.count!=0;});
}

// Match the FBX evaluator's reciprocal convention at collapsed mesh
// frames. The affine zero map keeps the authored translation in world
// space and allows the mesh to become visible again on a later key.
static glm::dmat4 orderedInverse(const glm::dmat4& frame,bool& collapsed) {
    const auto x=glm::dvec3(frame[0]),y=glm::dvec3(frame[1]),z=glm::dvec3(frame[2]);
    // Use the source determinant expansion before computing cofactors.
    // Reassociation can flip its sign at a collapsed rotated axis.
    const auto determinant=-z.x*y.y*x.z+y.x*z.y*x.z+z.x*x.y*y.z
                           -x.x*z.y*y.z-y.x*x.y*z.z+x.x*y.y*z.z;
    collapsed|=std::abs(determinant)<=std::sqrt(std::numeric_limits<double>::min());
    if (collapsed) return glm::dmat4(glm::dmat3(0.));
    const auto rows=glm::dmat3(glm::cross(y,z),glm::cross(z,x),glm::cross(x,y));
    const auto basis=glm::transpose(rows)*(1./determinant);
    glm::dmat4 result(basis);
    result[3]=glm::dvec4(-(basis*glm::dvec3(frame[3])),1.);
    return result;
}

// ViewScene computes additive products and running DQ sums in the
// coordinate frame of the mesh. The normalized joint streams supply
// the joint order. Raw mass and reset offsets come from OrderedSkin.
static glm::dmat4 orderedMatrix(const InfluenceTable& table,size_t vertex,
                                std::span<const glm::mat4> palette,std::span<const glm::dmat3> bases,
                                std::span<const animation::PoseOrigin> origins) {
    require((bases.empty() || bases.size()==palette.size()) &&
            (origins.empty() || origins.size()==palette.size()),"Invalid ordered skin basis or origin count");
    using Mode=OrderedSkin::Mode;
    const auto& op=table.ordered[vertex];
    const auto fraction=double(table.dualWeight(vertex));
    const bool additive=op.mode==Mode::Additive;
    const auto world=[&](uint32_t joint) {
        auto m=glm::dmat4(palette[joint]);
        if (!origins.empty()) m[3]=glm::dvec4(origins[joint].position,1.);
        if (!bases.empty())
            for (int i=0;i<3;++i) m[i]=glm::dvec4(bases[joint][i],0.);
        return m;
    };
    const auto frame=world(op.frame);
    bool collapsed=!origins.empty() && origins[op.frame].collapsed;
    const auto inverse=orderedInverse(frame,collapsed);
    const auto& row=table.rows[vertex];
    const auto extra=table.additional(vertex);
    const auto raw=std::span(table.rawWeights).subspan(op.first,op.count);
    glm::dmat4 linear(additive ? 1. : 0.);
    glm::dquat real{0,0,0,0},dual{0,0,0,0};
    double sum{};
    uint32_t i{};
    const auto add=[&](uint32_t index) {
        const auto m=world(index);
        const auto weight=raw[i];
        sum+=weight;
        const bool active=fraction && i>=op.firstDual;
        auto local=(additive || active || collapsed) ? inverse*m : glm::dmat4(1.);
        if (additive && !table.associates.empty()) {
            const auto& frames=table.associates;
            const auto at=std::ranges::lower_bound(frames,index,{},&AssociateFrame::joint);
            if (at!=frames.end() && at->joint==index) {
                bool singular=!origins.empty() && origins[at->reference].collapsed;
                const auto relative=orderedInverse(world(at->reference),singular);
                // The associate may be outside the moving mesh hierarchy.
                // Keep both bind changes of basis on the correct side.
                local=glm::dmat4(at->left)*relative*m*glm::dmat4(at->right);
            }
        }
        if (fraction<1.) {
            if (additive) linear=(local*weight+glm::dmat4(1.-weight))*linear;
            else linear+=(collapsed ? frame*local : m)*weight;
        }
        if (active) {
            const auto part=animation::DualJoint(glm::mat4(local),glm::dmat3(local));
            // Keep the decomposed source quaternion through accumulation.
            // A collapsed or sheared joint can carry a non-unit magnitude.
            // Only the weighted sum is normalized for deformation.
            const auto q=part.real;
            // Additive DQ retains just the final nonzero link. Its
            // scalar cancels exactly during normalization, including a
            // negative weight or a magnitude whose square underflows.
            const auto amount=additive ? 1. : animation::rotationDot(real,q)<0 ? -weight : weight;
            real+=q*amount;
            dual+=(glm::dquat(0.,glm::dvec3(local[3])*.5)*q)*amount;
        }
        ++i;
    };
    for (int j=0;j<4;++j) if (row.weights[j]>0) add(row.joints[j]);
    for (const auto& w:extra) add(w.joint);

    if (fraction<1.) {
        if (additive) linear=frame*linear;
        else if (op.mode==Mode::Normalize) linear/=sum;
        else linear+=frame*(1.-sum);
        linear*=1.-fraction;
    } else linear=glm::dmat4(0.);
    if (fraction) {
        const auto length2=animation::rotationDot(real,real);
        require(length2>0 && std::isfinite(length2),"Invalid ordered skin orientation");
        auto rigid=glm::mat4_cast(real/std::sqrt(length2));
        const auto t=(dual*glm::conjugate(real))*(2./length2);
        rigid[3]={t.x,t.y,t.z,1.};
        if (op.mode==Mode::Normalize) rigid/=sum;
        else if (op.mode==Mode::TotalOne) rigid+=glm::dmat4(1.-sum);
        rigid[3][3]=1.;
        linear+=frame*rigid*fraction;
    }
    linear[3][3]=1.;
    const auto result=glm::mat4(linear);
    for (int c=0;c<4;++c) for (int r=0;r<3;++r)
        require(std::isfinite(result[c][r]),"Ordered skin transform exceeds pose range");
    return linear;
}

glm::mat4 InfluenceTable::transform(size_t vertex,std::span<const glm::mat4> palette,glm::vec3& position,
                                    std::span<const glm::dmat3> bases,std::span<const animation::PoseOrigin> origins) const {
    if (!ordered.empty() && ordered[vertex].count) {
        const auto m=orderedMatrix(*this,vertex,palette,bases,origins);
        position=glm::vec3(m*glm::dvec4(position,1.));
        return glm::mat4(m);
    }
    const auto m=matrix(vertex,palette,bases);
    position=glm::vec3(m*glm::vec4(position,1));
    return m;
}

glm::mat4 InfluenceTable::matrix(size_t vertex,std::span<const glm::mat4> palette,
                                 std::span<const glm::dmat3> bases) const {
    const auto& row=rows[vertex];
    if (!ordered.empty() && ordered[vertex].count)
        return glm::mat4(orderedMatrix(*this,vertex,palette,bases,{}));
    const auto extraWeights=additional(vertex);
    const auto fraction=dualWeight(vertex);
    if (!fraction) return skinMatrix(row,palette,extraWeights);
    require(bases.empty() || bases.size()==palette.size(),"Invalid dual quaternion basis count");
    animation::DualBlend blend(fraction);
    const auto add=[&](uint32_t joint,float weight) {
        const auto& m=palette[joint];
        if (bases.empty()) blend.add(m,weight);
        else blend.add(m,animation::DualJoint(m,bases[joint]),weight);
    };
    for (unsigned j=0;j<4;++j)
        if (row.weights[j]>0) add(row.joints[j],row.weights[j]);
    for (const auto& w:extraWeights) add(w.joint,w.weight);
    return blend.matrix();
}

const CharacterPart* CharacterMotion::part(scene::AssetId mesh) const noexcept {
    const auto found=std::ranges::lower_bound(parts(),mesh,{},&CharacterPart::mesh);
    return found!=parts().end() && found->mesh==mesh ? &*found : nullptr;
}

CharacterEstimate CharacterMotion::estimate(std::span<const Mesh> shapes,uint64_t payloadBytes,uint32_t slots) const {
    return estimateBinding(shapes,payloadBytes,slots,true);
}

CharacterEstimate CharacterMotion::estimateBinding(std::span<const Mesh> shapes,uint64_t payloadBytes,
                                                   uint32_t slots,bool requireTarget) const {
    if (!slots || slots>4096) throw std::invalid_argument("Expected between one and 4096 animation slots");
    CharacterEstimate total{payloadBytes,rig().poseBytes()*slots};
    // The animation budget is available before indexed texture payloads
    // load. Reserve room for every legal mapping on the affected layers.
    std::vector<uint64_t> surfaces;
    for (const auto& binding:rig().parameters())
        if (binding.material()) surfaces.push_back(binding.resource);
    std::ranges::sort(surfaces);
    const auto countSurfaces=std::ranges::unique(surfaces).begin()-surfaces.begin();
    constexpr auto materialBytes=sizeof(MaterialPose)+maxTextureCoordinates*sizeof(MaterialPose::Transform);
    total.solverBytes+=uint64_t(countSurfaces)*materialBytes*(2ull*slots+1);
    total.slots=slots;
    const auto charge=[&](uint64_t size) {
        if (size>UINT64_MAX-total.uploadBytes) throw std::length_error("Character upload size overflow");
        total.uploadBytes+=size;
    };
    // The deformation pass remaps joints independently per section.
    // Count each palette entry once in its section, exactly as the upload
    // builder does, before making any per-slot geometry or pose allocation.
    std::vector<uint32_t> seen(rig().joints().size());
    uint64_t skinRows{};
    bool bindTangents{},precise{};
    uint32_t sequence{};
    for (size_t i=0;i<shapes.size();++i) {
        const auto& mesh=shapes[i];
        const auto* binding=part(mesh.id);
        require(mesh.data && mesh.storage.owner<shapes.size(),"Invalid character geometry storage");
        const auto& data=*mesh.data;
        if (!binding && mesh.storage.owner!=i) {
            require(!part(shapes[mesh.storage.owner].id),"Rigid geometry aliases a skin");
            continue;
        }
        // Auxiliary channels belong to the shared CPU mesh. They are
        // never duplicated into the standard deformation stream.
        require(total.uploadBytes>=data.channels.storage.size(),"Incomplete character mesh payload");
        total.uploadBytes-=data.channels.storage.size();
        const uint64_t copies=binding ? slots : 1;
        total.vertices+=data.vertices.size()*copies;
        total.indices+=data.indices.size()*copies;
        total.sections+=data.sections.size()*copies;
        if (!binding) continue;
        require(mesh.storage.owner==i,"Skinned meshes need distinct deformation streams");
        charge((mesh.cookedBytes()-data.channels.storage.size())*(slots-1));
        const auto* morph=detail::MorphAccess::find(*this,mesh.id);
        const bool direct=usesPosedVertices(mesh.id);
        uint64_t attributes{};
        if (direct) {
            if (morph) detail::validateMorphMesh(*morph,mesh,{});
            attributes=(uint64_t(!data.colors.empty())+uint64_t(!data.tangents.empty()))*sizeof(glm::vec4)+
                       data.uvStride()*sizeof(glm::vec2);
            total.solverBytes+=data.vertices.size()*(sizeof(Vertex)+attributes)*slots;
            if (morph) total.solverBytes+=morph->normals.groups*sizeof(glm::dvec3)*slots;
        }
        const auto upload=detail::measureSkin(*this,data,*binding,direct,{},[&](uint32_t count) {
            ++sequence;
            if (direct) total.solverBytes+=2*attributes*count*slots;
        },[&](uint32_t joint) {
            if (seen[joint]!=sequence) {
                seen[joint]=sequence;
                total.remappedJoints+=slots;
            }
        },&precise);
        bindTangents|=upload.tangents;
        skinRows+=uint64_t(upload.rows)*slots;
        charge(uint64_t(upload.extraWords)*16*slots);
    }
    if (requireTarget && !sequence && nodeTracks().empty())
        throw std::invalid_argument("The selected level has no animation targets");
    if (bindTangents) charge(skinRows*sizeof(glm::vec4));
    if (total.vertices>UINT32_MAX || total.indices>UINT32_MAX || total.sections>1'048'576)
        throw std::length_error("Character batch exceeds geometry limits");
    if (total.remappedJoints>1'048'576) throw std::length_error("Excessive character joint count");
    // The view stages the remapped bases and the scene retains the
    // last accepted pose independently for culling and CPU materialization.
    if (precise) total.solverBytes+=2*total.remappedJoints*sizeof(glm::dmat3);
    return total;
}

uint32_t Character::requiredSlots(const scene::Document& scene,std::span<const scene::AssetId> scripts,
        uint32_t capacity,std::vector<Controller>* result,std::span<const CharacterPart> parts,
        std::vector<Placement>* assignments,scene::ObjectId preview,const scene::TransformGraph* live,
        std::span<const CharacterTrack> tracks) {
    if ((!scripts.empty() && (!scripts.front() || preview)) || !std::ranges::is_sorted(scripts) ||
        std::ranges::adjacent_find(scripts)!=scripts.end())
        throw std::invalid_argument("Invalid animation controller list");
    auto animated=[&](scene::AssetId id) {
        return parts.empty() ? tracks.empty() && id==legacyMesh : std::ranges::binary_search(parts,id,{},&CharacterPart::mesh);
    };
    std::vector<Controller> next;
    std::vector<Placement> placements;
    struct Ancestor { scene::ObjectId parent; uint32_t slot; };
    std::unordered_map<scene::ObjectId,Ancestor> tree;
    tree.reserve(scene.objects.size());
    for (const auto& entry:scene.objects) {
        scene::AssetId controller{};
        for (auto script:entry.scripts)
            if (std::ranges::binary_search(scripts,script)) {
                if (controller) throw std::invalid_argument("An object needs a single animation controller");
                controller=script;
            }
        const auto id=entry.transform.id;
        const bool character=entry.mesh && animated(entry.mesh->asset);
        const bool track=entry.mount && entry.mount->controller();
        if (track && (character || !std::ranges::binary_search(tracks,entry.mount->asset,{},&CharacterTrack::id)))
            throw std::invalid_argument("Missing or ambiguous animation controller binding");
        if (controller || (preview && preview==id)) {
            if (!character && !track) throw std::invalid_argument("Animation controller needs an animated model or transform");
            if (next.size()>=4096) throw std::length_error("Too many character controllers");
            next.push_back({id,controller});
        }
        auto parent=entry.transform.parent;
        if (live) {
            const auto node=live->parent(live->find(id));
            parent=node ? live->id(node) : 0;
        }
        tree.emplace(id,Ancestor{parent,animation::none});
        if (character) placements.push_back({id,entry.mesh->asset,0});
        if (track) placements.push_back({id,entry.mount->asset,0,true});
    }
    if (preview && next.empty()) throw std::invalid_argument("Missing character preview object");
    std::ranges::sort(next,{},&Controller::object);
    for (uint32_t i=0;i<next.size();++i) tree.at(next[i].object).slot=i;
    // An animated child inherits the closest controller in its scene
    // hierarchy. A nested controller always starts an independent pose.
    const auto rest=uint32_t(next.size());
    bool resting=false;
    std::vector<Ancestor*> trail;
    for (auto& placement:placements) {
        trail.clear();
        auto id=placement.object;
        auto slot=rest;
        while (id) {
            auto& ancestor=tree.at(id);
            if (ancestor.slot!=animation::none) { slot=ancestor.slot; break; }
            require(trail.size()<tree.size(),"Cyclic character hierarchy");
            trail.push_back(&ancestor);
            id=ancestor.parent;
        }
        for (auto* entry:trail) entry->slot=slot;
        placement.slot=slot;
        resting|=slot==rest;
    }
    const auto needed=std::max(1u,rest+uint32_t(resting));
    if (needed>4096) throw std::length_error("Too many character slots");
    if (capacity>4096 || (capacity && needed>capacity))
        throw std::length_error("Not enough reserved character slots for this scene");
    if (assignments) {
        for (auto& row:placements) row.slot=row.slot==rest ? 0u : row.slot+uint32_t(resting);
        std::ranges::sort(placements,{},&Placement::object);
        *assignments=std::move(placements);
    }
    if (result) *result=std::move(next);
    return needed;
}

Bounds CharacterMotion::partBounds(const Mesh& mesh,const CharacterPart& binding,
                                    std::span<const glm::mat4> palette,std::stop_token stop,
                                    std::span<const float> weights,std::span<const glm::dmat3> bases,
                                    std::span<const animation::PoseOrigin> origins) const {
    checkStop(stop);
    const auto* expected=part(mesh.id);
    require(expected && *expected==binding && palette.size()==rig().joints().size() &&
            (weights.empty() || weights.size()==rig().morphs().rest.size()) && mesh.data &&
            mesh.data->vertices.size()==binding.vertices && !mesh.data->indices.empty(),
            "Invalid animated part, geometry or joint palette");
    std::vector<glm::vec3> positions;
    if (const auto* shape=detail::MorphAccess::find(*this,mesh.id)) {
        if (weights.empty()) detail::validateMorphMesh(*shape,mesh,stop);
        else {
            positions.resize(binding.vertices);
            morphPositions(mesh,weights,positions,stop);
        }
    }
    const auto limit=glm::vec3(std::numeric_limits<float>::max());
    Bounds result{limit,-limit};
    size_t visited=0;
    for (auto index:mesh.data->indices) {
        if (!(visited++&65535)) checkStop(stop);
        require(index<binding.vertices,"Invalid animated part vertex");
        const auto position=positions.empty() ? mesh.data->vertices[index].position : positions[index];
        const auto point=skinPosition(binding.firstVertex+index,palette,position,bases,origins);
        if (!glm::all(glm::lessThanEqual(glm::abs(point),limit)))
            throw std::invalid_argument("Non-finite character position");
        result.lower=glm::min(result.lower,point);
        result.upper=glm::max(result.upper,point);
    }
    return result;
}

Bounds Character::bounds(animation::Time time,std::stop_token stop,scene::AssetId mesh) const {
    checkStop(stop);
    animation::Pose pose(rig());
    if (time.clip!=animation::none || time.seconds!=0) pose.sample(time);
    const auto palette=pose.palette();
    // A transform controller has no invented surface. Bounds on a
    // transform-only source enclose its sampled controller origins.
    if (parts().empty() || (mesh && !part(mesh))) {
        const auto limit=glm::vec3(std::numeric_limits<float>::max());
        Bounds result{limit,-limit};
        bool found=false;
        for (const auto& track:nodeTracks()) {
            if (mesh && mesh!=track.id) continue;
            const auto point=glm::vec3(pose.models()[track.rigNode][3]);
            result.lower=glm::min(result.lower,point);
            result.upper=glm::max(result.upper,point);
            found=true;
        }
        require(found,"Unknown character target");
        return result;
    }
    if (mesh) {
        const auto* binding=part(mesh);
        require(binding,"Unknown character mesh ID");
        return partBounds(*assets->mesh(mesh),*binding,palette,stop,pose.weights(),pose.jointBases(),pose.jointOrigins());
    }
    const auto limit=glm::vec3(std::numeric_limits<float>::max());
    Bounds result{limit,-limit};
    for (const auto& binding:parts()) {
        const auto box=partBounds(*assets->mesh(binding.mesh),binding,palette,stop,pose.weights(),pose.jointBases(),pose.jointOrigins());
        result.lower=glm::min(result.lower,box.lower);
        result.upper=glm::max(result.upper,box.upper);
    }
    return result;
}

CharacterPtr Character::open(const fs::path& input,const CharacterOptions& options,std::stop_token stop) {
    return convert(input,options,stop,{});
}

CharacterPtr Character::createProject(const fs::path& input,const fs::path& directory,
        const CharacterOptions& options,std::stop_token stop) {
    checkStop(stop);
    const auto target=platform::fileIoPath(fs::absolute(directory),true);
    require(!target.filename().empty() && !fs::exists(target) && fs::is_directory(target.parent_path()),
            "Choose a new project directory inside an existing folder");
    auto stage=target;
    stage+=".character-"+std::to_string(std::random_device{}());
    if (!fs::create_directory(stage)) throw std::runtime_error("Cannot stage character sources");
    try {
        auto prepared=convert(input,options,stop,stage);
        if (const auto* scene=prepared->scenery()) {
            const bool actors=std::ranges::any_of(scene->objects,[](const auto& entry) {
                return entry.mount || entry.camera || (entry.mesh && entry.mesh->attributes.pose());
            });
            scene->saveNew(stage/(actors ? "Actors.scene.json" : "Scenery.scene.json"));
        }
        checkStop(stop);
        platform::publishNewDirectory(stage,target);
        return prepared;
    } catch (...) {
        std::error_code ignored;
        fs::remove_all(stage,ignored);
        throw;
    }
}

CharacterPtr Character::openEditable(const fs::path& recipe,uint64_t motionLimitBytes,
        unsigned workers,std::stop_token stop,LibraryPtr previous,std::string_view replacement) {
    checkStop(stop);
    require(recipe.extension()==".json" && (!previous || !previous->stats().packed),
            "Expected an editable character library");
    auto library=replacement.empty()
        ? Loader(workers,motionLimitBytes).open(recipe,std::move(previous),stop)
        : prepareRevision(recipe,replacement,std::move(previous),workers,stop,motionLimitBytes);
    require(bool(library->motion()),"Missing character selection in the library recipe");
    return fromLibrary(std::move(library));
}

CharacterPtr Character::fromLibrary(LibraryPtr library) {
    if (!library || !library->motion()) return {};
    const auto& motion=*library->motion();
    return CharacterPtr(new Character(std::move(library),motion));
}

// A changing skin is visual. The script-visible joint and clip cursors
// still belong to the running game, including any saved poses. Ensure the
// candidate can consume them before touching the renderer.
void Character::requirePlaybackLayout(const Character& next) const {
    const auto& prior=*this;
    if (prior.skeletonDigest()!=next.skeletonDigest() ||
        prior.rig().morphs().targetOrder!=next.rig().morphs().targetOrder ||
        !std::ranges::equal(prior.sources(),next.sources()) ||
        !std::ranges::equal(prior.nodeTracks(),next.nodeTracks()) ||
        prior.rig().clips().size()!=next.rig().clips().size())
        throw std::invalid_argument("Live artwork reload needs the same skeleton and clip set. Reopen to change animation.");
    for (uint32_t i=0;i<prior.rig().clips().size();++i)
        if (prior.clipDigest(i)!=next.clipDigest(i) || prior.rig().clips()[i].name!=next.rig().clips()[i].name)
            throw std::invalid_argument("Animation clips changed. Reopen the project to accept new gameplay motion.");
    if (!std::ranges::equal(prior.parts(),next.parts(),[](const auto& a,const auto& b) {
        return a.mesh==b.mesh && a.parent==b.parent && a.node==b.node && a.rigNode==b.rigNode;
    })) throw std::invalid_argument("The replacement skin must keep the original mesh and node bindings.");
}

CharacterPtr Character::withAddition(LibraryPtr next) const {
    require(next && !next->stats().packed && next->files().size()>assets->files().size() &&
            next->meshes().size()>=assets->meshes().size(),
            "Choose an appended character library");
    for (const auto& part:parts()) {
        const auto* after=next->mesh(part.mesh);
        require(after && after->data==assets->mesh(part.mesh)->data,"Model addition changed animated geometry");
    }
    const auto& motion=next->motion();
    require(motion && motion->nodeTracks().size()>=nodeTracks().size() &&
            std::ranges::equal(nodeTracks(),motion->nodeTracks().first(nodeTracks().size())) &&
            motion->parts().size()>=parts().size() &&
            std::ranges::equal(parts(),motion->parts().first(parts().size())),
            "Model addition changed animated bindings");
    return fromLibrary(std::move(next));
}

CharacterPtr Character::convert(const fs::path& input,CharacterOptions options,
        std::stop_token stop,const fs::path& stage) {
    checkStop(stop);
    validateOptions(options.textureSize,options.chartDensity);
    const auto path=fs::absolute(input);
    const auto filename=pathToUtf8(path.filename());
    Loader loader(options.workers,options.motionLimitBytes);
    Builder builder(stop,loader);
    builder.sources.emplace_back(); // Reserve stable source index zero for Game.library.json.
    Files files(builder,path.parent_path(),stage);
    Recipe recipe{options.textureSize,options.chartDensity,options.approximate};
    const auto name=stage.empty() ? filename : "Source/"+filename;
    std::unique_ptr<scene::Document> scenery;
    if (options.withScenery) scenery=std::make_unique<scene::Document>();
    bool actorInstances=false;
    auto catalog=[&] {
        Gltf gltf(files,name);
        SourceSelection selection;
        selection.scene=options.scene;
        const auto active=sceneNodes(gltf,selection);
        SkinDecode skin{remainingMotion(builder)};
        selectParts(gltf,active,options,skin,stop);
        require(!skin.parts.empty() || !skin.tracks.empty(),"No matching animated node in this scene");
        auto& source=recipe.sources.emplace_back(discover(gltf,selection,active,&skin,options.withScenery));
        // A stand-alone cook identifies the resolved placement. An editable
        // project additionally retains how to select it.
        if (!stage.empty()) source.selectionScene=options.scene;
        source.actor=Source::Actor{stage.empty() ? std::nullopt : options.node,
                                   uint32_t(skin.parts.size()),options.withScenery};
        skin.allocateTracks(source);
        auto resources=configure(builder,recipe);
        auto rig=decodeMotion(gltf,source,skin,active,stop);
        const auto& data=gltf.data();
        bool cameras=false;
        if (options.withScenery && data.cameras_count)
            for (size_t i=0;i<active.size();++i)
                if (active[i] && data.nodes[i].camera) { cameras=true; break; }
        actorInstances=cameras || !skin.components.empty() || std::ranges::any_of(skin.parts,[&](const auto& part) {
            return gltf.data().nodes[part.binding.node].has_mesh_gpu_instancing;
        });
        if (actorInstances && !scenery) scenery=std::make_unique<scene::Document>();
        compile(builder,gltf,source,scenery.get(),active,&skin,cameras,&rig);
        if (scenery) {
            require(scenery->lastId<scene::Document::maxObjects-(actorInstances ? 0 : skin.parts.size()),
                    "No room for the character and camera");
            (void)scenery->compile();
        }
        appendMotion(builder,std::move(skin),std::move(rig));
        gltf.recordDependencies(source);
        const auto encoded=recipe.encode();
        builder.sources[0]={"Game.library.json",encoded.size(),Digest::compute(encoded)};
        if (!stage.empty()) platform::writeNew(stage/"Game.library.json",encoded);
        return resources;
    }();
    builder.stats.bytesRead=files.bytesRead();
    builder.stats.hashOnlyBytes=files.hashOnlyBytes();
    auto library=builder.finish(std::move(catalog));
    files.verify(library->files());
    checkStop(stop);
    if (actorInstances && (!builder.openCameraSlots.empty() ||
        std::ranges::none_of(scenery->objects,[](const auto& entry){ return entry.camera.has_value(); })))
        frameScene(*scenery,*library,builder.openCameraSlots,stop);
    const auto& motion=*library->motion();
    return CharacterPtr(new Character(std::move(library),motion,std::move(scenery)));
}

} // namespace cosmic::content
