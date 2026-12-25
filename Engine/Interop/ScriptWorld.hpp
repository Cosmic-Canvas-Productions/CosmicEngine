#pragma once

#include "ScriptABI.h"
#include "Gameplay.hpp"
#include <Core/Actions.hpp>
#include <Core/Diagnostics.hpp>
#include <Core/FrameScheduler.hpp>
#include <Core/WorkBatch.hpp>
#include <Scene/Level.hpp>

#include <memory>
#include <memory_resource>
#include <stop_token>

namespace cosmic::managed {

// One runtime per play session. The caller owns the scheduler, managed
// callback lifetime and session. The same driver accepts wall-clock ticks
// from Application or exact ticks from the headless scene tools.
class ScriptWorld final {
public:
    ScriptWorld(scene::Session& scene, CosmicDispatch callback, void* context, uint32_t workerLimit,
                DiagnosticLog* diagnostics = nullptr, std::span<const CosmicPoolRule> rules = {});
    static std::vector<scene::PlayReserve> plan(const scene::Session& scene,
                                                std::span<const CosmicPoolRule> rules);
    ScriptWorld(const ScriptWorld&) = delete;
    ScriptWorld& operator=(const ScriptWorld&) = delete;

    // Only the normal constructor and start() enter play. An incoming level
    // is already running internally. Its rows and jobs can be prepared on a
    // worker while no callback or diagnostic sink is bound.
    ScriptWorld(scene::LevelLoad& prepared, uint32_t workerLimit, std::pmr::memory_resource& storage,
                std::stop_token cancel = {});
    CosmicLevelInputs levelInputs(std::stop_token cancel = {});
    // Continue only the last committed hold mask across a live crossing.
    // Pulses and button edges belong to exactly one gameplay tick.
    uint64_t heldButtons() const noexcept { return previousButtons; }
    void activate(CosmicDispatch callback, void* context, DiagnosticLog& diagnostics, uint64_t held);
    void start();
    // Optional sample is a cleared record supplied by the owning driver.
    void fixedUpdate(FixedTime time, CosmicInput input, ActionSample buttons = {}, CosmicTickSample* sample = nullptr);
    // Always call stop after a successful start, including on failure.
    // Destruction must never invoke user code on the CLR finalizer thread.
    void stop(scene::Session::RetiredWorld* retired = nullptr);

private:
    ScriptWorld(scene::Session& scene, uint32_t limit, std::pmr::memory_resource& memory);
    scene::Session& session;
    Gameplay gameplay{session};
    std::pmr::memory_resource* const storage;
    CosmicDispatch dispatch{};
    void* context{};
    DiagnosticLog* log{};
    struct Journal;
    const scene::Revision authored;
    const uint32_t workerLimit;
    std::vector<scene::PlayReserve> reserves;
    std::pmr::vector<CosmicSpawnEntry> spawns{storage};
    std::pmr::vector<uint32_t> membership{storage};
    uint64_t generation{};
    uint64_t previousButtons{};
    FixedTime last{};
    std::pmr::vector<uint32_t> slots{storage};
    uint32_t writable{};
    // Each opted-in driver chooses a mandatory set and publishes a
    // per-tick write mask. Read-only reference rows are always refreshed.
    std::pmr::vector<uint64_t> scripted{storage};
    std::pmr::vector<uint64_t> changed{storage};
    std::pmr::vector<uint32_t> rowBySlot{storage};
    uint64_t rowRevision{}, displayRevision{};
    uint32_t tracking{};
    bool reuseRows{}, preparedRows{}, stopHeader{}, everyCommit{}, idleFixed{};
    std::pmr::vector<CosmicRow> rows{storage};
    std::pmr::vector<CosmicRowVisibility> visibility{storage};
    std::pmr::vector<scene::VisibilityEdit> displayEdits{storage};
    std::pmr::vector<CosmicBinding> bindings{storage};
    std::pmr::vector<CosmicField> fields{storage};
    std::pmr::vector<CosmicInitialBody> bodies{storage};
    std::pmr::vector<scene::TransformEdit> edits{storage};
    std::unique_ptr<WorkBatch> workers;

    void prepareRows(std::stop_token cancel = {});
    void startPrepared(uint64_t held);
    void invoke(uint32_t phase, CosmicInput input, ActionState buttons = {}, CosmicTickSample* sample = nullptr);
};

} // namespace cosmic::managed
