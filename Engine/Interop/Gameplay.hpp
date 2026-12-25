#pragma once
#include "ScriptABI.h"
#include <Core/WorkBatch.hpp>
#include <Scene/Session.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace cosmic::managed {

// The optional gameplay transaction shares writable rows with the compact
// script ABI. Plain objects, hierarchy and component edits use lazy storage.
// Native graph slots and binding indices never come from script-owned bytes.
class Gameplay final {
    static constexpr uint32_t none=UINT32_MAX;
    struct Index {
        uint32_t row=none,command=none;
    };
    struct Command {
        scene::Entity entity;
        std::optional<scene::Entity> parent;
        std::optional<glm::mat4> local,world;
        std::optional<bool> visible;
        uint32_t visual=none;
    };
    std::vector<Index> index;
    std::vector<Command> commands;
    std::vector<scene::VisualEdit> visuals;
    // Only pool members edited through this interface need an additional
    // restore. The normal activation path retains its existing cost.
    struct Member { uint32_t next=none; bool modified{}; };
    std::vector<Member> members;
    std::vector<uint32_t> first;
    // Reusable scratch for resolving requested world poses against the
    // final parent graph. Size follows touched ancestor chains.
    struct Pose { uint32_t edit=none,result=none; };
    std::vector<Pose> poses;
    std::vector<uint32_t> chain,touched;
    std::vector<glm::mat4> resolved;
    static inline thread_local Gameplay* active{};
    std::unique_ptr<WorkBatch>* sharedTeam{};
    uint32_t workerLimit{};
    std::span<const uint32_t> slots;
    std::span<const CosmicBinding> bindings;
    std::span<CosmicRow> rows;
    std::span<CosmicRowVisibility> visibility;
    std::span<uint64_t> writes;
    uint32_t writable{};
    bool worlds{},hierarchy{};
    ParticleBudget particleBudget;

    void mapRows() {
        if (!index.empty()) return;
        index.resize(scene.world().size());
        for (uint32_t i=0;i<writable;++i) index[slots[i]].row=i;
    }

    Command& pending(scene::Entity target) {
        mapRows();
        auto& offset=index[target.slot].command;
        if (offset==none) {
            commands.push_back({target});
            offset=uint32_t(commands.size()-1);
        }
        return commands[offset];
    }

    const Command* change(uint32_t slot) const {
        return index.empty() || index[slot].command==none ? nullptr : &commands[index[slot].command];
    }

    void mark(uint32_t row) {
        if (!writes.empty()) writes[row/64]|=uint64_t{1}<<(row%64);
    }

    void resolveWorlds(std::pmr::vector<scene::TransformEdit>& edits) {
        const auto& graph=scene.world();
        // Clear only the edited rows and ancestors from the preceding
        // world-space command batch, including any interrupted walk.
        if (poses.empty()) poses.resize(graph.size());
        for (auto slot:touched) poses[slot]={};
        touched.clear();
        resolved.clear();
        for (uint32_t i=0;i<edits.size();++i) {
            const auto slot=edits[i].entity.slot;
            auto& pose=poses[slot];
            touched.push_back(slot);
            pose.edit=i;
            const auto* request=change(slot);
            if (request && request->world) {
                pose.result=uint32_t(resolved.size());
                resolved.push_back(*request->world);
            }
        }
        auto parent=[&](scene::Entity entity) {
            const auto edit=poses[entity.slot].edit;
            if (edit!=none && edits[edit].parent) return *edits[edit].parent;
            return graph.parent(entity);
        };
        for (auto& edit:edits) {
            const auto* request=change(edit.entity.slot);
            if (!request || !request->world) continue;
            const auto owner=parent(edit.entity);
            if (!owner) {
                edit.local=request->world;
                continue;
            }
            chain.clear();
            auto ancestor=owner;
            constexpr auto visiting=none-1;
            while (ancestor) {
                auto& pose=poses[ancestor.slot];
                if (pose.result==visiting) throw std::invalid_argument("Cyclic gameplay parent chain");
                if (pose.result!=none) break;
                if (pose.edit==none) touched.push_back(ancestor.slot);
                pose.result=visiting;
                chain.push_back(ancestor.slot);
                ancestor=parent(ancestor);
            }
            glm::mat4 base=ancestor ? resolved[poses[ancestor.slot].result] : glm::mat4(1);
            for (auto it=chain.rbegin();it!=chain.rend();++it) {
                auto& pose=poses[*it];
                base*=pose.edit!=none && edits[pose.edit].local ? *edits[pose.edit].local : graph.localMatrices()[*it];
                pose.result=uint32_t(resolved.size());
                resolved.push_back(base);
            }
            const auto determinant=glm::determinant(base);
            if (!std::isfinite(determinant) || determinant==0)
                throw std::invalid_argument("Cannot set a world pose under a singular parent");
            edit.local=glm::inverse(base)*(*request->world);
        }
    }

public:
    scene::Session& scene;
    uint64_t tick{};
    explicit Gameplay(scene::Session& owner):scene(owner) {}

