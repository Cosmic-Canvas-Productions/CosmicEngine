#pragma once

#include <Renderer/Renderer.hpp>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace lightwell {

inline constexpr glm::vec2 halfBoard{2.65f,1.66f};
inline constexpr float surfaceY = .85f, marbleRadius = .175f, targetRadius = .31f;

using ObjectId = uint64_t;
inline constexpr ObjectId playerId = 0;

struct Target {
    glm::vec2 center{};
    ObjectId id{};
    bool operator==(const Target&) const = default;
};

struct Post {
    glm::vec2 center{};
    float radius{};
    ObjectId id{};
    bool operator==(const Post&) const = default;
};

// Only the game knows its level format and rules. No handles into GPU
// resources or a particular scene are serialized.
struct Level {
    glm::vec2 start{};
    ObjectId nextId = 1;
    std::vector<Target> targets;
    std::vector<Post> posts;
    std::vector<cosmic::CameraPose> cameras;
    static Level load(const std::filesystem::path& path);
    void validate() const;
    void saveNew(const std::filesystem::path& path) const;
    std::optional<size_t> targetIndex(ObjectId id) const;
    std::optional<glm::vec2> position(ObjectId id) const;
};

struct Board {
    glm::vec2 center{}, velocity{};
    glm::quat rotation{1,0,0,0};
    size_t reached{};
    explicit Board(const Level& level) : center(level.start) {}
    void tick(const Level& level, glm::vec2 input);
    static constexpr uint32_t hertz = 120;
    static constexpr double step = 1.0/hertz;
};

} // namespace lightwell
