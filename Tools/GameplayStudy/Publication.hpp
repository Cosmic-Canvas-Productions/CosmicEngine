#pragma once

#include <Core/WorkBatch.hpp>
#include <Scene/TransformGraph.hpp>
#include <Scene/PoseBindings.hpp>
#include "Scenario.hpp"
#include <limits>
#include <memory>

namespace study {

// Two persistent render proxies per slot. The actor ID is separate from
// either graph handle. A replacement must publish the new ID even when it
// happens to inherit the exact same pose as the previous occupant.
class Publication final {
    using Graph = cosmic::scene::TransformGraph;
    using Map = cosmic::scene::PoseBindings;
    std::unique_ptr<cosmic::WorkBatch> owned;
    cosmic::WorkBatch* workers;
    std::unique_ptr<Graph> graph;
    std::vector<uint32_t> active;
    std::vector<Packet> accepted;
    std::vector<uint64_t> expected;
    std::vector<cosmic::scene::TransformEdit> edits;
    std::unique_ptr<Map> bound;
    std::vector<Map::Translation> positions;
    std::vector<uint32_t> rowByActor;
    uint32_t count;
    uint64_t highWater;
    uint32_t rowFor(uint32_t slot) const {
        return rowByActor.empty() ? slot : rowByActor.at(slot);
    }

    static glm::mat4 pose(const Packet& p) {
        glm::mat4 m(1);
        m[3] = {p.x,0,p.z,1};
        return m;
    }
    static glm::mat4 fixture() {
        glm::mat4 m(1);
        m[0] = {0,0,-1,0};
        m[2] = {1,0,0,0};
        m[3] = {-0.25f,1.5f,0.125f,1};
        return m;
    }

public:
    Publication(const Snapshot& start, bool threaded, cosmic::WorkBatch* shared, bool bind=false)
        : workers(shared), count(uint32_t(start.rows.size())), highWater(start.last) {
        if (!bind) {
            accepted.resize(start.rows.size());
            expected.resize(start.rows.size());
        }
        if (threaded && !shared) {
            owned = std::make_unique<cosmic::WorkBatch>(4);
            workers = owned.get();
        }
        std::vector<cosmic::scene::Transform> transforms;
        transforms.reserve(2*start.rows.size());
        for (const auto& unit : start.rows) {
            const auto slot = unit.key.slot;
            check(slot == transforms.size()/2,"Unordered publication slots");
            const auto p = packet(unit.key,unit.position);
            const uint64_t id = 2*uint64_t(slot)+1;
            transforms.push_back({id,0,pose(p)});
            transforms.push_back({id+1,id,fixture()});
            if (unit.motor) {
                active.push_back(slot);
                if (!bind) expected[slot] = p.id;
            }
            if (!bind) accepted[slot] = p;
        }
        if (!bind) edits.reserve(active.size());
        graph = std::make_unique<Graph>(transforms);
        if (bind) {
            std::vector<Map::Binding> entries;
            entries.reserve(active.size());
            positions.resize(active.size());
            if (active.size()!=count) rowByActor.resize(count,UINT32_MAX);
            for (uint32_t row=0;row<active.size();++row) {
                const auto slot=active[row];
                if (!rowByActor.empty()) rowByActor[slot]=row;
                entries.push_back({row,start.rows[slot].key.id,graph->at(2*slot)});
            }
            bound=std::make_unique<Map>(*graph,uint32_t(positions.size()),entries);
        }
    }

    void replace(const Key& key) {
        if (bound) {
            check(key.id>highWater,"Bad replacement identity");
            const auto row=rowFor(key.slot);
            bound->replace(row,bound->published(row),key.id);
            highWater=key.id;
            return;
        }
        check(key.slot < expected.size() && expected[key.slot] && key.id > highWater,
              "Invalid publication replacement");
        expected[key.slot] = highWater = key.id;
    }

    uint32_t submit(std::span<const Packet> out) {
        if (bound) {
            check(count==out.size(),"Wrong pose packet count");
            const auto stamp=bound->stamp(*graph);
            for (size_t row=0;row<active.size();++row) {
                const auto& value=out[active[row]];
                positions[row]={value.id,{value.x,0,value.z}};
            }
            return bound->publish(*graph,stamp,positions,workers);
        }
        check(out.size() == accepted.size(),"Invalid packet count");
        edits.clear();
        const auto generation = graph->generation();
        for (const auto slot : active) {
            const auto& p = out[slot];
            check(p.id == expected[slot],"Stale actor in publication packet");
            if (p != accepted[slot])
                edits.push_back({{generation,2*slot},pose(p),{}});
        }
        // On rejection keep all previously published identities and poses.
        // Pending replacements still describe the simulation for a retry.
        graph->apply(edits,graph->revision(),workers);
        for (const auto& edit : edits) {
            const auto slot = edit.entity.slot/2;
            accepted[slot] = out[slot];
        }
        return uint32_t(edits.size());
    }

    void verify(const Snapshot& state) const {
        const auto matrices = graph->matrices();
        check(state.rows.size() == count &&
              matrices.size() == 2*state.rows.size(),
              "Published graph size changed");
        for (const auto& row : state.rows) {
            const auto slot = row.key.slot;
            const auto p = packet(row.key,row.position);
            auto child = fixture();
            child[3].x += p.x;
            child[3].z += p.z;
            const bool valid=bound ? (!row.motor || bound->published(rowFor(slot))==p.id) : accepted[slot]==p;
            check(valid && matrices[2*slot] == pose(p) && matrices[2*slot+1] == child,
                  "Published a wrong actor or world transform");
        }
    }
    uint64_t revision() const { return graph->revision(); }
};

// In particular, verify that a rejected swap cannot silently unbind an old
// actor while leaving its world matrix visible, or partially commit a peer.
inline void checkPublication() {
    auto before = make(Mode::Dense,4);
    Publication view(before,false,nullptr);
    std::array<Packet,4> packets;
    for (const auto& item : before.rows) packets[item.key.slot] = packet(item.key,item.position);
    const auto revision = view.revision();
    check(!view.submit(packets) && view.revision() == revision,"Idle publication changed the graph");
    auto after = before;
    auto& swapped = after.rows[3];
    swapped.key.id = ++after.last;
    view.replace(swapped.key);
    after.rows[0].position.x ^= 1;
    packets[0] = packet(after.rows[0].key,after.rows[0].position);

    const auto reject = [&](auto operation) {
        bool failed = false;
        try { operation(); }
        catch (const std::runtime_error&) { failed = true; }
        catch (const std::invalid_argument&) { failed = true; }
        check(failed && view.revision() == revision,"Published an invalid update");
        view.verify(before);
    };
    reject([&]{ view.replace(before.rows[3].key); });
    reject([&]{ view.replace({after.last+1,4,0}); });
    reject([&]{ view.submit(std::span(packets).first(3)); });
    reject([&]{ view.submit(packets); });
    packets[3].id = swapped.key.id;
    packets[2].x = std::numeric_limits<float>::quiet_NaN();
    reject([&]{ view.submit(packets); });
    packets[2] = packet(before.rows[2].key,before.rows[2].position);
    check(view.submit(packets) == 2 && view.revision() == revision+1,
          "Retry did not publish both the new pose and the new actor");
    view.verify(after);
    check(!view.submit(packets) && view.revision() == revision+1,"Duplicate publication");
}
} // namespace study
