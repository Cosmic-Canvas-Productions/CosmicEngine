#include "Publication.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace cosmic::scene {

std::vector<Publication::Asset> Publication::index(std::span<const AssetId> ids, std::span<const uint32_t> slots) {
    if (ids.size() >= UINT32_MAX) throw std::length_error("Too many scene assets");
    if (!slots.empty() && slots.size() != ids.size()) throw std::invalid_argument("Incomplete asset slot map");
    std::vector<Asset> result;
    result.reserve(ids.size());
    uint32_t next = 0;
    for (uint32_t i = 0; i < ids.size(); ++i) {
        if (!ids[i]) throw std::invalid_argument("Zero asset ID");
        const auto slot = slots.empty() ? i : slots[i];
        if (slot > next) throw std::invalid_argument("Non-contiguous asset slot map");
        if (slot == next) ++next;
        result.push_back({ids[i],slot});
    }
    std::ranges::sort(result,{},&Asset::id);
    if (std::ranges::adjacent_find(result,{},&Asset::id) != result.end())
        throw std::invalid_argument("Duplicate scene asset ID");
    return result;
}

Publication::Publication(std::span<const AssetId> meshIds, std::span<const AssetId> materialIds,
                         std::span<const uint32_t> meshSlots,std::span<const MeshOverride> variants)
    : meshes(index(meshIds,meshSlots)), materials(index(materialIds)) {
    if (variants.empty()) return;
    if (variants.size()>Document::maxObjects) throw std::invalid_argument("Too many mesh overrides");
    instances.assign(variants.begin(),variants.end());
    std::ranges::sort(instances,{},&MeshOverride::object);
    ObjectId previous{};
    for (const auto& item:instances) {
        if (item.object<=previous || item.slot==UINT32_MAX)
            throw std::invalid_argument("Invalid or repeated mesh override");
        (void)resolve(meshes,item.asset);
        previous=item.object;
    }
}

std::unique_ptr<Publication> Publication::bind(Session& session, Revision expected, AssetCatalog catalog,
                                               std::span<const MeshSlot> meshes,
                                               std::span<const std::string_view> materials) {
    auto slots = catalog.bind(meshes,materials);
    auto result = std::make_unique<Publication>(slots.meshes,slots.materials);
    result->library = session.setCatalog(expected,std::move(catalog));
    return result;
}

uint32_t Publication::resolve(const std::vector<Asset>& index, AssetId id) {
    const auto it = std::ranges::lower_bound(index,id,{},&Asset::id);
    if (it == index.end() || it->id != id) throw std::invalid_argument("Missing mesh or material asset");
    return it->slot;
}

Publication::Cache Publication::prepare(const Session& source) const {
    Cache result;
    const auto& objects = source.document().objects;
    const auto& graph = source.world();
    result.generation = graph.generation();
    result.components = source.componentRevision();
    result.slots.resize(graph.size(),UINT32_MAX);
    // Keep instance packets and lights in persistent ID order, even after
    // an undo, a document reordering or a change to the model's slot order.
    size_t bindingCount{};
    std::vector<uint32_t> order;
    for (uint32_t i = 0; i < graph.size(); ++i) {
        const auto& object = objects[i];
        if (object.mesh) {
            order.push_back(i);
            bindingCount += object.mesh->materials.size();
        }
        if (object.light) result.authoredLights.push_back(i);
    }
    auto byId = [&](uint32_t i) { return objects[i].transform.id; };
    std::ranges::sort(order,{},byId);
    std::ranges::sort(result.authoredLights,{},byId);
    result.lights.reserve(result.authoredLights.size());
    result.lightsAt.reserve(result.authoredLights.size());
    result.inputs.reserve(order.size());
    // Each packet borrows a slice. Allocate final storage before binding.
    result.materials.resize(bindingCount);
    size_t cursor{};
    size_t variant{};
    for (auto slot : order) {
        const auto& component = *objects[slot].mesh;
        result.slots[slot] = uint32_t(result.inputs.size());
        const auto start = cursor;
        for (auto id : component.materials) result.materials[cursor++] = resolve(materials,id);
        auto mesh=resolve(meshes,component.asset);
        if (variant<instances.size() && instances[variant].object==byId(slot)) {
            const auto& choice=instances[variant++];
            if (choice.asset!=component.asset) throw std::invalid_argument("Object changed its mesh asset");
            mesh=choice.slot;
        }
        result.inputs.push_back({{byId(slot),0},mesh,graph.matrices()[slot],
                                 {result.materials.data()+start,cursor-start}});
    }
    if (variant!=instances.size()) throw std::invalid_argument("Missing mesh override owner");
    return result;
}

