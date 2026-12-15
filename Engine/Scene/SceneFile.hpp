#pragma once

#include "Session.hpp"

namespace cosmic::scene {

// Capture the identity and shared immutable resources on the owner
// thread. Parse and validate the candidate anywhere, then exchange on
// the owner thread. Retired data stays here for destruction off-thread.
class SceneLoad final {
public:
    SceneLoad(const Session& owner, Revision expected);
    SceneLoad(const SceneLoad&) = delete;
    SceneLoad& operator=(const SceneLoad&) = delete;

    // An empty span of rules accepts no scripts. nullopt is the explicit
    // mode for working on data without a script assembly.
    void prepare(std::string_view bytes, std::optional<std::span<const ScriptRule>> rules);
    uint32_t count() const;
    // Metadata remains valid until commit or destruction. Never inspect
    // the candidate concurrently with either operation.
    const Document& document() const;
    void commit(Session& owner);

private:
    const Revision expected;
    const size_t budget;
    std::shared_ptr<const AssetCatalog> catalog;
    std::unique_ptr<Session> candidate;
    bool committed{};
};

// Copy the authored document in bounded pages under the owner's lock.
// It is safe to advance play, change selection or read other pages
// between calls. A content change aborts the capture. No borrowed
// pointer crosses the end of append(). Serialize after releasing the
// owner. A completed copy survives closure of the original session.
class SceneCopy final {
public:
    explicit SceneCopy(const Session& owner);
    SceneCopy(const SceneCopy&) = delete;
    SceneCopy& operator=(const SceneCopy&) = delete;

    bool append(const Session& owner);
    bool complete() const noexcept { return !failed && copied.objects.size()==expectedCount; }
    const Document& document() const;
    std::string encode() const;
    uint64_t state() const noexcept { return expectedState; }
    ObjectId lastId() const noexcept { return copied.lastId; }
    size_t count() const noexcept { return expectedCount; }
private:
    const uint64_t generation, expectedState;
    const size_t expectedCount;
    Document copied;
    bool failed{};
};

} // namespace cosmic::scene
