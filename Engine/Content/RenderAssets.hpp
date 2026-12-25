#pragma once

#include <Content/CharacterScene.hpp>
#include <Content/TexturePolicy.hpp>
#include <Content/ModelInteraction.hpp>
#include <Scene/Publication.hpp>

#include <chrono>
#include <exception>

namespace cosmic::content {

enum class ReloadState { Replaced, Patched, Unchanged, Stale, Failed };
struct ReloadResult {
    uint64_t request{};
    ReloadState state = ReloadState::Failed;
    std::chrono::nanoseconds preparation{}, installation{};
    uint64_t patchedBytes{}; // Working RGBA layers
    uint64_t patchedNativeBytes{}; // Original resolution, all transferred mips
    uint32_t patchedLayers{};
    LoadStats stats;
    std::exception_ptr error;
};

// One owner thread, one accepted library, one live target.
// The session must outlive the binding. Game scripts and the simulation
// graph never cross to the worker. Use between logical frames only.
class RenderAssets final {
public:
    // The animation being played is part of the game simulation. Reloads
    // may replace skins and artwork while preserving its exact rig and clips.
    struct Animation {
        CharacterPtr asset;
        std::vector<scene::AssetId> controllers;
        std::filesystem::path motionFile; // Empty for an editable source library.
        uint32_t slots{};
        uint64_t motionLimitBytes{};
        CharacterBudget budget;
    };
    RenderAssets(scene::Session& session, scene::Revision expected, std::filesystem::path file,
                 unsigned workers = 4, LibraryPtr initial = {},std::span<const scene::AssetId> motion = {},
                 TexturePolicy textures={},std::optional<Animation> animation={});
    ~RenderAssets();
    RenderAssets(const RenderAssets&) = delete;
    RenderAssets& operator=(const RenderAssets&) = delete;

    const Library& library() const noexcept;
    // Initial renderer construction borrows these spans. After it returns,
    // free the extra upload copy with releaseUpload(). Future replacements
    // own and release their own temporary streams.
    cosmic::Geometry geometry() const &;
    void releaseUpload() noexcept;
    RenderScene& target() noexcept;
    std::optional<NodeHit> interact(const NodeRay& query,const scene::Session& scene) const;
    // Borrowed only until the next successful replacement.
    CharacterScene* character() noexcept;
    std::span<const PointLight> lights() const noexcept;
    std::span<const ParticleSource> particles() const noexcept;
    ExtractionStats publish(WorkBatch* workers = nullptr);
    // Detached play worlds share the immutable catalog with the original.
    // The session is borrowed only for this publication.
    ExtractionStats publish(const scene::Session& current, WorkBatch* workers = nullptr);

    // Repeated requests replace the pending one and cancel obsolete work.
    // Only the latest request produces a result. A new play generation or
    // an intervening edit makes the prepared result stale.
    uint64_t requestReload();
    // Stage a different recipe or pack under the same binding checks. It
    // becomes the source of future reloads only when the owner accepts it,
    // including the case where the visible payload is unchanged.
    uint64_t requestLibrary(std::filesystem::path file);
    bool pending() const noexcept;
    // No disk reads or waits for the loader. Patched preserves instances
    // and updates pixels. Replaced installs a new model at the blocking
    // level-load boundary and expires instance handles. In both cases
    // publish the current poses before rendering. DeviceLost propagates.
    // A managed crossing can replace the active scene between requests.
    // The borrow is used for validation and publication on this call only.
    std::optional<ReloadResult> poll(Renderer& renderer,const scene::Session* current=nullptr);
    // For offline capture only. Wait for the latest CPU job and commit
    // on this frame. Returns empty on timeout or with no pending request.
    // A timeout leaves the job pending. GPU install time is separate.
    std::optional<ReloadResult> waitForReload(Renderer& renderer, std::chrono::milliseconds timeout,
                                              const scene::Session* current=nullptr);

private:
    std::optional<ReloadResult> collect(Renderer& renderer, std::chrono::milliseconds timeout,
                                         const scene::Session* active);
    struct State;
    std::unique_ptr<State> state;
};

} // namespace cosmic::content
