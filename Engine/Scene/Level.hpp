#pragma once

#include "Session.hpp"
#include <Core/Diagnostics.hpp>

#include <stop_token>

namespace cosmic::scene {

// Limits for one incoming world, independent of the scene still running.
// Source and parser storage die before publication. Graphs include worker
// scratch. Document and reserve sizes conservatively charge shared data.
// Script dispatch, solver, content and graphics have separate owners.
struct LevelLimits {
    size_t inputBytes = 64*1024*1024;
    size_t parserBytes = 384*1024*1024;
    size_t documentBytes = 256*1024*1024;
    size_t graphBytes = 128*1024*1024;
    size_t reserveBytes = Session::defaultReserveBudget;
    uint32_t objects = Document::maxObjects;
};

struct LevelCost {
    size_t inputBytes{}, parserPeak{}, documentBytes{}, graphBytes{}, graphPeak{}, reserveBytes{}, indexBytes{};
    uint32_t authored{}, objects{}, bodies{}, instances{};
};

// Capturing a level borrows the owner only for this constructor. Decode,
// validate and prime using a single worker. Pass the finished handle back
// to the owner before accessing it again. A play tick can elapse during
// preparation. Another play generation or catalog invalidates the load.
class LevelLoad final {
public:
    enum class Origin : uint8_t { Playing, Editing };
    LevelLoad(const Session& active, Revision expected, const LevelLimits& limits = {},
              Origin from = Origin::Playing);
    LevelLoad(const LevelLoad&) = delete;
    LevelLoad& operator=(const LevelLoad&) = delete;

    void prepare(std::string_view bytes, std::span<const ScriptRule> rules, std::stop_token cancel = {});
    // The host may resolve play reserve roots against this compiled graph.
    const Session& candidate() const;
    void prime(std::span<const PlayReserve> requests = {}, std::stop_token cancel = {});

    const LevelCost& cost() const;
    bool matches(const Session& active) const noexcept;
    // Commit the first private generation only after user startup succeeded.
    // Invalidate pre-play edits without starting scripts in the edit world.
    void commitStart(Session& editor);
    // The private session is single-use. After leavePlay it exposes
    // an empty, retired world. Stop restores the editor's separate
    // Session. Do not retain references across destruction of the load.
    Session& world();

private:
    const Revision expected;
    const LevelLimits limits;
    const Origin source;
    std::shared_ptr<const AssetCatalog> catalog;
    std::shared_ptr<TrackingResource> graphs;
    std::unique_ptr<Session> pending;
    LevelCost usage{};
    bool attempted{}, ready{};
};

} // namespace cosmic::scene
