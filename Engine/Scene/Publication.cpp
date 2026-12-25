#include "Publication.hpp"
#include <Core/LightBudget.hpp>

#include <algorithm>
#include <array>
#include <functional>
#include <stdexcept>
#include <string>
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
                         std::span<const uint32_t> meshSlots,std::span<const MeshOverride> variants,
                         std::span<const MotionSlot> motionSlots,std::span<const uint32_t> posedMaterials)
    : meshes(index(meshIds,meshSlots)), materials(index(materialIds)), motions(motionSlots.begin(),motionSlots.end()) {
    if (motions.size()>Document::maxObjects || !std::ranges::is_sorted(motions,{},&MotionSlot::mesh))
        throw std::invalid_argument("Invalid mesh motion reservations");
    for (size_t i=0;i<motions.size();++i) {
        (void)resolve(meshes,motions[i].mesh);
        if (motions[i].slot==UINT32_MAX || (i && motions[i].slot<=motions[i-1].slot))
            throw std::invalid_argument("Motion needs unique geometry slots in upload order");
    }
    if (!posedMaterials.empty()) {
        if (posedMaterials.back()>=materials.size() ||
            std::ranges::adjacent_find(posedMaterials,std::greater_equal{})!=posedMaterials.end())
            throw std::invalid_argument("Invalid animated material slots");
        posed.assign(posedMaterials.begin(),posedMaterials.end());
    }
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

namespace {
// Parent-first propagation without recursion or a repeated parent walk
// per mesh. Source order need not match hierarchy order.
std::vector<uint8_t> inheritedRestrictions(const Session& source) {
    const auto& graph=source.world();
    const auto& objects=source.document().objects;
    if (std::ranges::none_of(objects,[](const auto& o){return o.nodeFlags!=0;})) return {};
    std::vector<uint8_t> flags(graph.size(),UINT8_MAX);
    std::vector<uint32_t> path;
    for (uint32_t slot=0;slot<graph.size();++slot) {
        if (flags[slot]!=UINT8_MAX) continue;
        auto at=graph.at(slot);
        path.clear();
        while (at && flags[at.slot]==UINT8_MAX) {
            path.push_back(at.slot);
            at=graph.parent(at);
        }
        uint8_t mask=at ? flags[at.slot] : uint8_t(0);
        while (!path.empty()) {
            const auto child=path.back();
            path.pop_back();
            mask=nodeState::resolve(objects[child].nodeFlags,mask);
            flags[child]=mask;
        }
    }
    return flags;
}
} // namespace

void Publication::Cache::filterLights() {
    filtered=false;
    size_t cursor{};
    for (const auto& link:mounts) {
        if (link.light==UINT32_MAX || !(link.sample.nodeFlags&Object::hidden)) continue;
        if (!filtered) {
            filteredSlots.clear();
            filteredLights.clear();
            filtered=true;
        }
        for (;cursor<link.light;++cursor) {
            filteredLights.push_back(lights[cursor]);
            filteredSlots.push_back(lightsAt[cursor]);
        }
        ++cursor;
    }
    if (filtered) for (;cursor<lights.size();++cursor) {
        filteredLights.push_back(lights[cursor]);
        filteredSlots.push_back(lightsAt[cursor]);
    }
}

uint8_t Publication::nodeFlags(ObjectId object) const {
    const auto at=std::ranges::lower_bound(cache.inputs,object,{},[](const auto& entry){return entry.key.object;});
    if (at==cache.inputs.end() || at->key.object!=object)
        throw std::invalid_argument("Expected a published mesh for a node query");
    const auto& state=cache.switches[size_t(at-cache.inputs.begin())];
    // The gameplay parking bit is private to publication. It shares a
    // value with a local inheritance rule, never an effective restriction.
    return uint8_t((state.authored|state.animated)&nodeState::restrictions);
}

Publication::Cache Publication::prepare(const Session& source) const {
    Cache result;
    const auto& objects = source.document().objects;
    const auto& graph = source.world();
    result.inherited=inheritedRestrictions(source);
    result.actorPackets.reserve(instances.size());
    result.generation = graph.generation();
    result.components = source.componentRevision();
    result.slots.resize(graph.size(),UINT32_MAX);
    // Keep instance packets and lights in persistent ID order, even after
    // an undo, a document reordering or a change to the model's slot order.
    size_t bindingCount{};
    std::vector<uint32_t> order;
    // A folder or editable pivot between a mount and its actor does not
    // break the binding. Stop at the next mesh or transform controller.
    // CharacterScene checks that boundary against the authored asset.
    // Resolve shared ancestry once even when storage is not parent-first.
    std::vector<uint32_t> owners,trail;
    auto ownerOf=[&](uint32_t slot) -> ObjectId {
        trail.clear();
        auto parent=graph.parent(graph.at(slot));
        uint32_t owner=graph.size();
        while (parent) {
            const auto i=parent.slot;
            const auto& row=objects[i];
            if (row.mesh || (row.mount && row.mount->controller())) {
                owner=i;
                break;
            }
            if (owners.empty()) owners.resize(graph.size(),UINT32_MAX);
            if (owners[i]!=UINT32_MAX) {
                owner=owners[i];
                break;
            }
            trail.push_back(i);
            parent=graph.parent(parent);
        }
        for (auto i:trail) owners[i]=owner;
        return owner==graph.size() ? 0 : objects[owner].transform.id;
    };
    for (uint32_t i = 0; i < graph.size(); ++i) {
        const auto& object = objects[i];
        if (object.mesh) {
            order.push_back(i);
            bindingCount += object.mesh->materials.size();
        }
        if (object.light) result.authoredLights.push_back(i);
        if (object.mount && !object.mount->controller() && (object.light || object.camera)) {
            auto& link=result.mounts.emplace_back(Mount{object.transform.id,ownerOf(i),object.mount,i});
            link.node=link.binding->rest;
            link.camera=object.camera.has_value();
            if (object.camera) {
                link.rest.projection=object.camera->projection;
                link.rest.verticalFovRadians=object.camera->verticalFovRadians;
            }
            if (object.light) {
                link.rest.intensity=object.light->intensity;
                link.rest.range=object.light->range;
                link.rest.radius=object.light->radius;
                link.rest.directional=object.light->directional;
                link.rest.inner=object.light->innerRadians;
                link.rest.outer=object.light->outerRadians;
                link.rest.emission=object.light->emission;
            }
            link.sample=link.rest;
        }
        if (object.particles) result.particleSlots.push_back(i);
    }
    auto byId = [&](uint32_t i) { return objects[i].transform.id; };
    std::ranges::sort(order,{},byId);
    std::ranges::sort(result.authoredLights,{},byId);
    std::ranges::sort(result.mounts,{},&Mount::object);
    std::ranges::sort(result.particleSlots,{},byId);
    result.particles.resize(result.particleSlots.size());
    result.lights.reserve(result.authoredLights.size());
    result.lightsAt.reserve(result.authoredLights.size());
    result.inputs.reserve(order.size());
    result.switches.reserve(order.size());
    if (!result.mounts.empty()) {
        result.filteredSlots.reserve(result.authoredLights.size());
        result.filteredLights.reserve(result.authoredLights.size());
    }
    // Each packet borrows a slice. Allocate final storage before binding.
    result.materials.resize(bindingCount);
    size_t cursor{};
    size_t variant{};
    std::vector<uint32_t> used(motions.size());
    for (auto slot : order) {
        const auto& component = *objects[slot].mesh;
        result.slots[slot] = uint32_t(result.inputs.size());
        const auto start = cursor;
        for (auto id : component.materials) result.materials[cursor++] = resolve(materials,id);
        auto mesh=resolve(meshes,component.asset);
        if (variant<instances.size() && instances[variant].object==byId(slot)) {
            const auto& choice=instances[variant++];
            result.actorPackets.push_back(result.slots[slot]);
            if (component.motion) throw std::invalid_argument("A mesh cannot have two deformation controllers");
            if (choice.asset!=component.asset) throw std::invalid_argument("Object changed its mesh asset");
            mesh=choice.slot;
            if (choice.pose!=UINT32_MAX && !posed.empty()) {
                const auto base=materials.size()+uint64_t(choice.pose)*posed.size();
                if (base+posed.size()>UINT32_MAX) throw std::invalid_argument("Invalid animated material base");
                for (auto index=start;index<cursor;++index) {
                    auto& material=result.materials[index];
                    const auto match=std::ranges::lower_bound(posed,material);
                    if (match!=posed.end() && *match==material)
                        material=uint32_t(base+size_t(match-posed.begin()));
                }
            }
        } else if (component.motion) {
            const auto first=std::ranges::lower_bound(motions,component.asset,{},&MotionSlot::mesh);
            if (first==motions.end() || first->mesh!=component.asset)
                throw std::invalid_argument("Missing motion reservation for mesh "+std::to_string(component.asset));
            const auto base=uint32_t(first-motions.begin());
            const auto index=base+used[base]++;
            if (index>=motions.size() || motions[index].mesh!=component.asset)
                throw std::length_error("Not enough motion slots for mesh "+std::to_string(component.asset));
            mesh=motions[index].slot;
            result.moving.push_back({slot,index});
        }
        auto world=graph.matrices()[slot];
        if (const auto* placement=component.attributes.pose()) {
            if (placement->followNode) {
                result.nodes.push_back(byId(slot));
                result.placed.push_back({result.slots[slot],world,glm::mat4(1),*placement});
            }
            world*=placement->local;
        }
        auto& mask=result.switches.emplace_back();
        if (!result.inherited.empty()) mask.authored=result.inherited[slot];
        result.inputs.push_back({{byId(slot),0},mesh,world,
                                 {result.materials.data()+start,cursor-start},mask.visible()});
    }
    result.changed.reserve(result.placed.size()+result.actorPackets.size());
    if (variant!=instances.size()) throw std::invalid_argument("Missing mesh override owner");
    return result;
}

const Publication::Mount* Publication::mount(ObjectId object) const {
    const auto at=std::ranges::lower_bound(cache.mounts,object,{},&Mount::object);
    return at==cache.mounts.end() || at->object!=object ? nullptr : &*at;
}

const glm::mat4& Publication::sampledNode(ObjectId object) const {
    const auto position=std::ranges::lower_bound(cache.nodes,object);
    if (position==cache.nodes.end() || *position!=object)
        throw std::invalid_argument("No sampled transform for this instance");
    return cache.placed[size_t(position-cache.nodes.begin())].node;
}

bool Publication::sampleInstances(RenderScene& destination,std::span<const glm::mat4> models,
                                  std::span<const Properties> settings,std::span<const uint8_t> nodeStates) {
    if (models.size()!=cache.placed.size()+cache.mounts.size() || destination.id()!=cache.scene ||
        (!settings.empty() && settings.size()!=cache.mounts.size()) ||
        (!nodeStates.empty() && nodeStates.size()!=cache.actorPackets.size()) ||
        std::ranges::any_of(nodeStates,[](uint8_t v){return v>7;}))
        throw std::invalid_argument("Wrong actor instance set");
    if (models.empty() && nodeStates.empty()) return false;
    bool changed=false;
    for (size_t i=0;i<cache.mounts.size();++i) {
        auto& link=cache.mounts[i];
        const auto& node=models[cache.placed.size()+i];
        const auto& next=settings.empty() ? link.rest : settings[i];
        if (link.node==node && link.sample==next) continue;
        link.node=node;
        link.sample=next;
        if (link.light!=UINT32_MAX) {
            auto& lamp=cache.lights[link.light];
            link.sample.apply(lamp);
            positionLight(lamp,link.world());
        }
        changed=true;
    }
    if (changed) cache.filterLights();
    cache.changed.clear();
    for (size_t i=0;i<cache.placed.size();++i) {
        auto& placement=cache.placed[i];
        if (placement.node==models[i]) continue;
        placement.node=models[i];
        auto& prior=cache.inputs[placement.packet].world;
        const auto next=placement.world();
        if (prior!=next) {
            prior=next;
            cache.changed.push_back(placement.packet);
        }
    }
    const auto transformed=cache.changed.size();
    for (size_t i=0;i<nodeStates.size();++i) {
        const auto packet=cache.actorPackets[i];
        auto& mask=cache.switches[packet];
        if (mask.animated==nodeStates[i]) continue;
        mask.animated=nodeStates[i];
        changed=true;
        const auto visible=mask.visible();
        if (cache.inputs[packet].visible!=visible) {
            cache.inputs[packet].visible=visible;
            cache.changed.push_back(packet);
        }
    }
    if (transformed && transformed<cache.changed.size()) {
        std::ranges::sort(cache.changed);
        const auto tail=std::ranges::unique(cache.changed);
        cache.changed.erase(tail.begin(),tail.end());
    }
    const auto revision=cache.rendered;
    if (cache.changed.empty() && revision==destination.instanceRevision()) return changed;
    // Invalidate before extraction. A rejected update must retry every
    // pending transform on its next publish, even at the same pose.
    cache.rendered=UINT64_MAX;
    if (revision!=destination.instanceRevision()) destination.extract(cache.inputs);
    else destination.updateMotion(cache.inputs,cache.changed,revision);
    cache.rendered=destination.instanceRevision();
    return changed || cache.rendered!=revision;
}

ExtractionStats Publication::publish(const Session& source, RenderScene& destination, WorkBatch* workers) {
    if (library && library.get() != source.catalog())
        throw std::logic_error("Scene publication belongs to a different asset catalog");
    const auto& graph = source.world();
    const bool rebuild = cache.generation != graph.generation() || cache.components != source.componentRevision() ||
                         ((!cache.mounts.empty() || !cache.inherited.empty()) && cache.revision<graph.hierarchyRevision());
    const auto visibility=source.visibilityRevision();
    const bool current = !rebuild && cache.scene == destination.id() &&
                         cache.rendered == destination.instanceRevision();
    // A tick can advance even if the whole transform graph is stationary.
    // Copy emitter settings before releasing ownership of this session.
    auto sampleParticles=[&](Cache& target) {
        const auto flags=source.visibilityFlags();
        for (size_t i=0;i<target.particleSlots.size();++i) {
            const auto slot=target.particleSlots[i];
            const auto& object=source.document().objects[slot];
            const auto state=object.particles->at(source.fixedTick(),source.activationTick(slot));
            const bool visible=!target.hidden(slot) && (flags.empty() || !flags[slot]) &&
                               state.playback!=ParticlePlayback::Stopped;
            target.particles[i]={state.emitter,graph.matrices()[slot],state.age,visible,object.transform.id};
        }
    };
    if (current && cache.revision == graph.revision() && cache.visibility==visibility) {
        sampleParticles(cache);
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
            auto world=graph.matrices()[slot];
            if (const auto* placement=source.document().objects[slot].mesh->attributes.pose()) {
                if (placement->followNode) {
                    auto it=std::ranges::lower_bound(next.placed,packet,{},&Placed::packet);
                    if (it==next.placed.end() || it->packet!=packet)
                        throw std::logic_error("Missing animated instance");
                    it->parent=world;
                    world=it->world();
                } else world*=placement->local;
            }
            next.inputs[packet].world=world;
            mark(packet);
        };
        // A fast simulation can move a mesh before the final camera
        // tick. Each view catches up independently from its last publish.
        if (!graph.visitAffectedSince(cache.revision,copy))
            for (uint32_t i = 0; i < graph.size(); ++i) copy(i);
    }
    const auto flags=source.visibilityFlags();
    if (next.visibility!=visibility || (rebuild && !flags.empty())) {
        auto apply=[&](uint32_t slot) {
            const auto packet=next.slots[slot];
            if (packet==UINT32_MAX) return;
            auto& mask=next.switches[packet];
            mask.authored=uint8_t((mask.authored&7u)|(!flags.empty() && flags[slot] ? 8u : 0u));
            next.inputs[packet].visible=mask.visible();
            mark(packet);
        };
        if (!rebuild && visibility-next.visibility==1) {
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
    for (auto& link:next.mounts) {
        link.base=graph.matrices()[link.slot];
        link.light=UINT32_MAX;
    }
    size_t mountIndex{};
    for (auto slot : next.authoredLights) {
        if (next.hidden(slot) || (!flags.empty() && flags[slot])) continue;
        const auto& light=*source.document().objects[slot].light;
        next.lightsAt.push_back(slot);
        auto& lamp=next.lights.emplace_back();
        lamp.intensity=light.intensity;
        lamp.sourceRadius=light.radius;
        lamp.range=light.range;
        lamp.spot.inner=light.innerRadians;
        lamp.spot.outer=light.outerRadians;
        lamp.moving=light.moving;
        lamp.directional=light.directional;
        lamp.emission=light.emission;
        if (light.projectionMaterial) lamp.projectionMaterial=resolve(materials,light.projectionMaterial);
        const auto id=source.document().objects[slot].transform.id;
        while (mountIndex<next.mounts.size() && next.mounts[mountIndex].object<id) ++mountIndex;
        if (mountIndex<next.mounts.size() && next.mounts[mountIndex].object==id) {
            auto& link=next.mounts[mountIndex];
            link.light=uint32_t(next.lights.size()-1);
            link.sample.apply(lamp);
            positionLight(lamp,link.world());
        } else positionLight(lamp,graph.matrices()[slot]);
    }
    next.filterLights();
    sampleParticles(next);
    next.visibility=visibility;
    next.revision = graph.revision();
    next.scene = destination.id();
    next.rendered = destination.instanceRevision();
    if (rebuild) cache = std::move(fresh);
    return stats;
}

LightBudget measureLightBudget(const Session& source,RenderScene& published) {
    const auto& objects=source.document().objects;
    const auto members=source.playMembership();
    const auto flags=source.visibilityFlags();
    const auto inherited=inheritedRestrictions(source);
    LightBudget budget;
    for (size_t i=0;i<objects.size();++i) {
        if (!objects[i].light) continue;
        if (!members.empty() && members[i]!=Session::ordinarySlot) ++budget.reserved;
        else if ((!inherited.empty() && (inherited[i]&Object::hidden)) || (!flags.empty() && flags[i])) ++budget.hidden;
        else ++budget.active;
        budget.observe(objects[i].transform.id);
    }
    if (published.materialLights()) {
        // Draw packets are sorted by material. Reserve the same instance and
        // material pairs as the extractor, including parked instances.
        const auto records=published.records();
        std::vector<uint32_t> counted(records.size(),UINT32_MAX);
        for (const auto& draw:published.draws()) {
            if (!draw.emissive || counted.at(draw.instanceSlot)==draw.materialIndex) continue;
            counted[draw.instanceSlot]=draw.materialIndex;
            const auto key=published.key({published.id(),draw.instanceSlot,records[draw.instanceSlot].identity.y});
            if (!key) throw std::logic_error("Missing emitted object identity");
            ++budget.emitters;
            if (draw.hidden) ++budget.hiddenEmitters;
            budget.observe(key->object);
        }
    }
    return budget;
}

void positionLight(cosmic::PointLight& light, const glm::mat4& world) {
    // A type curve can leave an area or directional light in the same slot.
    const auto frame=light.emission.shape!=LightShape::Punctual ||
                     ((light.emission.controls.barnDoors || light.projectionMaterial!=UINT32_MAX) && light.spot.outer>0);
    light.frame=frame ? glm::mat3(world) : glm::mat3(1);
    const auto& d=light.emission.falloff;
    light.position=light.directional && !d.nearEnabled && !d.farEnabled && d.decayStart==0 ?
                   glm::vec3{} : glm::vec3(world[3]);
    light.spot.direction=light.directional || light.spot.outer>0 ?
        -glm::normalize(glm::vec3(world[2])) : SpotCone{}.direction;
}

void positionCamera(CameraPose& pose, const glm::mat4& world) {
    pose.eye=glm::vec3(world[3]);
    pose.target=pose.eye-glm::normalize(glm::vec3(world[2]));
    pose.up=glm::normalize(glm::vec3(world[1]));
    if (!pose.valid()) throw std::invalid_argument("Invalid scene camera pose");
}

CameraPose cameraPose(const Session& session, Entity entity) {
    auto world = session.world().world(entity);
    const auto& object=session.document().objects[entity.slot];
    if (object.mount) world*=object.mount->rest;
    const auto& camera = object.camera;
    if (!camera) throw std::invalid_argument("Scene object has no camera");
    CameraPose result;
    result.verticalFovRadians=camera->verticalFovRadians;
    result.projection=camera->projection;
    positionCamera(result,world);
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
