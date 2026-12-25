#pragma once

#include <Renderer/RenderScene.hpp>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>

namespace cosmic::streaming {

// Results belong to one camera. A topology mismatch invalidates packet
// numbers. Visibility toggles and cuts invalidate the projected footprint.
struct Feedback {
    CameraPose camera{};
    uint64_t scene{}, topology{};
    uint32_t samples{};
    float pixels{};
    std::vector<float> weights, finest;
    // Keep counters instantaneous while selecting from a short camera-local
    // estimate. x measures the tail deficit and y the mip-zero contribution.
    std::vector<glm::vec2> estimate;
    uint32_t observations{};
    uint64_t visibility{};
    glm::vec4 viewport{0,0,1,1};
    void integrate(const CameraPose& pose, bool reset);
    bool applies(const RenderScene& world, const View& view) const;
};

// One physical destination stays unpublished while its rows arrive. At
// no point can a logical layer name an incomplete texture or an evicted
// slot still used by a sibling view in the same submission group.
class TextureQueue {
public:
    TextureQueue(const TextureSource& source, uint32_t layers, uint32_t baseSide, uint32_t mapSide,
                 std::span<const uint32_t> working={},uint32_t arrayLimit=UINT32_MAX);
    TextureQueue(const TextureQueue&) = delete;
    TextureQueue& operator=(const TextureQueue&) = delete;

    struct Relocation {
        uint32_t dropFull = UINT32_MAX, dropHalf = UINT32_MAX; // Logical layers
        uint32_t restoreFrom = UINT32_MAX; // Complete a base upload with a half slot
        uint32_t saveFrom = UINT32_MAX, saveTo = UINT32_MAX; // Copy mip 1 onward before retiring a full slot
        bool operator==(const Relocation&) const = default;
    };

    struct Chunk {
        uint32_t layer{}, slot{}, row{}, rows{};
        bool color{};
        std::span<const uint8_t> bytes;
        uint64_t offset{}; // Within one encoded chain. Raw transfers use row and rows.
        bool half{};
        uint64_t ticket{};
        Relocation moves; // Only the last chunk may alter another slot.
        size_t mapBytes{}; // Surface bytes appended to the last color transfer.
        explicit operator bool() const { return !bytes.empty(); }
    };

    void validate(std::span<const SceneMaterial> materials, std::span<const TextureHint> hints) const;
    void resetPriorities(bool interactive = false);
    void observe(RenderScene& scene, const View& view, uint32_t width, uint32_t height,
                 const Feedback* feedback = nullptr);
    void request(uint32_t layer, float score);
    void select();
    void waitForRead(); // Blocking capture only. Re-evaluates demand after I/O.
    // Staging is idempotent until the queue submission succeeds.
    Chunk stage() const;
    bool submitted(const Chunk& chunk);
    void retryFailed();
    void readPinned(uint32_t slot, std::span<uint8_t> color, std::span<uint8_t> surface) const;

    void readCoverage(uint32_t slot, std::span<uint8_t> alpha) const;
    uint64_t imageBytes(uint32_t side) const;
    bool compressed() const { return input.encoding == TextureEncoding::BC7; }

    uint32_t nativeCount() const { return info.layers-uint32_t(rank.size()); }
    const TextureSource& source() const { return input; }
    const TextureStats& stats() const { return info; }
    TextureDetail detail(uint32_t layer) const;
    bool resident(uint32_t layer) const { return detail(layer) == TextureDetail::Full; }
    bool changedSince(uint32_t layer, uint64_t revision) const;
    std::span<const float> mapping() const { return gpu; }

private:
    struct Layer {
        float score{}, fineScore{};
        uint32_t slot = UINT32_MAX;
        bool pinned{}, failed{}, prefetch{};
        TextureDetail held{}, wanted{};
        uint64_t changed{};
    };
    void worker(std::stop_token stop);
    void finishRead();
    void discard();
    void updateStats();
    enum class Portion { Full, Half, Base };
    Portion nextPortion(uint32_t layer) const;
    uint32_t nextLayer() const;
    void read(uint32_t layer);
    void fetch(uint32_t layer, Portion portion);
    size_t imageSize(uint32_t side, Portion portion) const;
    size_t transferSize() const;
    uint32_t victim(TextureDetail pool) const;
    Relocation plan() const;
    void promote(const Relocation& moves);

    TextureSource input;
    TextureStats info;
    std::vector<Layer> state;
    std::vector<float> gpu;
    std::vector<uint32_t> rank, owners, halfOwners;
    uint32_t transfer = UINT32_MAX, destination = UINT32_MAX;
    size_t cursor{};
    uint64_t ticket{};
    Portion portion{};
    bool ready{}, progressive{};

    // The worker writes only the scratch pair. Layer priorities, upload
    // cursors and residency change on the render thread.
    std::vector<uint8_t> pixels;
    std::mutex guard;
    std::condition_variable_any event;
    uint32_t job = UINT32_MAX;
    std::exception_ptr failure;
    bool complete{};
    std::jthread thread; // Destroyed first, joins before the source and scratch storage disappear.
};

// Submission ages are local to a viewport. If it skipped renders while
// a different camera streamed materials, its first new observation is
// still age zero. A rejected render must not advance any ages.
class TextureHistory {
public:
    std::span<const uint8_t> prepare(const TextureQueue* stream, uint64_t previous, bool history);
    void submitted() { committed.swap(pending); }
    // The native stationary resolve averages at most 64 contributions.
    static constexpr uint8_t stable = 64;

private:
    std::vector<uint8_t> committed, pending;
};

} // namespace cosmic::streaming