ExtractionStats Publication::publish(const Session& source, RenderScene& destination, WorkBatch* workers) {
    if (library && library.get() != source.catalog())
        throw std::logic_error("Scene publication belongs to a different asset catalog");
    const auto& graph = source.world();
    const bool rebuild = cache.generation != graph.generation() || cache.components != source.componentRevision();
    const auto visibility=source.visibilityRevision();
    const bool current = !rebuild && cache.scene == destination.id() &&
                         cache.rendered == destination.instanceRevision();
    if (current && cache.revision == graph.revision() && cache.visibility==visibility) {
        ExtractionStats same{};
        same.unchanged = uint32_t(cache.inputs.size());
        return same;
    }
    Cache fresh;
    if (rebuild) fresh = prepare(source);
    auto& next = rebuild ? fresh : cache;
    // The packet order is fixed until a component or membership edit.
    // Collect only a small patch. Dense motion uses parallel extraction.
    std::array<uint32_t,256> touched;
    size_t count = 0;
    bool full = !current;
    auto mark = [&](uint32_t packet) {
        if (count < touched.size()) touched[count++] = packet;
        else full = true;
    };
    if (!rebuild && cache.revision != graph.revision()) {
        auto copy = [&](uint32_t slot) {
            const auto packet = next.slots[slot];
            if (packet == UINT32_MAX) return;
            next.inputs[packet].world = graph.matrices()[slot];
            mark(packet);
        };
        // A fast simulation can move a mesh before the final camera
        // tick. Each view catches up independently from its last publish.
        if (!graph.visitAffectedSince(cache.revision,copy))
            for (uint32_t i = 0; i < graph.size(); ++i) copy(i);
    }
    const auto flags=source.visibilityFlags();
    if (next.visibility!=visibility) {
        auto apply=[&](uint32_t slot) {
            const auto packet=next.slots[slot];
            if (packet==UINT32_MAX) return;
            next.inputs[packet].visible=flags[slot]==0;
            mark(packet);
        };
        if (visibility-next.visibility==1) {
            for (auto slot : source.visibilityChanges()) apply(slot);
        } else {
            for (uint32_t slot=0;slot<graph.size();++slot) apply(slot);
        }
    }
    // A camera or light alone can advance the graph. Still update lights
    // below, but avoid comparing every mesh and binding on that tick.
    ExtractionStats stats{};
    if (full || count > next.inputs.size()/4) {
        stats = destination.extract(next.inputs,workers);
    } else if (count) {
        auto patch = std::span(touched).first(count);
        std::ranges::sort(patch);
        const auto tail = std::ranges::unique(patch);
        stats = destination.updateMotion(next.inputs,patch.first(patch.size()-tail.size()),next.rendered);
    } else stats.unchanged = uint32_t(next.inputs.size());
    // Retain every packet and light binding in the owner. Pass only
    // currently visible lights to the renderer, still in persistent ID order.
    next.lights.clear();
    next.lightsAt.clear();
    for (auto slot : next.authoredLights) {
        if (!flags.empty() && flags[slot]) continue;
        const auto& light=*source.document().objects[slot].light;
        next.lightsAt.push_back(slot);
        auto& lamp=next.lights.emplace_back();
        lamp.intensity=light.intensity;
        lamp.sourceRadius=light.radius;
        lamp.range=light.range;
        lamp.spot.inner=light.innerRadians;
        lamp.spot.outer=light.outerRadians;
        lamp.moving=light.moving;
        positionLight(lamp,graph.matrices()[slot]);
    }
    next.visibility=visibility;
    next.revision = graph.revision();
    next.scene = destination.id();
    next.rendered = destination.instanceRevision();
    if (rebuild) cache = std::move(fresh);
    return stats;
}

void positionLight(cosmic::PointLight& light, const glm::mat4& world) {
    light.position=glm::vec3(world[3]);
    if (light.spot.outer>0) light.spot.direction=-glm::normalize(glm::vec3(world[2]));
}

CameraPose cameraPose(const Session& session, Entity entity) {
    const auto& world = session.world().world(entity);
    const auto& camera = session.document().objects[entity.slot].camera;
    if (!camera) throw std::invalid_argument("Scene object has no camera");
    const auto eye = glm::vec3(world[3]);
    const CameraPose result{eye,eye-glm::normalize(glm::vec3(world[2])),camera->verticalFovRadians,
                            glm::normalize(glm::vec3(world[1]))};
    if (!result.valid()) throw std::invalid_argument("Invalid scene camera pose");
    return result;
}

std::optional<Entity> resolvePick(const Session& session, const RenderScene& target,
                                  const PickTicket& ticket, const PickResult& result) {
    if (ticket.revision != session.revision() || ticket.request != result.id || ticket.scene != result.scene ||
        ticket.viewport != result.viewport || ticket.geometry != result.geometryRevision) return {};
    const auto key = target.pickedKey(result);
    if (!key || key->part) return {};
    const auto entity = session.world().find(key->object);
    if (!entity || !session.visible(entity) || !session.document().objects[entity.slot].mesh) return {};
    return entity;
}

} // namespace cosmic::scene
