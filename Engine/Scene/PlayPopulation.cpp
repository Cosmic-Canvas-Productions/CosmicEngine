#include "Session.hpp"
#include <Core/BodyRules.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace cosmic::scene {
namespace {
struct Branch {
    uint32_t first, count;
};
struct Source {
    uint32_t slot, parent;
};

} // namespace

std::unique_ptr<TransformGraph> Session::preparePopulation(PlayDisplay& state,
        std::span<const PlayReserve> requests, size_t byteLimit, uint32_t objectLimit, std::stop_token cancel) {
    const auto& graph=*editing;
    if (requests.size()>graph.size()) throw std::invalid_argument("Too many play templates");
    for (const auto& request : requests) {
        if (!graph.contains(request.root) || graph.parent(request.root))
            throw std::invalid_argument("A play template must be an existing scene root");
        if (!request.capacity || request.capacity>Document::maxObjects)
            throw std::invalid_argument("Invalid play reserve capacity");
    }
    auto& pool=*(state.pool=std::make_unique<Population>());
    const auto charge=[&](size_t amount, size_t count=1) {
        if (count && amount>(byteLimit-pool.bytes)/count)
            throw std::length_error("Play reserves exceed their byte budget");
        pool.bytes+=amount*count;
    };
    const auto ids=graph.objectIds();
    std::vector<PlayReserve> sorted(requests.begin(),requests.end());
    std::ranges::sort(sorted,{},[&](const PlayReserve& request) { return ids[request.root.slot]; });

    // Map each template once. Disjoint roots make the total visit bounded
    // by the input scene, regardless of the number of copies. DFS is
    // iterative and allows the source document to list children first.
    std::vector<Branch> branches;
    std::vector<Source> nodes;
    std::vector<uint32_t> offsets(graph.size(),ordinarySlot);
    branches.reserve(sorted.size());
    size_t total=graph.size(),instances=0;
    pool.bodies=bodies;
    for (const auto& request : sorted) {
        if (offsets[request.root.slot]!=ordinarySlot)
            throw std::invalid_argument("Repeated play template");
        const auto start=uint32_t(nodes.size());
        graph.visitSubtree(request.root,[&](uint32_t slot) {
            if (!(nodes.size()&255) && cancel.stop_requested())
                throw std::runtime_error("Level preparation cancelled");
            const auto& object=authored.objects[slot];
            if (object.body) {
                // The solver parks reserved roots at registration. Retain the
                // authored motion and starting velocity for every activation.
                if (request.capacity-1>body::maxCount-pool.bodies)
                    throw std::length_error("Physics body limit exceeded by play reserves");
                pool.bodies+=request.capacity-1;
            }
            state.particles.reserve(object.particles.capacity(),request.capacity-1);
            if (request.capacity-1>objectLimit-total)
                throw std::length_error("Scene capacity exceeded by play reserves");
            total+=request.capacity-1;
            charge(object.storageBytes(),request.capacity);
            const auto parent=graph.parent(graph.at(slot));
            offsets[slot]=uint32_t(nodes.size());
            nodes.push_back({slot,parent ? offsets[parent.slot]-start : ordinarySlot});
        });
        branches.push_back({start,uint32_t(nodes.size())-start});
        instances+=request.capacity;
    }
    const size_t extra=total-graph.size();
    if (extra>std::numeric_limits<ObjectId>::max()-authored.lastId)
        throw std::overflow_error("No object IDs left for play reserves");
    charge(sizeof(PlayInstance)+sizeof(uint64_t),instances);
    charge(sizeof(uint32_t),total);
    charge(sizeof(uint32_t),extra);
    pool.copySources.reserve(extra);
    if (extra) {
        // The extra document also needs ordinary object rows and names.
        // Their immutable field, body and asset blocks remain shared.
        for (uint32_t i=0;i<graph.size();++i)
            if (offsets[i]==ordinarySlot) charge(sizeof(Object)+authored.objects[i].name.size()+1);
    }

    state.flags.resize(total);
    state.affected.reserve(total);
    state.version=1;
    state.hidden=uint32_t(instances);
    pool.instances.reserve(instances);
    pool.activated.resize(instances);
    pool.members.resize(total,ordinarySlot);
    auto& output=pool.scene;
    if (extra) {
        output.lastId=authored.lastId;
        output.physics=authored.physics;
        output.environment=authored.environment;
        output.objects.reserve(total);
        output.objects.insert(output.objects.end(),authored.objects.begin(),authored.objects.end());
    }
    for (size_t group=0;group<sorted.size();++group) {
        const auto [root,capacity]=sorted[group];
        const auto [start,width]=branches[group];
        for (uint32_t index=0;index<capacity;++index) {
            const auto firstSlot=index ? uint32_t(output.objects.size()) : root.slot;
            const auto instance=uint32_t(pool.instances.size());
            pool.instances.push_back({ids[root.slot],firstSlot,index});
            const ObjectId first=index ? output.lastId+1 : ids[root.slot];
            for (uint32_t i=0;i<width;++i) {
                if (!((firstSlot+i)&255) && cancel.stop_requested())
                    throw std::runtime_error("Level preparation cancelled");
                const auto [source,parent]=nodes[start+i];
                const auto slot=index ? firstSlot+i : source;
                pool.members[slot]=instance;
                state.flags[slot]=i ? hiddenAncestor : hiddenSelf;
                state.affected.push_back(slot);
                if (!index) continue;
                pool.copySources.push_back(source);
                auto copy=authored.objects[source];
                copy.transform.id=first+i;
                copy.transform.parent=i ? first+parent : 0;
                const auto replace=[&](ObjectId id) {
                    const auto address=offsets[graph.find(id).slot];
                    return address>=start && address<start+width ? first+(address-start) : id;
                };
                copy.scriptFields=copy.scriptFields.mapReferences(replace);
                copy.body=copy.body.mapReferences(replace);
                output.objects.push_back(std::move(copy));
            }
            if (index) output.lastId+=width;
        }
    }
    // A population of singletons can borrow the ordinary graph scratch.
    // In both paths this is the last operation that can fail before play.
    if (cancel.stop_requested()) throw std::runtime_error("Level preparation cancelled");
    // A one-shot level can promote the graph compiled from its source.
    if (!extra) return graphStorage ? nullptr : editing->forkPlay();
    return output.compile(graph.ids.get_allocator().resource());
}

} // namespace cosmic::scene
