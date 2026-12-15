#pragma once

#include "Board.hpp"
#include <string>

namespace lightwell {

// A small game-side integration example. Snapshots own level data and
// selection by authored ID. No renderer handles or simulated poses.
class BoardEditor {
public:
    enum class Tool { Select, Ring, Post };
    bool active() const { return editing; }
    bool preview() const { return playCamera.has_value(); }
    bool modified() const { return revision != saved; }
    std::optional<ObjectId> highlight() const { return editing ? selected : std::nullopt; }
    std::string status(const Level& level) const;
    void toggle(const Level& level, Board& simulation, size_t& camera);
    void tool(Tool next);
    void pick(Level& level, std::optional<ObjectId> object, std::optional<glm::vec2> position);
    void move(Level& level, glm::vec2 center);
    void remove(Level& level);
    void reorder(Level& level, int direction);
    void resize(Level& level, float delta);
    void undo(Level& level);
    void redo(Level& level);
    std::filesystem::path saveCopy(const Level& level,const std::filesystem::path& original);
private:
    struct Step {
        Level level;
        std::optional<ObjectId> selected;
        uint64_t revision;
    };
    void commit(Level& level, Level replacement, std::optional<ObjectId> object);
    void transfer(Level& level, std::vector<Step>& from, std::vector<Step>& to);
    void requireEdit() const;
    std::optional<ObjectId> selected;
    std::optional<size_t> playCamera;
    std::vector<Step> past, future;
    uint64_t counter{}, revision{}, saved{};
    Tool pending = Tool::Select;
    bool editing{};
};
void checkEditing(const std::filesystem::path& path, cosmic::RendererOptions options, unsigned cycles);
} // namespace lightwell
