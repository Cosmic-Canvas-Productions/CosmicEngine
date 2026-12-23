#include "SceneFile.hpp"
#include <Platform/PublishFile.hpp>

#include <algorithm>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace cosmic::scene {

SceneLoad::SceneLoad(const Session& owner, Revision revision)
    : expected(revision), budget(owner.budget), catalog(owner.library) {
    owner.require(expected);
}

void SceneLoad::prepare(std::string_view bytes, std::optional<std::span<const ScriptRule>> rules) {
    if (candidate) throw std::logic_error("Scene load already prepared");
    auto next = std::make_unique<Session>(Document::parseBytes(bytes),budget);
    if (catalog) {
        for (const auto& object : next->authored.objects)
            if (object.mesh) catalog->validate(*object.mesh);
    }
    if (rules) next->refreshScripts(next->revision(),*rules);
    candidate = std::move(next);
}

uint32_t SceneLoad::count() const {
    return uint32_t(document().objects.size());
}

const Document& SceneLoad::document() const {
    if (!candidate || committed) throw std::logic_error("No pending scene");
    return candidate->authored;
}

void SceneLoad::commit(Session& owner) {
    if (!candidate || committed) throw std::logic_error("No pending scene");
    owner.require(expected);
    if (owner.contentSerial==UINT64_MAX) throw std::overflow_error("Document identities exhausted");
    if (owner.library!=catalog) throw std::logic_error("The asset catalog changed");

    // No parsing, file access, allocation or destruction from this point.
    // The edit graph's globally unique generation invalidates old handles
    // even if all persistent object IDs are the same in both files.
    static_assert(std::is_nothrow_swappable_v<Document>);
    static_assert(std::is_nothrow_swappable_v<decltype(owner.history)>);
    std::swap(owner.authored,candidate->authored);
    owner.editing.swap(candidate->editing);
    owner.rowIndex.swap(candidate->rowIndex);
    std::swap(owner.bodies,candidate->bodies);
    owner.history.swap(candidate->history);
    owner.cursor = owner.retained = 0;
    owner.selected = 0;
    owner.content = ++owner.contentSerial;
    owner.lastMigration = candidate->lastMigration;
    ++owner.sequence;
    ++owner.components;
    owner.touchOutline();
    committed = true;
}

SceneCopy::SceneCopy(const Session& owner)
    : generation(owner.editing->generation()), expectedState(owner.content),
      expectedCount(owner.authored.objects.size()),
      copied{owner.authored.lastId,{},owner.authored.physics,owner.authored.environment} {
    // reserve() allocates raw storage. Only the objects actually copied
    // by each page are constructed under the owner lock.
    copied.objects.reserve(expectedCount);
}

bool SceneCopy::append(const Session& owner) {
    if (failed) throw std::logic_error("Aborted scene copy");
    if (complete()) return true;
    if (generation!=owner.editing->generation() || expectedState!=owner.content ||
        copied.lastId!=owner.authored.lastId || expectedCount!=owner.authored.objects.size()) {
        failed = true;
        throw std::logic_error("The authored scene changed during capture");
    }

    // Also budget variable-sized payloads. A single mesh may have
    // 65,536 material slots. Script fields are immutable shared blocks.
    const auto limit = std::min(expectedCount,copied.objects.size()+size_t(256));
    size_t bytes{};
    try {
        while (copied.objects.size()<limit) {
            const auto& item = owner.authored.objects[copied.objects.size()];
            const size_t extra = item.name.size()+sizeof(AssetId)*(item.scripts.size()+
                                 (item.mesh ? item.mesh->materials.size() : 0));
            if (bytes && bytes+extra>256*1024) break;
            copied.objects.push_back(item);
            bytes += sizeof(Object)+extra;
        }
    } catch (...) {
        failed = true;
        throw;
    }
    return complete();
}

const Document& SceneCopy::document() const {
    if (!complete()) throw std::logic_error("Incomplete scene copy");
    return copied;
}

// Every edit validates the source objects against the compiled hierarchy.
// A page sequence can only complete for one immutable authored state.
// Rebuilding a second play-capable graph here doubled peak graph storage.
std::string SceneCopy::encode() const { return document().encodeValidated(); }

void Session::saveNew(Revision expected, const std::filesystem::path& path) const {
    require(expected);
    platform::writeNew(path,authored.encodeValidated());
}

} // namespace cosmic::scene
