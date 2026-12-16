#pragma once

#include "Runtime.h"
#include "GameView.hpp"
#include "ScriptWorld.hpp"
#include "TickProfiler.hpp"

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <stop_token>
#include <utility>

namespace cosmic::managed {

// One scheduler and callback binding per play generation. Only a
// private world owns its scene. The ordinary first generation borrows
// the edit document. A direct restore can own the very first generation.
struct Play final {
    std::unique_ptr<scene::LevelLoad> level;
    scene::Session::RetiredWorld retired;
    TrackingResource tables;
    ScriptWorld scripts;
    FrameScheduler loop{{{120,12},1}};
    FrameCallbacks callbacks;
    TickProfiler* profiler{};
    CosmicInput input{};
    ActionSample buttons{};

    Play(scene::Session& scene, CosmicDispatch callback, void* user, uint32_t limit, DiagnosticLog& log,
         TickProfiler& capture, std::span<const CosmicPoolRule> pools)
        : scripts(scene,callback,user,limit,&log,pools), profiler(&capture) {
        bindClock();
    }

    Play(std::unique_ptr<scene::LevelLoad> prepared, uint32_t limit, size_t tableLimit, std::stop_token cancel)
        : level(std::move(prepared)), tables(tableLimit), scripts(*level,limit,tables,cancel) {
        bindClock();
    }

    void advance(uint32_t count, CosmicInput axes, ActionSample actions) {
        input = axes;
        buttons = actions;
        for (uint32_t i = 0; i < count; ++i) (void)loop.advance({},callbacks);
    }

private:
    void bindClock() {
        callbacks.fixedUpdate = [this](const FixedTime& time) {
            scripts.fixedUpdate(time,input,buttons,profiler->begin());
            buttons.pulses = 0;
        };
        callbacks.render = [](const FrameTime&) { return FrameResult::Complete; };
    }
};

// The only data shared with a running world is its immutable catalog.
// Neither cancellation nor handle destruction touches the runtime.
class PreparedPlay final {
    const uint32_t workers;
    const size_t tableLimit;
    const uint64_t assets;
    bool requireView{};
    std::stop_source cancellation;
    std::unique_ptr<scene::LevelLoad> pending;
    std::unique_ptr<Play> candidate;
    bool consumed{};

    void check() const {
        if (cancellation.stop_requested()) throw std::runtime_error("Level preparation cancelled");
    }

public:
    PreparedPlay(const scene::Session& active, uint32_t limit, uint64_t payload, const CosmicLevelLimits* budget)
        : workers(limit), tableLimit(budget ? budget->scriptBytes : 256u*1024*1024), assets(payload) {
        scene::LevelLimits maximum;
        if (budget) {
            if (budget->flags & ~uint32_t(COSMIC_LEVEL_GAME_VIEW|COSMIC_LEVEL_INITIAL))
                throw std::invalid_argument("Invalid level limits");
            requireView=(budget->flags & COSMIC_LEVEL_GAME_VIEW)!=0;
            if (payload>budget->assetBytes) throw std::length_error("Shared assets exceed the level budget");
            maximum={budget->inputBytes,budget->parserBytes,budget->documentBytes,budget->graphBytes,
                     budget->reserveBytes,budget->objects};
        }
        using Origin=scene::LevelLoad::Origin;
        const auto source=budget && (budget->flags&COSMIC_LEVEL_INITIAL) ? Origin::Editing : Origin::Playing;
        pending=std::make_unique<scene::LevelLoad>(active,active.revision(),maximum,source);
    }

    void cancel() noexcept { cancellation.request_stop(); }
    std::stop_token token() const noexcept { return cancellation.get_token(); }

    CosmicLevelInfo prepare(std::string_view input, std::span<const scene::ScriptRule> schema,
                            std::span<const CosmicPoolRule> pools) {
        check();
        if (!pending) throw std::logic_error("Level preparation already attempted");
        auto stage=std::move(pending);
        const auto token=cancellation.get_token();
        stage->prepare(input,schema,token);
        const auto requests=ScriptWorld::plan(stage->candidate(),pools);
        stage->prime(requests,token);
        if (requireView) (void)playerCamera(stage->world().document());
        auto next=std::make_unique<Play>(std::move(stage),workers,tableLimit,token);
        check();
        const auto& cost=next->level->cost();
        const auto peak=next->tables.stats().peakBytes;
        candidate=std::move(next);
        return {cost.inputBytes,cost.parserPeak,cost.documentBytes,cost.graphBytes,cost.graphPeak,
                cost.reserveBytes,cost.indexBytes,peak,assets,cost.authored,cost.objects,cost.bodies,cost.instances};
    }

    const scene::Document& document() const {
        check();
        if (consumed || !candidate) throw std::invalid_argument("No prepared level");
        return candidate->level->world().document();
    }

    CosmicLevelInputs inputs() {
        check();
        if (consumed || !candidate) throw std::invalid_argument("No prepared level inputs");
        return candidate->scripts.levelInputs(cancellation.get_token());
    }

    bool activate(std::unique_ptr<Play>& current, scene::Session& active, CosmicDispatch callback,
                  void* context, DiagnosticLog& log, TickProfiler& profiler, auto&& publish) {
        check();
        if (bool(current)!=active.playing() || consumed || !candidate || !candidate->level->matches(active))
            throw std::invalid_argument("Stale or incomplete play level");
        consumed=true;
        candidate->profiler=&profiler;
        // Read at publication, after any old-world ticks run during preparation.
        // OnStart still receives neutral input. A fresh Play or restore has no
        // live predecessor, so the first sample starts from a neutral state.
        candidate->scripts.activate(callback,context,log,current ? current->scripts.heldButtons() : 0);
        // A graphics rejection still belongs to the provisional generation.
        // Only its newly started scripts should receive a stop in this case.
        try { publish(candidate->level->world()); }
        catch (...) {
            try { candidate->scripts.stop(&candidate->retired); } catch (...) {}
            throw;
        }
        // From here on the new world is committed, even if a retiring
        // script fails. Leave the old graphs, rows and workers in the
        // handle. No user callbacks are needed to reclaim them.
        bool failed{};
        if (current) {
            try { current->scripts.stop(&current->retired); }
            catch (...) { failed=true; }
        } else candidate->level->commitStart(active);
        current.swap(candidate);
        return failed;
    }
};

} // namespace cosmic::managed
