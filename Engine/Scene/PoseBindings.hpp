#pragma once

#include <Scene/TransformGraph.hpp>
#include <glm/vec3.hpp>

namespace cosmic::scene {
class Session;

// Maps gameplay rows to local transforms for one compiled world. The owner
// freezes the source for publication and retains all storage. A row is a
// display slot. Its nonzero actor ID is supplied by the game, never inferred
// from the slot or persisted as an engine entity handle.
class PoseBindings final {
public:
    struct Binding { uint32_t row; ObjectId actor; Entity target; };
    struct Translation { ObjectId actor; glm::vec3 local; };
    struct Matrix { ObjectId actor; glm::mat4 local; };
    struct Stamp {
        uint64_t binding, generation, revision;
        bool operator==(const Stamp&) const = default;
    };

    // Each mapped row and each target must be unique. Unmapped rows are
    // ignored. The initial actors already own their indicated targets.
    PoseBindings(const TransformGraph& graph, uint32_t rowCount, std::span<const Binding> bindings);
    PoseBindings(const PoseBindings&) = delete;
    PoseBindings& operator=(const PoseBindings&) = delete;
    Stamp stamp(const TransformGraph& graph) const;
    ObjectId published(uint32_t row) const;
    // Keep the last published ID until a successful commit. A replacement
    // invalidates all previously issued stamps, even if an ID is reused.
    void replace(uint32_t row, ObjectId expected, ObjectId next);

    // Return the number of source rows changed, including actor changes at
    // identical poses. A rejected packet leaves the graph, previous change
    // list and visible IDs intact. Translations preserve the local basis.
    uint32_t publish(TransformGraph& graph, Stamp expected, std::span<const Translation> values,
                     WorkBatch* workers = nullptr);
    uint32_t publish(TransformGraph& graph, Stamp expected, std::span<const Matrix> values,
                     WorkBatch* workers = nullptr);
    uint32_t publish(Session& play, Stamp expected, std::span<const Translation> values,
                     WorkBatch* workers = nullptr);
    uint32_t publish(Session& play, Stamp expected, std::span<const Matrix> values,
                     WorkBatch* workers = nullptr);
    uint64_t reservedBytes() const noexcept;

private:
    struct Row {
        ObjectId expected{}, visible{};
        uint32_t target{};
        bool pending{};
    };
    uint64_t token, generation;
    std::vector<Row> rows;
    std::vector<uint32_t> active, bySlot, replacements;
    std::vector<TransformEdit> edits;
    template<class T>
    uint32_t submit(TransformGraph& graph, Stamp expected, std::span<const T> values, WorkBatch* workers);
};
} // namespace cosmic::scene
