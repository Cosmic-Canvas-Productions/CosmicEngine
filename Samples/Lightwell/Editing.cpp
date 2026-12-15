#include "Editing.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace lightwell {
namespace fs = std::filesystem;

void BoardEditor::requireEdit() const {
    if (!editing) throw std::logic_error("Return to edit mode first");
}

void BoardEditor::toggle(const Level& level, Board& simulation, size_t& camera) {
    // The preview gets fresh gameplay state. Tick accepts const Level&
    // and cannot mutate the authored positions or camera definitions.
    if (editing) playCamera = camera;
    else if (playCamera) {
        camera = *playCamera;
        playCamera.reset();
    }
    editing = !editing;
    pending = Tool::Select;
    simulation = Board(level);
}

void BoardEditor::commit(Level& level, Level replacement, std::optional<ObjectId> object) {
    requireEdit();
    replacement.validate();
    // Complete validation and allocation before publishing the edit.
    past.push_back({level,selected,revision});
    if (past.size() > 128) past.erase(past.begin());
    future.clear();
    level = std::move(replacement);
    selected = object;
    pending = Tool::Select;
    revision = ++counter;
}

void BoardEditor::transfer(Level& level, std::vector<Step>& from, std::vector<Step>& to) {
    requireEdit();
    if (from.empty()) return;
    to.push_back({level,selected,revision});
    // A branch made after undo must never recycle a discarded ID.
    from.back().level.nextId = std::max(level.nextId,from.back().level.nextId);
    level = std::move(from.back().level);
    selected = from.back().selected;
    revision = from.back().revision;
    pending = Tool::Select;
    from.pop_back();
}

void BoardEditor::undo(Level& level) { transfer(level,past,future); }
void BoardEditor::redo(Level& level) { transfer(level,future,past); }

void BoardEditor::tool(Tool next) {
    requireEdit();
    pending = next;
    if (next == Tool::Select) selected.reset();
}

void BoardEditor::pick(Level& level, std::optional<ObjectId> object, std::optional<glm::vec2> position) {
    requireEdit();
    if (pending == Tool::Select) {
        if (object) {
            if (!level.position(*object)) throw std::invalid_argument("Object is no longer in the level");
            selected = object;
        } else if (position && selected) move(level,*position);
        else selected.reset();
        return;
    }
    if (!position) throw std::invalid_argument("Choose an empty place on the board");
    if (level.nextId == std::numeric_limits<ObjectId>::max())
        throw std::overflow_error("No unused level IDs");
    auto next = level;
    ObjectId id = next.nextId++;
    if (pending == Tool::Ring) next.targets.push_back({*position,id});
    else next.posts.push_back({*position,.18f,id});
    commit(level,std::move(next),id);
}

void BoardEditor::move(Level& level, glm::vec2 center) {
    if (!selected) throw std::invalid_argument("Select the marble, a ring or a post");
    auto next = level;
    if (*selected == playerId) next.start = center;
    else if (auto t = next.targetIndex(*selected)) next.targets[*t].center = center;
    else {
        auto p = std::ranges::find(next.posts,*selected,&Post::id);
        if (p == next.posts.end()) throw std::invalid_argument("Unknown post");
        p->center = center;
    }
    commit(level,std::move(next),selected);
}

void BoardEditor::remove(Level& level) {
    if (!selected || *selected == playerId) throw std::invalid_argument("Select a ring or a post to delete");
    auto next = level;
    if (auto t = next.targetIndex(*selected)) {
        if (next.targets.size() == 1) throw std::invalid_argument("Keep at least one ring on the board");
        next.targets.erase(next.targets.begin()+*t);
    } else std::erase_if(next.posts,[&](auto& post){ return post.id == *selected; });
    commit(level,std::move(next),{});
}

void BoardEditor::reorder(Level& level, int direction) {
    auto t = selected ? level.targetIndex(*selected) : std::nullopt;
    if (!t) throw std::invalid_argument("Select a ring to change the route");
    if ((direction < 0 && !*t) || (direction >= 0 && *t+1 >= level.targets.size())) return;
    auto next = level;
    std::swap(next.targets[*t],next.targets[direction < 0 ? *t-1 : *t+1]);
    commit(level,std::move(next),selected);
}

void BoardEditor::resize(Level& level, float delta) {
    auto next = level;
    auto post = std::ranges::find(next.posts,selected.value_or(playerId),&Post::id);
    if (post == next.posts.end()) throw std::invalid_argument("Select a post to change its radius");
    post->radius = std::clamp(post->radius+delta,.06f,.45f);
    commit(level,std::move(next),selected);
}

fs::path BoardEditor::saveCopy(const Level& level, const fs::path& original) {
    requireEdit();
    // Repeated saves create sibling files. saveNew also asks the OS for
    // exclusive creation in case another process won the filename race.
    for (uint64_t i = 1; i; ++i) {
        auto path = original.parent_path()/original.stem();
        path += "-edit-" + std::to_string(i) + ".level";
        if (fs::exists(path)) continue;
        level.saveNew(path);
        saved = revision;
        return path;
    }
    throw std::runtime_error("No available level filename");
}

std::string BoardEditor::status(const Level& level) const {
    std::string text = modified() ? "Lightwell  * Edit    |    " : "Lightwell  Edit    |    ";
    if (pending == Tool::Ring) text += "Click the board to add a ring";
    else if (pending == Tool::Post) text += "Click the board to add a post";
    else if (!selected) text += "Click an object, then its destination    T ring    B post";
    else if (*selected == playerId) text += "Start    Click to move";
    else if (auto index = level.targetIndex(*selected))
        text += "Ring "+std::to_string(*index+1)+"    Click to move    PgUp/PgDn order    Del remove";
    else text += "Post    Click to move    -/+ radius    Del remove";
    return text+"    |    Ctrl+Z undo    Ctrl+S save copy    Enter play    F1 help";
}
} // namespace lightwell
