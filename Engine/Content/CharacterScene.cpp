#include "CharacterScene.hpp"
#include "Attachment.h"
#include "LevelAssets.hpp"

#include <algorithm>
#include <stdexcept>

namespace cosmic::content {
namespace {

// Resolve the category first. The same take can change type, shape and
// beam width on one tick. Inactive settings must not leak into other types.
void sampleLightKind(scene::Publication::Properties& values,const animation::Parameter& binding,
                     const animation::ParameterValue& channel) {
    using Type=animation::LampType;
    if (channel.influence==0) return;
    auto& emission=values.emission;
    auto& shape=emission.shape;
    const bool area=shape==LightShape::Rectangle || shape==LightShape::Sphere;
    const bool spot=emission.cone || values.outer>0;
    const auto rest=values.directional ? Type::Directional : spot ? Type::Spot :
                    area ? Type::Area : shape==LightShape::Volume ? Type::Volume : Type::Point;
    const auto value=channel.apply(float(rest));
    const auto type=value>=0 && value<float(Type::Volume)+1 ? Type(uint32_t(value)) : Type::Point;
    values.directional=type==Type::Directional;
    emission.cone=type==Type::Spot;
    if (!emission.cone) values.inner=values.outer=0;
    else if (!spot) {
        values.inner=binding.reference.y;
        values.outer=binding.reference.z;
    }
    const bool extended=type==Type::Area || type==Type::Volume;
    if (extended!=(shape!=LightShape::Punctual)) values.radius=extended ? .5f : 0.f;
    if (type==Type::Area) {
        if (!area) shape=binding.reference.w==1 ? LightShape::Sphere : LightShape::Rectangle;
    } else shape=type==Type::Volume ? LightShape::Volume : LightShape::Punctual;
}

// Sample in source units before converting to the renderer's combined
// intensity and camera gate. Absent channels use the edited scene rest
// value, including on an interrupted crossfade back to the rest pose.
scene::Publication::Properties sampleProperties(const scene::Publication::Mount& link,
                                                const animation::Pose& pose,uint32_t node) {
    using Target=animation::TargetProperty;
    auto values=link.rest;
    values.nodeFlags=pose.nodeFlags(node);
    const auto& rig=pose.rig();
    const auto bindings=rig.parameters(node);
    if (bindings.empty()) return values;
    auto offset=size_t(bindings.data()-rig.parameters().data());
    if (link.light!=UINT32_MAX) {
        const auto kind=std::ranges::find(bindings,Target::LightKind,&animation::Parameter::target);
        if (kind!=bindings.end()) sampleLightKind(values,*kind,pose.parameter(offset+size_t(kind-bindings.begin())));
    }
    auto& gate=values.projection;
    auto& emission=values.emission;
    auto& falloff=emission.falloff;
    auto& controls=emission.controls;
    // FBX evaluates integer switches by truncating the animated value.
    const auto flag=[](float v) { return std::abs(v)>=1; };
    float height=gate.orthographicHeight*.5f,width=height*gate.aspectRatio;
    bool magnitudes=false;
    glm::vec3 color{};
    float power{};
    bool colored=false;
    for (const auto& binding:bindings) {
        const auto channel=pose.parameter(offset++);
        if (channel.influence==0) continue;
        if (binding.camera() && !link.camera) continue;
        if (binding.light() && link.light==UINT32_MAX) continue;
        if (!colored && (binding.target==Target::LightColor || binding.target==Target::LightIntensity)) {
            power=binding.reference.w;
            color=glm::vec3(binding.reference);
            if (values.intensity!=color*power) {
                if (power==0)
                    power=std::max({values.intensity.x,values.intensity.y,values.intensity.z});
                if (power>0) color=values.intensity/power;
            }
            colored=true;
        }
        switch (binding.target) {
        case Target::PerspectiveAspect: gate.aspectRatio=channel.apply(gate.aspectRatio); break;
        case Target::VerticalFov: values.verticalFovRadians=channel.apply(values.verticalFovRadians); break;
        case Target::PerspectiveNear:
        case Target::OrthographicNear: gate.nearClip=channel.apply(gate.nearClip); break;
        case Target::PerspectiveFar:
        case Target::OrthographicFar: gate.farClip=channel.apply(gate.farClip); break;
        case Target::OrthographicX: width=std::abs(channel.apply(width)); magnitudes=true; break;
        case Target::OrthographicY: height=std::abs(channel.apply(height)); magnitudes=true; break;
        case Target::LightColor: color=channel.apply(color); break;
        case Target::LightIntensity: power=channel.apply(power); break;
        case Target::LightRange: values.range=channel.apply(values.range); break;
        case Target::ProfileInner:
            if (!emission.cone) break;
            [[fallthrough]];
        case Target::SpotInner: values.inner=channel.apply(values.inner); break;
        case Target::ProfileOuter:
            if (!emission.cone) break;
            [[fallthrough]];
        case Target::SpotOuter: values.outer=channel.apply(values.outer); break;
        case Target::FogIntensity: controls.fogIntensity=channel.apply(controls.fogIntensity); break;
        case Target::Volumetric: controls.volumetric=flag(channel.apply(float(controls.volumetric))); break;
        case Target::GroundProjection:
            controls.groundProjection=flag(channel.apply(float(controls.groundProjection)));
            break;
        case Target::FrontFacingVolumetric:
            controls.frontFacingVolumetric=flag(channel.apply(float(controls.frontFacingVolumetric)));
            break;
        case Target::BarnDoors: controls.barnDoors=flag(channel.apply(float(controls.barnDoors))); break;
        case Target::LeftDoor:
        case Target::RightDoor:
        case Target::TopDoor:
        case Target::BottomDoor: {
            auto& angle=controls.doorAngles[uint32_t(binding.target)-uint32_t(Target::LeftDoor)];
            angle=channel.apply(angle);
            break;
        }
        case Target::ShadowColor: {
            auto& rgb=controls.shadowColor;
            const auto v=channel.apply(glm::vec3(rgb[0],rgb[1],rgb[2]));
            rgb={v.x,v.y,v.z};
            break;
        }
        case Target::CastLight: emission.enabled=flag(channel.apply(float(emission.enabled))); break;
        case Target::CastShadows: emission.shadows=flag(channel.apply(float(emission.shadows))); break;
        case Target::NearEnabled: falloff.nearEnabled=flag(channel.apply(float(falloff.nearEnabled))); break;
        case Target::FarEnabled: falloff.farEnabled=flag(channel.apply(float(falloff.farEnabled))); break;
        case Target::DecayStart: falloff.decayStart=channel.apply(falloff.decayStart); break;
        case Target::NearStart: falloff.nearStart=channel.apply(falloff.nearStart); break;
        case Target::NearEnd: falloff.nearEnd=channel.apply(falloff.nearEnd); break;
        case Target::FarStart: falloff.farStart=channel.apply(falloff.farStart); break;
        case Target::FarEnd: falloff.farEnd=channel.apply(falloff.farEnd); break;
        case Target::LightDecayMode: {
            // Profile curves preserve the source exponent, including between keys.
            const float rest=emission.decay==LightDecay::Constant ? 0.f : emission.decay==LightDecay::Linear ? 1.f :
                             emission.decay==LightDecay::Quadratic ? 2.f : 3.f;
            const float powerIndex=channel.apply(rest);
            emission.decay=powerIndex>=3 && powerIndex<4 ? LightDecay::Cubic :
                           powerIndex>=2 && powerIndex<3 ? LightDecay::Quadratic :
                           powerIndex>=1 && powerIndex<2 ? LightDecay::Linear : LightDecay::Constant;
            break;
        }
        case Target::AreaLightShape: {
            if (emission.shape!=LightShape::Sphere && emission.shape!=LightShape::Rectangle) break;
            const float shape=channel.apply(emission.shape==LightShape::Sphere ? 1.f : 0.f);
            emission.shape=shape>=1 && shape<2 ? LightShape::Sphere : LightShape::Rectangle;
            break;
        }
        default: break; // Mesh or matrix animation on the same node.
        }
    }
    if (magnitudes) {
        gate.orthographicHeight=2*height;
        gate.aspectRatio=width/height;
    }
    if (colored) values.intensity=color*power;
    return values;
}

} // namespace

uint32_t CharacterScene::requiredSlots(const scene::Document& scene,std::span<const scene::AssetId> controllers,
                                       std::span<const CharacterPart> parts,std::span<const CharacterTrack> nodes) {
    return Character::requiredSlots(scene,controllers,0,nullptr,parts,nullptr,0,nullptr,nodes);
}

CharacterScene::CharacterScene(const Character& source,uint32_t reserve,CharacterBudget limits,std::stop_token cancel,
                               MotionView::Slots plan) {
    const auto& library=*source.library();
    view=std::make_unique<CharacterView>(source,reserve,limits,cancel,plan);
    bindMotion(source,library.meshes(),library.materials());
}

CharacterScene::CharacterScene(const Character& source,const SceneAssets& selection,uint32_t reserve,
                               CharacterBudget limits,std::stop_token cancel,MotionView::Slots plan) {
    view=std::make_unique<CharacterView>(source,selection,reserve,limits,cancel,plan);
    bindMotion(source,selection.meshes(),selection.materials());
}

CharacterScene::CharacterScene(const CharacterMotion& motion,const LevelAssets& selection,uint32_t reserve,
                               CharacterBudget limits,std::stop_token cancel,MotionView::Slots plan) {
    view=std::make_unique<CharacterView>(motion,selection,reserve,limits,cancel,plan);
    bindMotion(motion,selection.meshes(),selection.materials());
}

void CharacterScene::bindMotion(const CharacterMotion& motion,std::span<const Mesh> shapes,
                                std::span<const Material> surfaces) {
    bindSlots(shapes,surfaces);
    // A scene may retain a detached lamp without selecting
    // geometry for its original parent. Keep just the source-node map.
    if (view->bindings().size()!=motion.parts().size())
        allParts.assign(motion.parts().begin(),motion.parts().end());
    tracks.assign(motion.nodeTracks().begin(),motion.nodeTracks().end());
    for (const auto& range:motion.sources()) sourceStarts.push_back(range.firstNode);
}

void CharacterScene::bindSlots(std::span<const Mesh> shapes,std::span<const Material> surfaces) {
    meshes.reserve(shapes.size());
    meshSlots.reserve(shapes.size());
    // Publication needs the first owner of each physical slot in upload
    // order. Dynamic shapes follow all static streams, including aliases.
    const auto offsets=view->meshSlots();
    const auto bindings=view->bindings();
    const auto active=[&](scene::AssetId id) {
        return std::ranges::binary_search(bindings,id,{},&CharacterPart::mesh);
    };
    for (bool animated : {false,true}) {
        for (size_t i=0;i<shapes.size();++i) if (active(shapes[i].id)==animated) {
            meshes.push_back(shapes[i].id);
            meshSlots.push_back(offsets[i]);
        }
    }
    for (const auto& item:surfaces) materials.push_back(item.id);
    requests.resize(slots());
    if (view->rig().hasNodeFlags()) {
        // Slot zero still holds the authored rest pose. A controller can
        // occupy it later, so do not read it again when detaching a lamp.
        const auto& rest=view->pose(0);
        restStates.reserve(view->rig().nodes().size());
        for (size_t i=0;i<view->rig().nodes().size();++i) restStates.push_back(rest.nodeFlags(i));
    }
}

CharacterScene::CharacterScene(const Character& source,const scene::Session& initial,
                               std::span<const scene::AssetId> scripts,uint32_t reserve,
                               CharacterBudget limits,std::stop_token cancel,MotionView::Slots plan)
    : CharacterScene(source,[&] {
        const auto minimum=Character::requiredSlots(initial.document(),scripts,0,nullptr,source.parts(),
                                                    nullptr,0,&initial.world(),source.nodeTracks());
        if (!reserve) return minimum;
        if (reserve<minimum) throw std::length_error("Not enough slots for the characters in this scene");
        return reserve;
    }(),limits,cancel,plan.empty() ? MotionView::Slots(scene::planMotion(initial.document())) : plan) {
    publishWithControllers(initial,scripts);
}

const scene::Publication& CharacterScene::bindings() const {
    if (!publication) throw std::logic_error("Publish character bindings before reading them");
    return *publication;
}

ExtractionStats CharacterScene::publish(const scene::Session& scene,WorkBatch* workers) {
    return publishWithControllers(scene,types,workers,audition);
}

uint32_t CharacterScene::previewSlots(const scene::Document& scene,scene::ObjectId actor,
                                      std::span<const CharacterPart> parts,std::span<const CharacterTrack> nodes) {
    if (!actor) throw std::invalid_argument("Choose a skinned character to audition a clip");
    return Character::requiredSlots(scene,{},0,nullptr,parts,nullptr,actor,nullptr,nodes);
}

ExtractionStats CharacterScene::publishWithControllers(const scene::Session& scene,
        std::span<const scene::AssetId> scripts,WorkBatch* workers,scene::ObjectId previewObject) {
    const auto nextGeneration=scene.world().generation();
    const auto nextComponents=scene.componentRevision();
    const auto nextHierarchy=scene.world().hierarchyRevision();
    const bool same=types.data()==scripts.data() && types.size()==scripts.size();
    if (publication && nextGeneration==generation && nextHierarchy==hierarchy &&
        nextComponents==components && audition==previewObject &&
        (same || std::ranges::equal(types,scripts))) {
        const auto stats=publication->publish(scene,target(),workers);
        view->sampleMotion(scene,*publication,workers);
        return stats;
    }

    std::vector<Character::Controller> next;
    std::vector<Character::Placement> placements;
    // A selected subset with no skins must still distinguish static
    // meshes from legacy single-mesh animation bindings.
    const auto sourceParts=allParts.empty() ? view->bindings() : std::span<const CharacterPart>(allParts);
    const auto used=Character::requiredSlots(scene.document(),scripts,slots(),&next,sourceParts,
                                              &placements,previewObject,&scene.world(),tracks);
    std::vector<scene::AssetId> nextTypes;
    if (!same) nextTypes.assign(scripts.begin(),scripts.end());
    const auto offset=used-uint32_t(next.size());
    const bool switches=view->rig().hasNodeFlags();
    std::vector<NodePlacement> stateNodes;
    std::vector<uint8_t> stateValues;
    std::vector<scene::Publication::MeshOverride> overrides;
    if (switches) {
        stateNodes.reserve(placements.size());
        stateValues.reserve(placements.size());
    }
    overrides.reserve(placements.size());
    for (const auto& row:placements) {
        if (row.track || (!row.slot && !switches && view->posedMaterials().empty())) continue;
        const auto active=std::span(meshes).last(view->bindings().size());
        const auto found=std::ranges::lower_bound(active,row.mesh);
        if (found==active.end() || *found!=row.mesh) throw std::invalid_argument("Missing selected character mesh");
        if (switches) {
            const auto part=view->bindings()[size_t(found-active.begin())];
            if (part.mesh!=row.mesh) throw std::invalid_argument("Invalid actor geometry order");
            stateNodes.push_back({row.slot,part.rigNode});
            stateValues.push_back(view->pose(row.slot).nodeFlags(part.rigNode));
        }
        const auto base=meshSlots[meshes.size()-size_t(active.end()-found)];
        overrides.push_back({row.object,row.mesh,base+row.slot*uint32_t(view->bindings().size()),row.slot});
    }
    auto binding=std::make_unique<scene::Publication>(meshes,materials,meshSlots,overrides,view->motionSlots(),
                                                      view->posedMaterials());
    const auto stats=binding->publish(scene,target(),workers);
    view->sampleMotion(scene,*binding,workers);
    // Each copy references the pose of its nearest controller. Keep
    // geometry, morph samples and the common joint palette shared.
    const auto nodes=binding->instanceNodes();
    std::vector<NodePlacement> instances;
    std::vector<glm::mat4> transforms;
    const auto mounts=binding->mounts();
    std::vector<scene::Publication::Properties> nextSettings;
    nextSettings.reserve(mounts.size());
    instances.reserve(nodes.size()+mounts.size());
    transforms.reserve(nodes.size()+mounts.size());
    for (auto object:nodes) {
        const auto placement=std::ranges::lower_bound(placements,object,{},&Character::Placement::object);
        if (placement==placements.end() || placement->object!=object)
            throw std::invalid_argument("Missing mesh for an animated instance");
        const auto parts=view->bindings();
        const auto part=std::ranges::lower_bound(parts,placement->mesh,{},&CharacterPart::mesh);
        if (part==parts.end() || part->mesh!=placement->mesh)
            throw std::invalid_argument("Missing animated instance pose");
        instances.push_back({placement->slot,part->rigNode});
        transforms.push_back(view->nodeTransform(placement->slot,part->rigNode));
    }
    for (const auto& link:mounts) {
        const auto node=detail::attachmentNode(*link.binding,view->rig(),sourceParts,tracks,sourceStarts);
        const auto placement=std::ranges::lower_bound(placements,link.owner,{},&Character::Placement::object);
        const bool track=link.binding->kind==scene::ActorNode::Kind::Track;
        if (placement==placements.end() || placement->object!=link.owner ||
            placement->mesh!=link.binding->asset || placement->track!=track) {
            // Moving a lamp away from its controller leaves its authored
            // rest placement intact. Never adopt an unrelated skeleton.
            instances.push_back({UINT32_MAX,0});
            transforms.push_back(link.binding->rest);
            nextSettings.push_back(link.rest);
            if (!restStates.empty()) nextSettings.back().nodeFlags=restStates[node];
            continue;
        }

        instances.push_back({placement->slot,uint32_t(node)});
        transforms.push_back(view->nodeTransform(placement->slot,uint32_t(node)));
        nextSettings.push_back(sampleProperties(link,view->pose(placement->slot),uint32_t(node)));
    }
    binding->sampleInstances(target(),transforms,nextSettings,stateValues);
    flagged=std::move(stateNodes);
    states=std::move(stateValues);
    settings=std::move(nextSettings);
    placed=std::move(instances);
    nodeTransforms=std::move(transforms);
    if (!same) types=std::move(nextTypes);
    owners=std::move(next);
    audition=previewObject;
    publication=std::move(binding);
    first=offset;
    generation=nextGeneration;
    hierarchy=nextHierarchy;
    components=nextComponents;
    // A previous level can have more active roles. Reset all unused
    // cursors before sampling the newly bound frame.
    std::ranges::fill(requests,CharacterPose{});
    return stats;
}

bool CharacterScene::sample(std::span<const CharacterFrame> frames,uint32_t hertz,WorkBatch* workers) {
    if (!publication) throw std::logic_error("Publish a scene before sampling its characters");
    if (!hertz || frames.size()!=owners.size()) throw std::invalid_argument("Missing character pose rows");
    auto time=[&](uint32_t clip,uint64_t tick,bool loop) {
        if (clip==animation::none && (tick || loop)) throw std::invalid_argument("Invalid rest cursor");
        return view->rig().atTick(clip,tick,hertz,loop ? animation::Wrap::Loop : animation::Wrap::Clamp);
    };
    for (size_t i=0;i<frames.size();++i) {
        const auto& src=frames[i];
        if (owners[i].object!=src.object || owners[i].script!=src.script)
            throw std::invalid_argument("Incorrect animation owner, script or wrap flags");
        requests[first+i]={time(src.firstClip,src.firstTick,(src.flags&CharacterFrame::firstLoop)!=0),
                           time(src.secondClip,src.secondTick,(src.flags&CharacterFrame::secondLoop)!=0),src.mix,src.layers(view->rig())};
    }
    const bool deformed=view->sampleAll(requests,workers);
    if (placed.empty() && flagged.empty()) return deformed;
    for (size_t i=0;i<flagged.size();++i)
        states[i]=view->pose(flagged[i].controller).nodeFlags(flagged[i].node);
    for (size_t i=0;i<placed.size();++i) if (placed[i].controller!=UINT32_MAX)
        nodeTransforms[i]=view->nodeTransform(placed[i].controller,placed[i].node);
    const auto mounts=publication->mounts();
    const auto ownersAt=std::span(placed).last(mounts.size());
    for (size_t i=0;i<mounts.size();++i) {
        const auto& binding=ownersAt[i];
        if (binding.controller!=UINT32_MAX)
            settings[i]=sampleProperties(mounts[i],view->pose(binding.controller),binding.node);
    }
    return publication->sampleInstances(target(),nodeTransforms,settings,states) || deformed;
}

} // namespace cosmic::content
