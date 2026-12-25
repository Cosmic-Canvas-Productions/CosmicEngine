#pragma once

#include <Content/LevelView.hpp>
#include <Core/JobScheduler.hpp>
#include <Core/WorkBatch.hpp>

#include <atomic>
#include <mutex>
#include <optional>

namespace cosmic::managed {

// One pack per player. The game loop owns publication and the renderer.
// Requests may finish or be abandoned on another thread, after the player
// has gone away. Neither a scene nor a graphics pointer escapes into them.
class PlayerStream final {
    // The request owns its upload. A render step may borrow it for that
    // frame only. Neither supersession nor cancellation can pin a level in
    // the mailbox, even when the owner stops pumping or shuts down.
    struct Pending {
        content::LevelUpload upload;
        std::weak_ptr<const content::LevelAssets> source;
        std::stop_token cancel;
        std::atomic<bool> analysed{};
        bool finished{}; // owner only
        Pending(const content::LevelAssetsPtr& next, const content::LevelAssetsPtr& active,
                uint64_t limit, std::stop_token stop,const content::IndexedMotion* motion,content::MotionView::Slots moving,
                content::TexturePolicy textures)
            : upload(next,limit,stop,motion,moving,textures), source(active), cancel(stop) {}
    };
    struct Readers {
        JobScheduler scheduler;
        WorkBatch workers, background;
        std::mutex gate;
        uint64_t epoch{};
        std::weak_ptr<Pending> pending;
        explicit Readers(unsigned concurrency)
            : scheduler(concurrency), workers(scheduler,JobPriority::Normal),
              background(scheduler,JobPriority::Background) {}
        content::LevelAssetsPtr read(const content::StreamPack& pack, const scene::Document& scene,
                                    const content::LevelAssetsPtr& previous, std::stop_token cancel,
                                    bool speculative = false);
    };

public:
    class Request final {
        friend class PlayerStream;
        content::StreamPack pack;
        std::shared_ptr<Readers> readers;
        std::shared_ptr<const content::IndexedMotion> animation;
        std::shared_ptr<const scene::MotionPlan> moving;
        content::TexturePolicy textures;
        uint64_t motionBytes;
        uint32_t slots;
        content::LevelAssetsPtr source, next;
        uint64_t payloadLimit, uploadLimit;
        SurfacePlan surfaces;
        content::StreamUsage usage;
        uint32_t restoring;
        bool render, replace{}, ready{};
        uint64_t epoch{};
        std::shared_ptr<Pending> pending;

    public:
        Request(const PlayerStream& player, uint64_t limit);
        uint64_t prepare(const scene::Document& scene, std::stop_token cancel);
    };

    PlayerStream(scene::Session& scene, content::StreamPack store, uint64_t stagingLimit,
                 uint64_t deviceLimit, uint64_t preloadLimit, unsigned workers, uint32_t resumeOrdinal,
                 std::span<const uint8_t> routes={},std::shared_ptr<const content::CharacterMotion> sourceRig={},
                 uint32_t reserve=0);
    uint32_t configureAnimation(const scene::Document& scene,std::span<const scene::AssetId> controllers,
                                uint32_t capacity,uint64_t solverBytes);
    void configureMotion(const scene::Session& scene,content::MotionView::Slots plan);
    bool animated() const noexcept { return bool(rig); }
    uint32_t slots() const noexcept { return characterSlots; }
    // A fixed binding has no level reads in flight. Material lights
    // can still own the geometry pages after dropping the selection.
    uint64_t payloadBytes() const noexcept { return active ? active->usage().residentBytes : pack.activeBytes(); }
    std::span<const content::ImageLight> imageLights() const noexcept {
        if (active) return active->imageLights();
        return fixedLights;
    }
    const content::StreamPack& store() const noexcept { return pack; }
    uint64_t deviceLimit() const noexcept { return gpuLimit; }

    // Inspect an exported game without running scripts or creating Vulkan.
    void inspect(const scene::Session& scene, uint32_t ordinal, std::optional<content::LevelUpload>& staged);
    void finishInspection(uint32_t count) const;
    bool reduce(const scene::Session& scene);
    content::LevelUpload initial() const;
    void attach(Renderer& renderer, const scene::Session& scene, content::LevelUpload& first, bool diagnostics, const char* capture);
    void detach() noexcept;
    void pump(uint64_t frame);
    void commit(const scene::Session& scene, Request& request);
    content::LevelView& binding();
    void checkDevice() const;

private:
    content::StreamPack pack;
    std::vector<uint8_t> routes;
    std::shared_ptr<Readers> readers;
    std::shared_ptr<const content::CharacterMotion> rig;
    std::shared_ptr<const content::IndexedMotion> animation;
    std::shared_ptr<const scene::MotionPlan> moving=std::make_shared<const scene::MotionPlan>();
    uint32_t characterSlots;
    content::LevelAssetsPtr active;
    std::vector<content::ImageLight> fixedLights;
    const uint64_t uploadLimit, gpuLimit;
    const content::TexturePolicy textures; // Entry scene configures the shared pool for every level.
    std::optional<content::LevelView> view;
    std::optional<content::LevelUpload> restoredUpload;
    uint32_t restoring;
    Renderer* device{};
    bool reporting{}, warmed{}, hasCandidate{};
    uint64_t lastPump{UINT64_MAX};
    std::exception_ptr terminal;
    content::LevelAssetsPtr selectFirst(const scene::Session& scene) const;
    void report(const content::StreamUsage& usage, uint64_t upload, double milliseconds) const noexcept;
};

} // namespace cosmic::managed