    // Scoped to the calling thread, including nested dispatches of other
    // worlds. No native world handle or callback table crosses into user code.
    class Activation final {
        Gameplay* previous;
    public:
        Activation(Gameplay& world,bool enabled,std::span<const uint32_t> slotMap,uint32_t count,
                std::span<const CosmicBinding> links,std::span<CosmicRow> scriptRows,
                std::span<CosmicRowVisibility> display,std::span<uint64_t> changed,
                std::unique_ptr<WorkBatch>& workers,uint32_t limit,uint64_t tick)
            :previous(std::exchange(active,enabled ? &world : nullptr)) {
            for (const auto& command:world.commands) world.index[command.entity.slot].command=none;
            world.commands.clear();
            world.visuals.clear();
            world.worlds=false;
            world.hierarchy=false;
            world.slots=slotMap;
            world.writable=count;
            world.bindings=links;
            world.rows=scriptRows;
            world.visibility=display;
            world.writes=changed;
            world.sharedTeam=&workers;
            world.workerLimit=limit;
            world.tick=tick;
            world.particleBudget=world.scene.particleBudget();
        }
        Activation(const Activation&)=delete;
        ~Activation() { active=previous; }
    };

    static Gameplay& current(uint64_t generation) {
        if (!active || active->scene.world().generation()!=generation)
            throw std::logic_error("Gameplay scene access requires a current callback on its owning thread");
        return *active;
    }

    // Work on copied, independent inputs only. The participating caller
    // temporarily loses its live edit scope, just like every helper. The
    // same team also prepares script rows and publishes poses after join.
    template<class F>
    unsigned calculate(size_t chunks,F compute) {
        struct Suspend {
            Gameplay* previous{std::exchange(active,nullptr)};
            ~Suspend() { active=previous; }
        } suspend;
        auto& team=*sharedTeam;
        if (chunks>1 && !team) {
            const auto count=std::min(workerLimit,std::thread::hardware_concurrency());
            if (count>1) team=std::make_unique<WorkBatch>(count);
        }
        if (team && chunks>1) {
            team->run(chunks,std::move(compute));
            return unsigned(std::min<size_t>(chunks,team->concurrency()));
        }
        for (size_t i=0;i<chunks;++i) compute(i);
        return chunks ? 1u : 0u;
    }

    uint32_t firstBinding(scene::Entity entity) {
        if (scene.document().objects[entity.slot].scripts.empty()) return none;
        mapRows();
        const auto row=index[entity.slot].row;
        const auto begin=std::ranges::lower_bound(bindings,row,{},&CosmicBinding::row);
        if (begin==bindings.end() || begin->row!=row) throw std::logic_error("Missing script binding");
        return uint32_t(begin-bindings.begin());
    }

