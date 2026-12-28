#include "CharacterView.hpp"
#include "ModelUpload.hpp"
#include "MaterialAnimation.h"
#include "LevelAssets.hpp"

#include <algorithm>
#include <stdexcept>

namespace cosmic::content {
namespace {
void checkCancel(std::stop_token stop) {
    if (stop.stop_requested()) throw std::runtime_error("Character upload cancelled");
}

MorphAttributes sectionAttributes(const auto& source,size_t first,size_t count) {
    const auto stride=source.additionalUV.size()/source.vertices.size();
    MorphAttributes result;
    if (!source.tangents.empty()) result.tangents=std::span(source.tangents).subspan(first,count);
    if (!source.colors.empty()) result.colors=std::span(source.colors).subspan(first,count);
    if (stride) result.additionalUV=std::span(source.additionalUV).subspan(first*stride,count*stride);
    return result;
}

// A rigid animated node can travel through the same vertex path as a
// skeleton. Only a single, unit-weight node transform with identity bind
// has one unambiguous orientation for the entire surface. Instanced nodes
// already apply their transform in the placement instead.
uint32_t rigidJoint(const CharacterMotion& character,const CharacterPart& part) {
    const auto& table=character.influenceTable();
    if (!part.vertices || table.rows[part.firstVertex].weights.x!=1) return animation::none;
    const auto joint=table.rows[part.firstVertex].joints.x;
    const auto& binding=character.rig().joints()[joint];
    if (binding.inverseBind!=glm::mat4(1)) return animation::none;
    if (binding.node!=part.rigNode) {
        // A shared bone with a different inverse bind uses a private
        // identity child of the source node.
        const auto& child=character.rig().nodes()[binding.node];
        if (child.parent!=part.rigNode || child.matrix || child.rest.translation!=glm::vec3(0) ||
            child.rest.rotation!=glm::vec4(0,0,0,1) || child.rest.scale!=glm::vec3(1))
            return animation::none;
    }
    for (uint32_t i=part.firstVertex;i<part.firstVertex+part.vertices;++i) {
        const auto& row=table.rows[i];
        if (row.weights!=glm::vec4(1,0,0,0) || row.joints.x!=joint || table.dualWeight(i) ||
            !table.additional(i).empty() || (!table.ordered.empty() && table.ordered[i].count))
            return animation::none;
    }
    return joint;
}

// A section rarely references the entire skeleton. Pack its used joints
// once so per-frame transforms and GPU traffic scale with active joints.
std::shared_ptr<const DeformationLayout> build(const cosmic::Geometry& geometry,
        std::span<const MeshPrimitive> parts, const CharacterMotion& character, std::vector<uint32_t>& remap,
        std::vector<uint32_t>& rigidJoints,std::span<const MeshAsset> meshes,std::span<const CharacterPart> skins,
        uint32_t firstVertex,std::stop_token stop,std::span<const uint32_t> direct,auto&& bindMorph) {
    if (meshes.empty()) {
        if (direct.empty()) return {};
        return std::make_shared<const DeformationLayout>(geometry.vertices,geometry.indices,parts,direct);
    }
    const auto offset=meshes.front().firstPrimitive;
    const auto perActor=meshes.back().firstPrimitive+meshes.back().primitiveCount-offset;
    const auto end=direct.empty() ? uint32_t(parts.size()) : direct.front();
    const auto animated=end-offset;
    std::vector<uint32_t> local(character.rig().joints().size(),UINT32_MAX);
    std::vector<uint32_t> selected;
    std::vector<SkinWeights> packed;
    std::vector<std::vector<SkinElement>> extended;
    std::vector<SkinBinding> bindings;
    std::vector<MorphBinding> morphs;
    size_t vertices{};
    std::vector<uint8_t> directSkins;
    directSkins.reserve(skins.size());
    for (size_t i=0;i<skins.size();++i) {
        const auto& skin=skins[i];
        rigidJoints.insert(rigidJoints.end(),meshes[i].primitiveCount,rigidJoint(character,skin));
        directSkins.push_back(uint8_t(character.usesPosedVertices(skin.mesh)));
        if (!directSkins.back()) vertices+=skin.vertices;
    }
    packed.reserve(vertices);
    size_t meshIndex{};
    selected.reserve(animated+direct.size());
    for (uint32_t id=offset;id<end;++id) selected.push_back(id);
    for (uint32_t id=offset;id<offset+perActor;++id) {
        checkCancel(stop);
        const auto range=parts[id].range;
        const auto [low,high]=std::ranges::minmax(geometry.indices.subspan(range.firstIndex,range.indexCount));
        while (id>=meshes[meshIndex].firstPrimitive+meshes[meshIndex].primitiveCount)
            firstVertex+=skins[meshIndex++].vertices;
        const auto& skin=skins[meshIndex];
        if (low<firstVertex || high-firstVertex>=skin.vertices)
            throw std::invalid_argument("Invalid character vertex range");
        if (directSkins[meshIndex]) {
            morphs.push_back({id,bindMorph(meshIndex,low-firstVertex,high-low+1)});
            continue;
        }
        if (high-low+1>vertices-packed.size())
            throw std::invalid_argument("Invalid or overlapping character vertex ranges");
        const auto first=uint32_t(packed.size());
        const auto base=uint32_t(remap.size());
        auto mapJoint=[&](uint32_t joint) {
            auto& slot=local[joint];
            if (slot==UINT32_MAX) {
                if (remap.size()>=1'048'576) throw std::length_error("Excessive section joint count");
                slot=uint32_t(remap.size())-base;
                remap.push_back(joint);
            }
            return slot;
        };
        std::vector<SkinElement> elements;
        for (uint32_t i=low;i<=high;++i) {
            if (!(packed.size()&65535)) checkCancel(stop);
            const auto vertex=skin.firstVertex+(i-firstVertex);
            const auto& source=character.influences()[vertex];
            const auto extra=character.influenceTable().additional(vertex);
            glm::uvec4 indices(0);
            for (unsigned j=0;j<4;++j)
                if (source.weights[j]!=0) indices[j]=mapJoint(source.joints[j]);
            const auto dual=character.influenceTable().dualWeight(vertex);
            if (extra.empty() && !dual) packed.push_back(SkinWeights::blend(indices,source.weights));
            else {
                if (elements.size()+4+extra.size()>UINT32_MAX) throw std::length_error("Skin stream too large");
                const auto begin=uint32_t(elements.size());
                for (unsigned j=0;j<4;++j)
                    if (source.weights[j]>0) elements.push_back({indices[j],source.weights[j]});
                for (auto [joint,weight]:extra) elements.push_back({mapJoint(joint),weight});
                packed.push_back(SkinWeights::extended(begin,uint32_t(elements.size()-begin),dual));
            }
        }
        for (size_t j=base;j<remap.size();++j) local[remap[j]]=UINT32_MAX;
        bindings.push_back({id,uint32_t(remap.size())-base,std::span(packed).subspan(first)});
        if (!elements.empty()) bindings.back().elements=extended.emplace_back(std::move(elements));
    }
    if (remap.size()*(animated/perActor)>1'048'576)
        throw std::length_error("Excessive character joint count");
    // Both binding kinds borrow the first slot's immutable inputs. Each
    // copied primitive has a private output, even in a mixed assembly.
    const auto duplicate=[&](auto& list) {
        const auto count=list.size();
        list.reserve(count*(animated/perActor));
        for (uint32_t shift=perActor;shift<animated;shift+=perActor)
            for (size_t i=0;i<count;++i) {
                auto next=list[i];
                next.primitive+=shift;
                list.push_back(next);
            }
    };
    duplicate(bindings);
    duplicate(morphs);
    selected.insert(selected.end(),direct.begin(),direct.end());
    return std::make_shared<const DeformationLayout>(geometry.vertices,geometry.indices,parts,selected,bindings,morphs);
}
} // namespace

CharacterView::MorphFrame::MorphFrame(const content::Geometry& mesh,uint32_t normalGroups)
    // An ordered skin with no morphs updates position, normals and
    // tangents only. Retain the immutable color and UV streams at bind.
    : vertices(mesh.vertices.size()),tangents(mesh.tangents.size()),
      colors(mesh.colors.begin(),mesh.colors.end()),additionalUV(mesh.additionalUV.begin(),mesh.additionalUV.end()),
      normalSums(normalGroups) {}

void CharacterView::MorphFrame::sample(const CharacterMotion& source,const MorphMesh& part,const animation::Pose& pose) {
    if (source.hasMorphs(part.mesh.id))
        source.morph(part.mesh,pose.weights(),{vertices,tangents,colors,additionalUV,normalSums});
    else {
        const auto& original=*part.mesh.data;
        std::ranges::copy(original.vertices,vertices.begin());
        std::ranges::copy(original.tangents,tangents.begin());
    }
    skin(source.influenceTable(),part.firstInfluence,pose,vertices,tangents);
}

void CharacterView::skin(const InfluenceTable& weights,size_t first,const animation::Pose& pose,
                         std::span<Vertex> vertices,std::span<glm::vec4> tangents) {
    if (first>weights.rows.size() || vertices.size()>weights.rows.size()-first ||
        (!tangents.empty() && tangents.size()!=vertices.size()))
        throw std::invalid_argument("Invalid skin vertex range");
    const auto palette=pose.palette();
    for (size_t i=0;i<vertices.size();++i) {
        const auto at=first+i;
        auto& v=vertices[i];
        const auto matrix=weights.transform(at,palette,v.position,pose.jointBases(),pose.jointOrigins());
        if (matrix==glm::mat4(1)) continue;
        // A weighted blend of affine joints may become singular. Use the
        // same normal and tangent rules as the renderer's skin evaluator.
        const auto rows=glm::transpose(matrix);
        SkinTransform frame;
        frame.x=rows[0];
        frame.y=rows[1];
        frame.z=rows[2];
        v.normal=frame.normal(v.normal);
        if (!tangents.empty()) tangents[i]=frame.tangent(tangents[i],v.normal);
    }
}

struct CharacterView::Source {
    std::span<const Mesh> shapes;
    std::span<const Material> layers;
    uint64_t payload;
    uint32_t geometryStreams,pixelStreams,side;
    float density;
    bool requireTarget=true;
    explicit Source(const Library& all)
        : shapes(all.meshes()), layers(all.materials()), payload(all.stats().payloadBytes),
          geometryStreams(all.stats().geometryStreams), pixelStreams(all.stats().pixelStreams),
          side(all.textureSize()), density(all.chartDensity()) {}
    template<class Selection> explicit Source(const Selection& selection)
        : shapes(selection.meshes()), layers(selection.materials()), payload(selection.usage().residentBytes),
          geometryStreams(selection.usage().geometryStreams), pixelStreams(selection.usage().pixelStreams),
          side(selection.textureSize()), density(selection.chartDensity()) {}
    Source(const CharacterMotion& motion,const LevelAssets& selection) : Source(selection) {
        if (motion.indexedPack()!=selection.packDigest()) throw std::invalid_argument("Wrong geometry pack for motion");
    }
    Source(const Character& actor,const SceneAssets& selection) : Source(selection) {
        if (actor.library()!=selection.library()) throw std::invalid_argument("Wrong scene library for motion");
        // The editor can retain a rig while every skin is unplaced, or
        // while only its detached lights and cameras remain in the world.
        requireTarget=false;
    }
};

CharacterBudget CharacterView::required(const Character& actor,uint32_t slots,TexturePolicy textures) {
    return required(actor,Source(*actor.library()),slots,textures);
}

CharacterBudget CharacterView::required(const CharacterMotion& actor,const Source& library,uint32_t slots,TexturePolicy textures) {
    const auto estimate=actor.estimateBinding(library.shapes,library.payload,slots,library.requireTarget);
    const auto motion=MaterialAnimation::requirements(actor.rig(),library.layers,library.pixelStreams);
    const auto savings=ModelUpload::savedBytes(library.layers,library.side,textures,motion);
    return {estimate.uploadBytes-savings,estimate.solverBytes,textures};
}

CharacterView::CharacterView(const Character& actor, std::stop_token cancel)
    : CharacterView(actor,1,{UINT64_MAX,UINT64_MAX},cancel) {}

CharacterView::CharacterView(const Character& actor,uint32_t count,CharacterBudget limits,std::stop_token cancel,
                             MotionView::Slots plan)
    : CharacterView(actor,Source(*actor.library()),count,limits,cancel,plan) {}

CharacterView::CharacterView(const CharacterMotion& actor,const LevelAssets& selection,uint32_t count,
                             CharacterBudget limits,std::stop_token cancel,MotionView::Slots plan)
    : CharacterView(actor,Source(actor,selection),count,limits,cancel,plan) {}

CharacterView::CharacterView(const Character& actor,const SceneAssets& selection,uint32_t count,
                             CharacterBudget limits,std::stop_token cancel,MotionView::Slots plan)
    : CharacterView(actor,Source(actor,selection),count,limits,cancel,plan) {}

CharacterView::CharacterView(const CharacterMotion& actor,const Source& library,uint32_t count,
                             CharacterBudget limits,std::stop_token cancel,MotionView::Slots plan) {
    checkCancel(cancel);
    const auto charge=required(actor,library,count,limits.textures);
    const auto extra=MotionView::uploadBytes(library.shapes,plan);
    if (extra>limits.uploadBytes || charge.uploadBytes>limits.uploadBytes-extra)
        throw std::length_error("Character upload budget exceeded");
    chargedUpload=charge.uploadBytes+extra;
    for (auto id:plan) if (actor.part(id))
        throw std::invalid_argument("Mesh motion must use a separate mesh from a skeleton-controlled skin");
    if (charge.solverBytes>limits.solverBytes) throw std::length_error("Animation solver budget exceeded");
    // Each selected skin retains its own section table and joint binding.
    // Rigid streams (including deduplicated aliases) precede all pose slots.
    std::vector<standard::MeshSource> geometry;
    std::vector<uint32_t> order, animated;
    baseSlots.resize(library.shapes.size());
    uint32_t firstVertex{};
    auto append=[&](uint32_t index) {
        const auto& item=library.shapes[index];
        const auto& data=*item.data;
        order.push_back(index);
        geometry.push_back({data.vertices,data.indices,data.sections,item.charts.get(),data.colors,item.chartDensity,
                            data.tangents,data.additionalUV,data.topologies});
    };
    for (uint32_t i=0;i<library.shapes.size();++i) {
        checkCancel(cancel);
        const auto& item=library.shapes[i];
        if (const auto* binding=actor.part(item.id)) {
            selected.push_back(*binding);
            animated.push_back(i);
        } else if (item.storage.owner!=i) {
            baseSlots[i]=baseSlots.at(item.storage.owner);
        } else {
            baseSlots[i]=uint32_t(geometry.size());
            append(i);
            firstVertex+=uint32_t(item.data->vertices.size());
        }
    }
    firstActor=uint32_t(geometry.size());
    geometry.reserve(firstActor+animated.size()*count);
    order.reserve(geometry.capacity());
    for (uint32_t slot=0;slot<count;++slot) {
        checkCancel(cancel);
        for (auto index:animated) {
            if (!slot) baseSlots[index]=uint32_t(geometry.size());
            append(index);
        }
    }
    movement=MotionView::append(library.shapes,plan,geometry,order,cancel);
    {
        std::vector<standard::TextureLayer> layers;
        std::vector<SceneMaterial> table;
        layers.reserve(library.pixelStreams);
        table.reserve(library.layers.size());
        ModelUpload::appendMaterials(library.layers,library.side,layers,table);
        const auto animatedMaps=MaterialAnimation::requirements(actor.rig(),library.layers,library.pixelStreams);
        if (!animatedMaps.empty())
            artwork=std::make_shared<MaterialAnimation>(actor.rig(),library.layers,count,table);
        if (geometry.empty() && layers.empty()) model=std::make_unique<standard::Model>(standard::Model::BackgroundOnly{});
        else model=std::make_unique<standard::Model>(geometry,layers,table,library.density,cancel,
            ModelUpload::texturePlan(library.layers,library.side,limits.textures,animatedMaps));
    }
    const auto source=model->geometry();
    const auto meshes=model->meshAssets();
    std::vector<uint32_t> direct;
    if (movement) movement->finalize(*model,direct);
    const auto bindMorph=[&](size_t index,uint32_t first,uint32_t vertices) {
        const auto& item=library.shapes[animated[index]];
        if (morphMeshes.empty() || morphMeshes.back().mesh.id!=item.id) {
            // Retain just the shared geometry and its motion. The source
            // character, texture payloads and upload can all be released.
            auto& part=morphMeshes.emplace_back();
            part.mesh=actor.hasMorphs(item.id) ? actor.bindMorph(item) : item;
            part.firstInfluence=selected[index].firstVertex;
        }
        morphSections.push_back({uint32_t(morphMeshes.size()-1),first});
        return sectionAttributes(*item.data,first,vertices);
    };
    layout=build(source,model->sections(),actor,remap,rigidJoints,meshes.subspan(firstActor,selected.size()),selected,
                 firstVertex,cancel,direct,bindMorph);
    if (!morphMeshes.empty()) morphMotion=actor.shareMotion();
    actorSections=layout ? uint32_t(layout->sections().size()-direct.size()) : 0;
    // The model resolves physical coverage, paired transmission and
    // auxiliary texture layers while building the upload. A character
    // needs that same material table, including the animated tail.
    // A projector can retain animated artwork without any mesh in view.
    scene=model->createScene(layout,artwork ? artwork->samples : std::vector<MaterialPose>{});
    ModelUpload::attachLights(*scene,library.shapes,library.layers,order,posedMaterials());
    const auto list=library.layers;
    materials.reserve(animated.size());
    for (auto index:animated) {
        auto& defaults=materials.emplace_back();
        for (const auto id:library.shapes[index].materials) {
            const auto pos=std::ranges::lower_bound(list,id,{},&Material::id);
            // Indexed scenes can omit defaults when every placement
            // overrides them. Only direct SDK placement needs this set.
            if (pos==list.end() || pos->id!=id) { defaults.clear(); break; }
            defaults.push_back(uint32_t(pos-list.begin()));
        }
    }
    if (layout) {
        transforms.resize(layout->jointCount());
        if (std::ranges::any_of(layout->sections(),[](const auto& section){return !section.skin.dual.empty();}))
            jointBases.resize(transforms.size());
        edits.reserve(layout->sections().size());
    }
    actors.reserve(count);
    for (uint32_t i=0;i<count;++i) {
        checkCancel(cancel);
        actors.push_back({std::make_unique<animation::Pose>(actor.rig()),{},0});
        auto& morphs=actors.back().morphs;
        morphs.reserve(morphMeshes.size());
        for (const auto& part:morphMeshes)
            morphs.emplace_back(*part.mesh.data,actor.morphNormalCount(part.mesh.id));
    }
    if (count==1) sample({});
    else sampleAll(std::vector<CharacterPose>(count));
}

void CharacterView::sampleMotion(const scene::Session& source,const scene::Publication& publication,WorkBatch* workers) {
    if (!movement) return;
    const auto before=scene->deformationRevision();
    movement->sample(source,publication,*scene,workers);
    if (presented==before) presented=scene->deformationRevision();
}

cosmic::Geometry CharacterView::geometry(const Environment* sky) const & {
    if (!model) throw std::logic_error("Character upload already released");
    auto result=model->geometry(sky);
    result.deformation=layout;
    return result;
}

std::span<const uint32_t> CharacterView::posedMaterials() const noexcept {
    if (!artwork) return {};
    return artwork->slots;
}

InstanceHandle CharacterView::add(const glm::mat4& world,uint32_t slot) {
    if (selected.empty()) throw std::invalid_argument("No animated geometry in this view");
    return addPart(selected.front().mesh,world,slot);
}

InstanceHandle CharacterView::addPart(scene::AssetId mesh,const glm::mat4& world,uint32_t slot) {
    if (slot>=slots()) throw std::out_of_range("Unknown character slot");
    const auto part=std::ranges::lower_bound(selected,mesh,{},&CharacterPart::mesh);
    if (part==selected.end() || part->mesh!=mesh) throw std::invalid_argument("Unknown character part");
    const auto i=uint32_t(part-selected.begin());
    if (materials[i].empty()) throw std::logic_error("Publish authored materials for an indexed character");
    const auto index=firstActor+slot*uint32_t(selected.size())+i;
    if (!artwork) return scene->add(index,world,materials[i]);
    auto targets=materials[i];
    for (auto& reference:targets) reference=artwork->resolve(reference,slot);
    return scene->add(index,world,targets);
}

bool CharacterView::sample(animation::Time a,animation::Time b,float mix,WorkBatch* workers) {
    const CharacterPose pose{a,b,mix};
    return sampleAll(std::span(&pose,1),workers);
}

bool CharacterView::sampleAll(std::span<const CharacterPose> poses,WorkBatch* workers) {
    if (poses.size()!=actors.size()) throw std::invalid_argument("Expected one pose per character slot");
    const auto before=scene->deformationRevision();
    auto solve=[&](size_t i) {
        auto& actor=actors[i];
        const auto& request=poses[i];
        const auto& previous=actor.previous;
        const auto same=[](animation::Time a,animation::Time b) {
            return a.clip==b.clip && a.seconds==b.seconds && a.wrap==b.wrap;
        };
        // A failed batch may have advanced some private solvers. Verify
        // their revisions before using the last visible request as a hit.
        const bool repeat=!actor.layered && request.layers.empty() && actor.published==actor.motion->revision() &&
                          request.mix==previous.mix && same(request.first,previous.first) && same(request.second,previous.second);
        if (!repeat) actor.motion->sample(request.first,request.second,request.mix,request.layers);
        if (before==presented && actor.motion->revision()==actor.published) return;
        if (artwork) artwork->sample(i,*actor.motion);
        const auto matrices=actor.motion->palette();
        const auto bases=actor.motion->jointBases();
        for (size_t j=0;j<remap.size();++j) {
            transforms[i*remap.size()+j]=SkinTransform(matrices[remap[j]]);
            if (!jointBases.empty()) jointBases[i*remap.size()+j]=bases[remap[j]];
        }
        for (size_t j=0;j<morphMeshes.size();++j)
            actor.morphs[j].sample(*morphMotion,morphMeshes[j],*actor.motion);
    };
    if (workers && (actors.size()>=8 || (!morphMeshes.empty() && actors.size()>1))) workers->run(actors.size(),solve);
    else for (size_t i=0;i<actors.size();++i) solve(i);
    edits.clear();
    const auto sections=layout ? layout->sections().first(actorSections) : decltype(layout->sections()){};
    const auto count=sections.size()/actors.size();
    for (size_t i=0;i<actors.size();++i) {
        const auto& actor=actors[i];
        if (before==presented && actor.motion->revision()==actor.published) continue;
        size_t nextMorph{},section{};
        for (const auto& part:sections.subspan(i*count,count)) {
            const auto joint=rigidJoints[section++];
            const bool reflected=joint!=animation::none &&
                glm::determinant(glm::dmat3(actor.motion->palette()[joint]))<0;
            if (part.morph) {
                const auto [mesh,first]=morphSections[nextMorph++];
                const auto& frame=actor.morphs[mesh];
                edits.push_back({part.primitive,PoseUpdate::Morph{
                    std::span(frame.vertices).subspan(first,part.vertexCount),
                    sectionAttributes(frame,first,part.vertexCount)},reflected});
                continue;
            }
            const auto& skin=part.skin;
            const auto joints=PoseUpdate::Joints(transforms).subspan(skin.firstJoint,skin.jointCount);
            if (skin.dual.empty()) edits.push_back({part.primitive,joints,reflected});
            else edits.push_back({part.primitive,PoseUpdate::OrientedJoints{
                joints,std::span(jointBases).subspan(skin.firstJoint,skin.jointCount)}});
        }
    }
    if (!edits.empty()) scene->setPose(edits,storage,workers);
    const bool materialsChanged=artwork && scene->sampleMaterials(artwork->samples);
    presented=scene->deformationRevision();
    for (size_t i=0;i<actors.size();++i) {
        actors[i].published=actors[i].motion->revision();
        const auto& pose=poses[i];
        actors[i].layered=!pose.layers.empty();
        actors[i].previous={pose.first,pose.second,pose.mix};
    }
    return before!=presented || materialsChanged;
}

} // namespace cosmic::content
