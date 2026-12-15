#include "CharacterScene.hpp"

#include <algorithm>
#include <stdexcept>

namespace cosmic::content {

uint32_t CharacterScene::requiredSlots(const scene::Document& scene,std::span<const scene::AssetId> controllers) {
    return Character::requiredSlots(scene,controllers);
}

CharacterScene::CharacterScene(const Character& source,uint32_t reserve,CharacterBudget limits,std::stop_token cancel) {
    const auto& library=*source.library();
    meshes.reserve(library.meshes().size());
    meshSlots.reserve(library.meshes().size());
    for (const auto& item:library.meshes().subspan(1)) {
        meshes.push_back(item.id);
        meshSlots.push_back(item.storage.slot-1);
    }
    meshes.push_back(Character::skinMesh);
    meshSlots.push_back(library.stats().geometryStreams-1);
    for (const auto& item:source.library()->materials()) materials.push_back(item.id);
    view=std::make_unique<CharacterView>(source,reserve,limits,cancel);
    requests.resize(reserve);
}

CharacterScene::CharacterScene(const Character& source,const scene::Session& initial,
                               std::span<const scene::AssetId> scripts,uint32_t reserve,
                               CharacterBudget limits,std::stop_token cancel)
    : CharacterScene(source,[&] {
        const auto minimum=requiredSlots(initial.document(),scripts);
        if (!reserve) return minimum;
        if (reserve<minimum) throw std::length_error("Not enough slots for the characters in this scene");
        return reserve;
    }(),limits,cancel) {
    publishWithControllers(initial,scripts);
}

const scene::Publication& CharacterScene::bindings() const {
    if (!publication) throw std::logic_error("Publish character bindings before reading them");
    return *publication;
}

ExtractionStats CharacterScene::publish(const scene::Session& scene,WorkBatch* workers) {
    return publishWithControllers(scene,types,workers);
}

ExtractionStats CharacterScene::publishWithControllers(const scene::Session& scene,
        std::span<const scene::AssetId> scripts,WorkBatch* workers) {
    const auto nextGeneration=scene.world().generation();
    const auto nextComponents=scene.componentRevision();
    const bool same=types.data()==scripts.data() && types.size()==scripts.size();
    if (publication && nextGeneration==generation && nextComponents==components &&
        (same || std::ranges::equal(types,scripts)))
        return publication->publish(scene,target(),workers);

    std::vector<Character::Controller> next;
    const auto used=Character::requiredSlots(scene.document(),scripts,slots(),&next);
    std::vector<scene::AssetId> nextTypes;
    if (!same) nextTypes.assign(scripts.begin(),scripts.end());
    const auto offset=used-uint32_t(next.size());
    std::vector<scene::Publication::MeshOverride> overrides;
    overrides.reserve(next.size());
    for (uint32_t i=0;i<next.size();++i)
        overrides.push_back({next[i].object,Character::skinMesh,meshSlots.back()+i+offset});
    auto binding=std::make_unique<scene::Publication>(meshes,materials,meshSlots,overrides);
    const auto stats=binding->publish(scene,target(),workers);
    if (!same) types=std::move(nextTypes);
    owners=std::move(next);
    publication=std::move(binding);
    first=offset;
    generation=nextGeneration;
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
        if (owners[i].object!=src.object || owners[i].script!=src.script || src.loops>3)
            throw std::invalid_argument("Incorrect animation owner, script or wrap flags");
        requests[first+i]={time(src.firstClip,src.firstTick,(src.loops&1)!=0),
                           time(src.secondClip,src.secondTick,(src.loops&2)!=0),src.mix};
    }
    return view->sampleAll(requests,workers);
}

} // namespace cosmic::content