    void remember(scene::Entity target) {
        const auto pools=scene.playMembership();
        if (pools.empty() || pools[target.slot]==none) return;
        if (first.empty()) {
            members.resize(pools.size());
            first.resize(scene.playInstances().size(),none);
        }
        auto& entry=members[target.slot];
        if (entry.modified) return;
        auto& head=first[pools[target.slot]];
        entry={head,true};
        head=target.slot;
    }

    void pose(scene::Entity target,const glm::mat4& matrix,bool world) {
        auto& command=pending(target);
        auto row=index[target.slot].row;
        if (world) {
            command.world=matrix;
            worlds=true;
        } else {
            command.world.reset();
            if (row==none) command.local=matrix;
            else rows[row].local=std::bit_cast<CosmicMatrix>(matrix);
        }
        if (row!=none) mark(row);
    }

    void reparent(scene::Entity target,scene::Entity parent) {
        pending(target).parent=parent;
        hierarchy=true;
        const auto row=index[target.slot].row;
        if (row!=none) mark(row);
    }

    void show(scene::Entity target,bool visible) {
        auto& command=pending(target);
        const auto row=index[target.slot].row;
        command.visible=visible;
        if (row!=none) {
            visibility[row].localVisible=uint8_t(visible);
            mark(row);
        }
    }

    scene::VisualEdit& visual(scene::Entity target) {
        auto& command=pending(target);
        if (command.visual==none) {
            const auto& item=scene.document().objects[target.slot];
            visuals.push_back({target,item.mesh,item.camera,item.light});
            command.visual=uint32_t(visuals.size()-1);
        }
        return visuals[command.visual];
    }

    const scene::ParticleComponent& particles(scene::Entity target) {
        const auto& edit=visual(target);
        return edit.particles ? *edit.particles : scene.document().objects[target.slot].particles;
    }

    void stageParticles(scene::Entity target,scene::ParticleComponent value) {
        auto budget=particleBudget;
        budget.release(scene.particleCost(target,particles(target)));
        budget.reserve(scene.particleCost(target,value));
        remember(target);
        visual(target).particles=std::move(value);
        particleBudget=budget;
    }

    // After OnDespawn, remove every staged or previously published visual
    // and unscripted pose from this lifetime. Scripted rows reset on spawn.
    void restore(uint32_t instance) {
        if (instance>=scene.playInstances().size()) throw std::invalid_argument("Invalid gameplay instance");
        if (first.empty()) return;
        auto& head=first[instance];
        while (head!=none) {
            const auto slot=head;
            auto entity=scene.world().at(slot);
            const auto& source=scene.playSource(entity);
            stageParticles(entity,source.particles);
            visual(entity)={entity,source.mesh,source.camera,source.light,source.particles};
            if (index[slot].row==none) {
                pose(entity,source.transform.local,false);
                show(entity,true);
            }
            head=members[slot].next;
            members[slot]={};
        }
    }

    bool empty() const noexcept { return commands.empty(); }
    bool reparents() const noexcept { return hierarchy; }
    std::span<scene::VisualEdit> components() { return visuals; }
    std::optional<scene::Entity> parent(uint32_t slot) const {
        const auto* item=change(slot);
        return item ? item->parent : std::nullopt;
    }
    bool worldPose(uint32_t slot) const {
        const auto* item=change(slot);
        return item && item->world.has_value();
    }
    bool visibilityWrite(uint32_t slot) const {
        const auto* item=change(slot);
        return item && item->visible.has_value();
    }
    void append(std::pmr::vector<scene::TransformEdit>& edits,std::pmr::vector<scene::VisibilityEdit>& display) {
        for (const auto& entry:commands) {
            if (index[entry.entity.slot].row!=none) continue;
            if (entry.local || entry.world || entry.parent)
                edits.push_back({entry.entity,entry.local,entry.parent});
            if (entry.visible) display.push_back({entry.entity,*entry.visible});
        }
        if (worlds) resolveWorlds(edits);
    }
};

} // namespace cosmic::managed
