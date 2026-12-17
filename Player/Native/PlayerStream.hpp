#pragma once

#include <Content/LevelView.hpp>
#include <Core/JobScheduler.hpp>
#include <Core/WorkBatch.hpp>

#include <optional>

namespace cosmic::managed {

// One pack per player. The game loop owns publication and the renderer.
// Requests may finish or be abandoned on another thread, after the player
// has gone away. Neither a scene nor a graphics pointer escapes into them.
class PlayerStream final {
    struct Readers {
        JobScheduler scheduler;
        WorkBatch workers, background;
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
        content::LevelAssetsPtr source, next;
        uint64_t payloadLimit, uploadLimit;
        SurfacePlan surfaces;
        content::StreamUsage usage;
        uint32_t restoring;
        bool render, replace{}, ready{};
        std::optional<content::LevelUpload> upload;

    public:
        Request(const PlayerStream& player, uint64_t limit);
        uint64_t prepare(const scene::Document& scene, std::stop_token cancel);
    };

    PlayerStream(scene::Session& scene, content::StreamPack store, uint64_t stagingLimit,
                 uint64_t deviceLimit, uint64_t preloadLimit, unsigned workers, uint32_t resumeOrdinal);
    uint64_t payloadBytes() const noexcept { return active ? active->usage().residentBytes : 0; }
    const content::StreamPack& store() const noexcept { return pack; }
    uint64_t deviceLimit() const noexcept { return gpuLimit; }

    // Inspect an exported game without running scripts or creating Vulkan.
    void inspect(const scene::Session& scene, uint32_t ordinal, std::optional<content::LevelUpload>& staged);
    void finishInspection(uint32_t count) const;
    bool reduce(const scene::Session& scene);
    content::LevelUpload initial() const;
    void attach(Renderer& renderer, const scene::Session& scene, content::LevelUpload& first, bool diagnostics);
    void detach() noexcept;
    void commit(const scene::Session& scene, Request& request);
    content::LevelView& binding();
    void checkDevice() const;

private:
    content::StreamPack pack;
    std::shared_ptr<Readers> readers;
    content::LevelAssetsPtr active;
    const uint64_t uploadLimit, gpuLimit;
    std::optional<content::LevelView> view;
    std::optional<content::LevelUpload> restoredUpload;
    uint32_t restoring;
    Renderer* device{};
    bool reporting{}, warmed{};
    std::exception_ptr terminal;
    content::LevelAssetsPtr selectFirst(const scene::Session& scene) const;
    void report(const content::StreamUsage& usage, uint64_t upload, double milliseconds) const noexcept;
};

} // namespace cosmic::managed
