#include "CharacterView.hpp"
#include "ModelUpload.hpp"

#include <algorithm>
#include <stdexcept>

namespace cosmic::content {
namespace {
void checkCancel(std::stop_token stop) {
    if (stop.stop_requested()) throw std::runtime_error("Character upload cancelled");
}

// A section rarely references the entire skeleton. Pack its used joints
// once so per-frame transforms and GPU traffic scale with active joints.
std::shared_ptr<const DeformationLayout> build(const cosmic::Geometry& geometry,
        std::span<const MeshPrimitive> parts, const Character& character, std::vector<uint32_t>& remap,
        const MeshAsset& firstMesh,uint32_t firstVertex,std::stop_token stop) {
    const auto offset=firstMesh.firstPrimitive;
    const auto perActor=firstMesh.primitiveCount;
    const auto animated=parts.size()-offset;
    std::vector<uint32_t> local(character.rig().joints().size(),UINT32_MAX);
    std::vector<uint32_t> selected;
    std::vector<SkinWeights> packed;
    std::vector<SkinBinding> bindings;
    packed.reserve(character.influences().size());
    bindings.reserve(animated);
    selected.reserve(animated);
    for (uint32_t id=offset;id<offset+perActor;++id) {
        checkCancel(stop);
        const auto range=parts[id].range;
        const auto [low,high]=std::ranges::minmax(geometry.indices.subspan(range.firstIndex,range.indexCount));
        if (low<firstVertex || high-firstVertex>=character.influences().size() ||
            high-low+1>character.influences().size()-packed.size())
            throw std::invalid_argument("Invalid or overlapping character vertex ranges");
        const auto first=uint32_t(packed.size());
        const auto base=uint32_t(remap.size());
        for (const auto& source : character.influences().subspan(low-firstVertex,high-low+1)) {
            if (!(packed.size()&65535)) checkCancel(stop);
            glm::uvec4 indices(0);
            for (unsigned j=0;j<4;++j) {
                if (source.weights[j]==0) continue;
                auto& slot=local[source.joints[j]];
                if (slot==UINT32_MAX) {
                    if (remap.size()>=1'048'576) throw std::length_error("Excessive section joint count");
                    slot=uint32_t(remap.size())-base;
                    remap.push_back(source.joints[j]);
                }
                indices[j]=slot;
            }
            packed.push_back(SkinWeights::blend(indices,source.weights));
        }
        for (size_t j=base;j<remap.size();++j) local[remap[j]]=UINT32_MAX;
        selected.push_back(id);
        bindings.push_back({id,uint32_t(remap.size())-base,std::span(packed).subspan(first)});
    }
    if (remap.size()*(animated/perActor)>1'048'576)
        throw std::length_error("Excessive character joint count");
    // All copies use identical weights. Borrow from the first mesh while
    // constructing the layout. Each copied primitive has private output.
    for (uint32_t id=offset+perActor;id<parts.size();++id) {
        auto next=bindings[(id-offset)%perActor];
        next.primitive=id;
        selected.push_back(id);
        bindings.push_back(next);
    }
    return std::make_shared<const DeformationLayout>(geometry.vertices,geometry.indices,parts,selected,bindings);
}
} // namespace

CharacterBudget CharacterView::required(const Character& actor,uint32_t slots) {
    if (!slots || slots>4096) throw std::invalid_argument("Expected between one and 4096 animation slots");
    const auto& library=*actor.library();
    const auto& mesh=library.meshes().front();
    const auto& data=*mesh.data;
    uint64_t vertices=data.vertices.size()*slots,indices=data.indices.size()*slots;
    uint64_t sections=data.sections.size()*slots;
    for (const auto& item:library.meshes().subspan(1)) {
        if (!item.storage.slot) throw std::invalid_argument("Rigid geometry shares the skin vertex stream");
        if (&item!=&library.meshes()[item.storage.owner]) continue;
        vertices+=item.data->vertices.size();
        indices+=item.data->indices.size();
        sections+=item.data->sections.size();
    }
    if (vertices>UINT32_MAX || indices>UINT32_MAX || data.sections.empty() || sections>1'048'576)
        throw std::length_error("Character batch exceeds geometry limits");
    // Textures and rigid meshes are shared. Each independent mesh slot
    // includes its relocated bind-space charts in cookedBytes().
    return {library.stats().payloadBytes+mesh.cookedBytes()*(slots-1),actor.rig().poseBytes()*slots};
}

CharacterView::CharacterView(const Character& actor, std::stop_token cancel)
    : CharacterView(actor,1,{UINT64_MAX,UINT64_MAX},cancel) {}

CharacterView::CharacterView(const Character& actor,uint32_t count,CharacterBudget limits,std::stop_token cancel) {
    checkCancel(cancel);
    const auto charge=required(actor,count);
    if (charge.uploadBytes>limits.uploadBytes) throw std::length_error("Character upload budget exceeded");
    if (charge.solverBytes>limits.solverBytes) throw std::length_error("Animation solver budget exceeded");
    const auto& library=*actor.library();
    const auto& shape=*library.meshes().front().data;
    // Place the rigid streams first. The contiguous dynamic tail keeps
    // immutable vertices out of the deformation buffers and BLAS updates.
    std::vector<standard::MeshSource> geometry;
    geometry.reserve(library.stats().geometryStreams-1+count);
    uint32_t firstVertex{};
    for (const auto& item:library.meshes().subspan(1)) {
        checkCancel(cancel);
        if (item.storage.slot<=geometry.size()) continue;
        if (item.storage.slot!=geometry.size()+1) throw std::logic_error("Invalid rigid mesh slots");
        const auto& data=*item.data;
        geometry.push_back({data.vertices,data.indices,data.sections,item.charts.get()});
        firstVertex+=uint32_t(data.vertices.size());
    }
    firstActor=uint32_t(geometry.size());
    geometry.insert(geometry.end(),count,{shape.vertices,shape.indices,shape.sections,
                                          library.meshes().front().charts.get()});
    std::vector<standard::TextureLayer> layers;
    std::vector<SceneMaterial> table;
    layers.reserve(library.stats().pixelStreams);
    table.reserve(library.materials().size());
    ModelUpload::appendMaterials(library.materials(),library.textureSize(),layers,table);
    model=std::make_unique<standard::Model>(geometry,layers,table,library.chartDensity(),cancel);
    const auto source=model->geometry();
    std::vector<MeshAsset> meshes;
    meshes.reserve(geometry.size());
    for (uint32_t i=0;i<geometry.size();++i) meshes.push_back(model->mesh(i));
    const auto partCount=meshes.back().firstPrimitive+meshes.back().primitiveCount;
    std::vector<MeshPrimitive> parts;
    parts.reserve(partCount);
    for (uint32_t i=0;i<partCount;++i) parts.push_back(model->primitive(i));
    layout=build(source,parts,actor,remap,meshes[firstActor],firstVertex,cancel);
    scene=std::make_unique<RenderScene>(std::move(meshes),std::move(parts),std::move(table),layout,source.library);
    ModelUpload::attachLights(*scene,library.meshes(),library.materials(),count);
    const auto list=actor.library()->materials();
    for (const auto id:actor.library()->meshes().front().materials) {
        const auto pos=std::ranges::lower_bound(list,id,{},&Material::id);
        if (pos==list.end() || pos->id!=id) throw std::invalid_argument("Missing character material");
        materials.push_back(uint32_t(pos-list.begin()));
    }
    transforms.resize(layout->jointCount());
    edits.reserve(layout->sections().size());
    actors.reserve(count);
    for (uint32_t i=0;i<count;++i) {
        checkCancel(cancel);
        actors.push_back({std::make_unique<animation::Pose>(actor.rig()),{},0});
    }
    if (count==1) sample({});
    else sampleAll(std::vector<CharacterPose>(count));
}

cosmic::Geometry CharacterView::geometry(const Environment* sky) const & {
    if (!model) throw std::logic_error("Character upload already released");
    auto result=model->geometry(sky);
    result.deformation=layout;
    return result;
}

InstanceHandle CharacterView::add(const glm::mat4& world,uint32_t slot) {
    if (slot>=slots()) throw std::out_of_range("Unknown character slot");
    return scene->add(firstActor+slot,world,materials);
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
        if (actor.published==actor.motion->revision() && request.mix==previous.mix &&
            same(request.first,previous.first) && same(request.second,previous.second)) return;
        actor.motion->sample(request.first,request.second,request.mix);
    };
    if (workers && actors.size()>=8) workers->run(actors.size(),solve);
    else for (size_t i=0;i<actors.size();++i) solve(i);
    edits.clear();
    const auto sections=layout->sections();
    const auto count=sections.size()/actors.size();
    for (size_t i=0;i<actors.size();++i) {
        const auto& actor=actors[i];
        if (before==presented && actor.motion->revision()==actor.published) continue;
        const auto matrices=actor.motion->palette();
        for (size_t j=0;j<remap.size();++j)
            transforms[i*remap.size()+j]=SkinTransform(matrices[remap[j]]);
        for (const auto& part:sections.subspan(i*count,count)) {
            const auto& skin=part.skin;
            edits.push_back({part.primitive,PoseUpdate::Joints(transforms).subspan(skin.firstJoint,skin.jointCount)});
        }
    }
    if (!edits.empty()) scene->setPose(edits,storage,workers);
    presented=scene->deformationRevision();
    for (size_t i=0;i<actors.size();++i) {
        actors[i].published=actors[i].motion->revision();
        actors[i].previous=poses[i];
    }
    return before!=presented;
}

} // namespace cosmic::content
