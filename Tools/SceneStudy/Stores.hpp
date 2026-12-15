#pragma once

#include <Renderer/RenderScene.hpp>
#include <Scene/TransformGraph.hpp>
#include <flecs.h>

#include <limits>
#include <memory>
#include <vector>

namespace study {

// Every authored group has a root, a pivot and eight visible parts. The
// packet index is independent of the order in which the store visits nodes.
constexpr uint32_t nodes = 10, parts = nodes-2;
constexpr uint32_t none = std::numeric_limits<uint32_t>::max();

struct Local {
    glm::mat4 pose{1};
    uint32_t changed{}, packet = none;
};

struct World {
    glm::mat4 pose{1};
    uint32_t changed{};
};

using Packets = std::span<cosmic::InstanceInput>;

inline void propagate(const Local& local, const World* parent, World& result, uint32_t revision, Packets output) {
    if (local.changed != revision && (!parent || parent->changed != revision)) return;
    result.pose = parent ? parent->pose * local.pose : local.pose;
    result.changed = revision;
    if (local.packet != none) output[local.packet].world = result.pose;
}

// Lower bound with a known topology. Parents of pivots are always roots,
// parents of parts are roots or pivots. A production arbitrary scene graph
// would need to maintain a traversal order, ownership and handle generations.
class Dense final {
    struct Node { Local local; World world; uint32_t parent; };
    std::vector<Node> data;
public:
    explicit Dense(uint32_t count) { data.reserve(count); }
    void add(uint32_t parent, const Local& local) { data.push_back({local,{},parent}); }
    void move(uint32_t node, const glm::mat4& pose, uint32_t revision) {
        data[node].local.pose = pose;
        data[node].local.changed = revision;
    }
    void reparent(uint32_t node, uint32_t parent, uint32_t revision) {
        data[node].parent = parent;
        data[node].local.changed = revision;
    }
    void publish(uint32_t revision, Packets output) {
        auto visit = [&](Node& node) {
            const auto* source = node.parent == none ? nullptr : &data[node.parent].world;
            propagate(node.local,source,node.world,revision,output);
        };
        for (size_t i = 0; i < data.size(); i += nodes) visit(data[i]);
        for (size_t i = 1; i < data.size(); i += nodes) visit(data[i]);
        for (size_t i = 0; i < data.size(); i += nodes)
            for (size_t j = 2; j < nodes; ++j) visit(data[i+j]);
    }
    uint32_t tableCount() const { return 0; }
};

// Cosmic validates handles and commits a complete edit before writing
// packets. Its propagation time includes validation and commit.
template<bool parallel>
class Graph final {
    std::vector<cosmic::scene::Transform> source;
    std::vector<uint32_t> packets;
    std::vector<cosmic::scene::TransformEdit> edits;
    std::unique_ptr<cosmic::scene::TransformGraph> graph;
public:
    cosmic::WorkBatch* workers{};
    explicit Graph(uint32_t count) {
        source.reserve(count);
        packets.reserve(count);
        edits.reserve(count/nodes);
    }
    void add(uint32_t parent, const Local& local) {
        source.push_back({source.size()+1,parent == none ? 0u : parent+1,local.pose});
        packets.push_back(local.packet);
    }
    void compile() {
        graph = std::make_unique<cosmic::scene::TransformGraph>(source);
        std::vector<cosmic::scene::Transform>().swap(source);
    }
    void move(uint32_t node, const glm::mat4& pose, uint32_t) {
        edits.push_back({graph->at(node),pose,{}});
    }
    void reparent(uint32_t node, uint32_t parent, uint32_t) {
        edits.push_back({graph->at(node),{},graph->at(parent)});
    }
    void publish(uint32_t revision, Packets output) {
        if (revision > 1 && edits.empty()) return;
        graph->apply(edits,{},parallel ? workers : nullptr);
        edits.clear();
        const auto worlds = graph->matrices();
        for (auto index : graph->affected())
            if (packets[index] != none) output[packets[index]].world = worlds[index];
    }
    uint32_t tableCount() const { return 0; }
};

template<bool useParent>
class Registry final {
    flecs::world ecs;
    std::vector<flecs::entity_t> ids;
    flecs::query<const Local,World> roots;
    flecs::query<const Local,World,const flecs::Parent> children;
    flecs::query<const Local,const World*,World> cascade;

    flecs::entity get(uint32_t node) { return ecs.entity(ids[node]); }
public:
    explicit Registry(uint32_t count) {
        ids.reserve(count);
        if constexpr (useParent) {
            roots = ecs.query_builder<const Local,World>().without<flecs::Parent>().cached().build();
            children = ecs.query_builder<const Local,World,const flecs::Parent>()
                .group_by(flecs::ParentDepth).cached().build();
        } else {
            cascade = ecs.query_builder<const Local,const World*,World>()
                .term_at(1).parent().cascade().cached().build();
        }
    }

    void add(uint32_t parent, const Local& local) {
        auto entity = ecs.entity();
        // Set common components first. Adding a parent-specific pair
        // earlier creates transient tables per parent for every component.
        entity.set(local).set(World{});
        if (parent != none) {
            if constexpr (useParent) entity.set(flecs::Parent{ids[parent]});
            else entity.child_of(ids[parent]);
        }
        ids.push_back(entity.id());
    }
    void move(uint32_t node, const glm::mat4& pose, uint32_t revision) {
        auto entity = get(node);
        auto& transform = entity.template get_mut<Local>();
        transform.pose = pose;
        transform.changed = revision;
        entity.template modified<Local>();
    }
    void reparent(uint32_t node, uint32_t parent, uint32_t revision) {
        auto entity = get(node);
        if constexpr (useParent) entity.set(flecs::Parent{ids[parent]});
        else entity.child_of(ids[parent]);
        entity.template get_mut<Local>().changed = revision;
        entity.template modified<Local>();
    }
    void publish(uint32_t revision, Packets output) {
        if constexpr (useParent) {
            roots.each([&](const Local& local, World& result) { propagate(local,nullptr,result,revision,output); });
            // Visit depth explicitly. The order of table creation can
            // change when an edit moves an entity between depth groups.
            for (uint32_t depth : {1u,2u}) {
                children.set_group(depth).each([&](const Local& local, World& result, const flecs::Parent& parent) {
                    const auto& source = ecs.entity(parent.value).get<World>();
                    propagate(local,&source,result,revision,output);
                });
            }
        } else {
            cascade.each([&](const Local& local, const World* parent, World& result) {
                propagate(local,parent,result,revision,output);
            });
        }
    }
    uint32_t tableCount() const { return uint32_t(ecs_get_world_info(ecs.c_ptr())->table_count); }
};

} // namespace study
