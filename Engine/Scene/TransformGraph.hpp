#pragma once

#include <glm/mat4x4.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace cosmic { class WorkBatch; }
namespace cosmic::scene {

// Persistent IDs belong to the authoring document. Zero denotes no parent.
// Entity values are valid only in the particular compiled world that issued
// them. Rebuilding topology or entering play creates a new generation.
using ObjectId = uint64_t;
class SlotSet;

struct Entity {
    uint64_t generation{};
    uint32_t slot{};
    bool operator==(const Entity&) const = default;
    explicit operator bool() const noexcept { return generation != 0; }
};

struct Transform {
    ObjectId id{}, parent{};
    glm::mat4 local{1};
};

struct TransformEdit {
    Entity entity;
    std::optional<glm::mat4> local;
    // Leave empty to preserve the parent. Entity{} explicitly detaches.
    std::optional<Entity> parent;
};

// Owner-thread graph. Local changes and reparenting are committed
// in batches. The final hierarchy must be acyclic, independent of edit order.
// Traversals are iterative and use preallocated storage even for a deep chain.
class TransformGraph final {
public:
    explicit TransformGraph(std::span<const Transform> objects,
                            std::pmr::memory_resource* memory = std::pmr::get_default_resource(),
                            uint32_t reserveSlots = 0);
    TransformGraph(const TransformGraph&) = delete;
    TransformGraph& operator=(const TransformGraph&) = delete;

    uint64_t generation() const noexcept { return token; }
    uint64_t revision() const noexcept { return version; }
    // Local transforms usually change every frame. Controller ownership
    // changes only when a parent changes within this generation.
    uint64_t hierarchyRevision() const noexcept { return lastReparent; }
    uint32_t size() const noexcept { return uint32_t(ids.size()); }
    bool allRoots() const noexcept { return roots==size(); }
    bool contains(Entity entity) const noexcept;
    Entity find(ObjectId id) const noexcept; // Empty if missing.
    Entity at(uint32_t slot) const; // Same order as the constructor input.
    ObjectId id(Entity entity) const;
    Entity parent(Entity entity) const;
    std::vector<uint32_t> subtree(Entity entity) const; // Owned slots for structural edits.
    // Disjoint pieces for a parallel read. Only a sole root can be
    // enumerated in storage order. All other branches retain DFS order.
    // The graph must remain unchanged from partition through join.
    class SubtreePart {
        friend class TransformGraph;
        Entity root;
        uint64_t revision{};
        uint32_t first{},count{};
        bool linear{};
    public:
        uint32_t size() const noexcept { return count; }
    };
    uint32_t partition(Entity entity, std::span<SubtreePart> parts, uint32_t minimum) const;

    template<class Visitor>
    void visitPart(const SubtreePart& part, Visitor&& visit) const {
        if (part.revision!=version || !contains(part.root))
            throw std::invalid_argument("Stale scene partition");
        auto slot=part.first;
        for (auto i=part.count;i;--i) {
            visit(slot);
            if (i!=1) slot=part.linear ? slot+1 : nextInBranch(part.root.slot,slot);
        }
    }

    // Depth-first read of a borrowed branch. Do not edit the graph in
    // the visitor. Follow parent links back up rather than storing a stack.
    template<class Visitor>
    void visitSubtree(Entity entity, Visitor&& visit) const {
        const auto root=require(entity);
        for (auto slot=root; slot!=none; slot=nextInBranch(root,slot)) visit(slot);
    }
    const glm::mat4& local(Entity entity) const;
    const glm::mat4& world(Entity entity) const;

    // Throws before changing any published state if validation fails. An
    // empty batch leaves the revision and the previous change list intact.
    void apply(std::span<const TransformEdit> batch, std::optional<uint64_t> expectedRevision = {},
               WorkBatch* workers = nullptr);

