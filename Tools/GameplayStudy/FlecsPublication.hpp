#pragma once

#include "Scenario.hpp"
#include <flecs.h>
#include <glm/mat4x4.hpp>

namespace study {

// Alternative for the scale comparison. Two persistent display nodes per
// slot live in the same Flecs world as gameplay. Parent is the non-fragmenting
// relation. Only this two-deep workload is supported. Game actors may churn
// without changing the proxy hierarchy or leaking Flecs IDs into the packet.
class FlecsPublication final {
    struct Node { glm::mat4 local, world; };
    flecs::world& ecs;
    std::vector<flecs::entity_t> nodes;
    std::vector<glm::mat4> output;
    std::vector<Packet> accepted;
    std::vector<uint64_t> expected;
    std::vector<uint32_t> active, changed;
    uint64_t highWater;

    static glm::mat4 rootPose(const Packet& packet) {
        glm::mat4 m(1);
        m[3]={packet.x,0,packet.z,1};
        return m;
    }
    static glm::mat4 attachment() {
        glm::mat4 m(1);
        m[0]={0,0,-1,0};
        m[2]={1,0,0,0};
        m[3]={-.25f,1.5f,.125f,1};
        return m;
    }
public:
    FlecsPublication(flecs::world& world, const Snapshot& start)
        : ecs(world), accepted(start.rows.size()), expected(start.rows.size()), highWater(start.last) {
        nodes.reserve(2*accepted.size());
        output.reserve(2*accepted.size());
        for (const auto& unit : start.rows) {
            const auto slot=unit.key.slot;
            check(slot==nodes.size()/2,"Unordered ECS display slots");
            auto p=packet(unit.key,unit.position);
            const auto local=rootPose(p), fixture=attachment(), combined=local*fixture;
            auto root=ecs.entity().set<Node>({local,local});
            auto child=ecs.entity().set<flecs::Parent>({root.id()}).set<Node>({fixture,combined});
            nodes.push_back(root.id());
            nodes.push_back(child.id());
            output.push_back(local);
            output.push_back(combined);
            accepted[slot]=p;
            if (unit.motor) {
                active.push_back(slot);
                expected[slot]=p.id;
            }
        }
        changed.reserve(active.size());
    }

    void replace(const Key& key) {
        check(key.slot<expected.size() && expected[key.slot] && key.id>highWater,"Bad ECS display replacement");
        expected[key.slot]=highWater=key.id;
    }

    uint32_t submit(std::span<const Packet> packets) {
        check(packets.size()==accepted.size(),"Invalid ECS packet count");
        changed.clear();
        for (auto slot : active) {
            check(packets[slot].id==expected[slot],"Stale ECS display actor");
            if (accepted[slot]!=packets[slot]) changed.push_back(slot);
        }
        for (auto slot : changed) {
            const auto p=packets[slot];
            auto node=ecs.entity(nodes[2*slot+1]);
            auto up=node.get<flecs::Parent>().value;
            auto& root=ecs.entity(up).get_mut<Node>();
            auto& child=node.get_mut<Node>();
            output[2*slot]=root.world=root.local=rootPose(p);
            output[2*slot+1]=child.world=root.world*child.local;
            accepted[slot]=p;
        }
        return uint32_t(changed.size());
    }

    void verify(const Snapshot& state) const {
        check(state.rows.size()==accepted.size(),"Display size changed");
        for (const auto& unit : state.rows) {
            const auto slot=unit.key.slot;
            auto p=packet(unit.key,unit.position);
            auto root=ecs.entity(nodes[2*slot]), child=ecs.entity(nodes[2*slot+1]);
            const auto m=rootPose(p), fixture=attachment();
            check(accepted[slot]==p && root.is_alive() && child.is_alive() &&
                  child.get<flecs::Parent>().value==root.id() && root.get<Node>().world==m &&
                  child.get<Node>().world==m*fixture && output[2*slot]==m && output[2*slot+1]==m*fixture,
                  "Wrong ECS lifetime, parent or published pose");
        }
    }
};

} // namespace study