    // Borrowed until the next successful edit. Includes the affected
    // descendants, once each, even if a recomputed matrix is identical.
    std::span<const uint32_t> affected() const noexcept { return published; }
    // Visit every affected slot after an earlier revision of this
    // generation. A slot can recur across ticks. False means a complete
    // snapshot is needed and the visitor has not been called.
    template<class Visitor>
    bool visitAffectedSince(uint64_t before, Visitor&& visit) const {
        if (before == version) return true;
        if (before > version || version-before > recent.size()+1) return false;
        for (auto rev=before+1; rev<version; ++rev)
            if (recent[rev%recent.size()].count==none) return false;
        for (auto rev=before+1; rev<version; ++rev) {
            const auto& tick=recent[rev%recent.size()];
            for (uint32_t i=0;i<tick.count;++i) visit(tick.slots[i]);
        }
        for (auto slot : published) visit(slot);
        return true;
    }
    // Same slot order for the lifetime of this generation. Batch readers
    // can validate the generation once, then gather a set of known slots.
    std::span<const ObjectId> objectIds() const noexcept { return ids; }
    std::span<const glm::mat4> localMatrices() const noexcept { return locals; }
    std::span<const glm::mat4> matrices() const noexcept { return worlds; }

private:
    static constexpr uint32_t none = UINT32_MAX;
    struct Links { uint32_t parent = none, first = none, previous = none, next = none; };
    enum class State : uint8_t { Clean, Pending, Visiting, Ready };
    struct Visit { uint32_t edit = none; State state{}; };

    friend class Session;
    friend struct PoseStream;
    friend class PoseBindings;
    enum class Write : uint8_t { Skip, Compare, Replace };
    template<class Select, class Load>
    uint32_t applyRows(std::span<const uint32_t> rowBySlot, Select&& select, Load&& load, WorkBatch* workers);
    explicit TransformGraph(std::pmr::memory_resource& memory);
    std::unique_ptr<TransformGraph> forkPlay();
    void exchangeScratch(TransformGraph& other) noexcept;

    uint64_t token;
    uint32_t capacity{};
    void insertRows(const SlotSet& rows, std::span<const Transform> items);
    void eraseRows(const SlotSet& rows);
    void changeGroup(const Transform& root, std::span<const Transform> children, bool adding);
    void finishMembership(uint64_t fresh) noexcept;
    uint64_t version{};
    // At 120 Hz, seven old sparse lists plus the current one cover a
    // 15 Hz view. Larger edits retain the normal full-snapshot fallback.
    struct Changes {
        std::array<uint32_t,32> slots;
        uint32_t count=none;
    };
    std::array<Changes,7> recent;
    void publishChanges() noexcept;
    // Only the current play graph needs to propagate a parent change to
    // inherited properties. Pure movement needs no second scan of the edits.
    uint64_t lastReparent{};
    uint32_t backEdges{}; // Nonzero when input order is not parent-first.
    uint32_t roots{};
    // attach() prepends. A graph loaded in slot order has descending
    // sibling chains. Count only adjacent pairs that violate that order.
    uint32_t unorderedPairs{};
    bool layered{}; // Depth ranges require a join between successive levels.
    std::pmr::vector<ObjectId> ids;
    std::pmr::vector<uint32_t> ordered;
    std::pmr::vector<Links> links;
    std::pmr::vector<glm::mat4> locals, worlds, staged;
    std::pmr::vector<Visit> visits;
    std::pmr::vector<uint32_t> pending, published, path, boundaries, traversal;

    uint32_t nextInBranch(uint32_t root,uint32_t slot) const noexcept {
        if (links[slot].first!=none) return links[slot].first;
        while (slot!=root && links[slot].next==none) slot=links[slot].parent;
        return slot==root ? none : links[slot].next;
    }
    uint32_t require(Entity entity) const;
    void detach(uint32_t slot) noexcept;
    void attach(uint32_t slot, uint32_t parent) noexcept;
    void include(uint32_t slot);
    bool applyRoots(std::span<const TransformEdit> batch);
    void evaluate(std::span<const TransformEdit> batch);
    void compileRanges();
    bool compileLayers();
    template<class Process>
    void orderedRanges(WorkBatch* workers,Process&& process);
    template<bool allRootsMoving>
    void evaluateOrdered(std::span<const TransformEdit> batch, WorkBatch* workers);
    void clearScratch() noexcept;
};

} // namespace cosmic::scene
