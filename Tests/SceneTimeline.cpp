#include "SceneFixture.hpp"
#include <Scene/Session.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <deque>
#include <iostream>
#include <random>
#include <string>

namespace {
using namespace scene_test;

constexpr ObjectId initialId = (uint64_t{1}<<53)+11;
constexpr AssetId linkScript = 30, tagScript = 40;
constexpr size_t limit = 80;

// Simple flat records with full copies per history step. No graph, field
// blocks, undo deltas, runtime handles or engine traversal in the oracle.
struct Record {
    ObjectId id, origin, parent, target;
    int32_t x, value;
    bool tagged{};
    std::string text;
};
struct State {
    ObjectId selected{};
    std::vector<Record> rows;
};
struct Change { State before, after; };

ObjectId parentOf(const State& state, ObjectId id) {
    auto item = std::ranges::find(state.rows,id,&Record::id);
    check(item != state.rows.end(),"Oracle missing parent");
    return item->parent;
}

bool includes(const State& state, ObjectId root, ObjectId id) {
    for (size_t depth = 0; id; ++depth) {
        check(depth < state.rows.size(),"Oracle ancestry cycle");
        if (id == root) return true;
        id = parentOf(state,id);
    }
    return false;
}

class Timeline final {
    Session scene{Document{initialId}};
    State current;
    std::mt19937 random;
    ObjectId last = initialId;
    std::deque<Change> history;
    size_t cursor{};
    uint64_t commands{}, edits{}, rejected{}, branches{}, plays{}, copies{}, undos{}, redos{};

    uint32_t pick(size_t n) { return uint32_t(random()%n); }
    ObjectId any() { return current.rows[pick(current.rows.size())].id; }
    Entity entity(ObjectId id) const { return scene.world().find(id); }

    void commit(State next) {
        if (cursor < history.size()) {
            history.resize(cursor);
            ++branches;
        }
        if (history.size() == 128) history.pop_front();
        history.push_back({std::move(current),next});
        current = std::move(next);
        cursor = history.size();
        ++commands;
        ++edits;
    }

    void create() {
        State next = current;
        const auto count = std::min(pick(4)+1,uint32_t(limit-next.rows.size()));
        const auto first = last+1;
        const auto existing = !current.rows.empty() && pick(2) ? any() : 0;
        std::vector<Creation> batch(count);
        for (uint32_t i = 0; i < count; ++i) {
            const auto id = first+i;
            const auto target = pick(count);
            const auto parent = i+1 == count ? existing : id+1;
            const auto x = int32_t(pick(127))-63;
            next.rows.push_back({id,id,parent,first+target,x,int32_t(i)});
            auto& draft = batch[i];
            draft.object.name = std::to_string(id);
            draft.object.transform.local = pose(float(x));
            if (i+1 == count) draft.object.transform.parent = existing;
            else draft.parentIndex = i+1;
            draft.object.scripts = {linkScript};
            draft.object.scriptFields = ScriptFields({{linkScript,2,int32_t(i)}});
            draft.references.push_back({linkScript,1,target});
        }
        check(scene.createBatch(scene.revision(),std::move(batch)) == first,"Reused a creation ID");
        last += count;
        next.selected = first;
        commit(std::move(next));
    }

    void duplicate() {
        const auto root = any();
        std::vector<Record> group;
        for (const auto& item : current.rows) {
            if (!includes(current,root,item.id)) continue;
            // Each matching name identifies one source in this group.
            // Other groups may contain names from earlier duplications.
            if (std::ranges::find(group,item.origin,&Record::origin) != group.end()) return erase();
            group.push_back(item);
        }
        if (current.rows.size()+group.size() > limit) return erase();
        const auto first = last+1;
        check(scene.duplicate(scene.revision(),entity(root)) == first,"Reused a copy ID");
        State next = current;
        next.selected = first;
        const auto& rows = scene.document().objects;
        check(rows.size() == next.rows.size()+group.size(),"Copied wrong subtree size");
        // Infer the engine's sibling order from the newly assigned names.
        // Check the membership, parent and link remaps independently.
        std::vector<Record> order;
        for (size_t i = next.rows.size(); i < rows.size(); ++i) {
            const auto source = std::ranges::find_if(group,[&](const Record& r) {
                return rows[i].name == std::to_string(r.origin);
            });
            check(source != group.end(),"Unexpected or repeated subtree copy");
            order.push_back(*source);
            group.erase(source);
        }
        check(order.front().id == root,"Copy did not select the new root");
        const auto remap = [&](ObjectId id) {
            auto item = std::ranges::find(order,id,&Record::id);
            return item == order.end() ? id : first+size_t(item-order.begin());
        };
        for (auto item : order) {
            item.id = ++last;
            item.parent = remap(item.parent);
            item.target = remap(item.target);
            next.rows.push_back(std::move(item));
        }
        ++copies;
        commit(std::move(next));
    }

    void erase() {
        State next = current;
        const auto root = any();
        std::erase_if(next.rows,[&](const Record& item) { return includes(current,root,item.id); });
        for (auto& item : next.rows)
            if (includes(current,root,item.target)) item.target = 0;
        if (includes(current,root,next.selected)) next.selected = 0;
        scene.erase(scene.revision(),entity(root));
        commit(std::move(next));
    }

    void reparent() {
        State next = current;
        auto& row = next.rows[pick(next.rows.size())];
        const auto candidate = any();
        row.parent = includes(current,row.id,candidate) ? 0 : candidate;
        row.x = int32_t(pick(127))-63;
        scene.transform(scene.revision(),std::array{Transform{row.id,row.parent,pose(float(row.x))}});
        commit(std::move(next));
    }

    void toggle() {
        State next = current;
        auto& row = next.rows[pick(next.rows.size())];
        row.tagged = !row.tagged;
        row.text.clear();
        const std::array scripts{tagScript,linkScript};
        scene.setScripts(scene.revision(),entity(row.id),std::span(scripts).subspan(row.tagged ? 0 : 1));
        commit(std::move(next));
    }

    void fields(bool invalid) {
        State next = current;
        const auto count = std::min(pick(8)+1,uint32_t(next.rows.size()));
        const auto begin = pick(next.rows.size());
        std::array<std::array<ScriptField,2>,8> links;
        std::array<ScriptField,8> tags;
        std::vector<ScriptFieldEdit> batch;
        for (uint32_t i = 0; i < count; ++i) {
            auto& row = next.rows[(begin+i)%next.rows.size()];
            row.target = invalid && i+1 == count ? last+1 : any();
            ++row.value;
            links[i][0] = {linkScript,2,row.value};
            links[i][1] = {linkScript,1,ObjectReference{row.target}};
            batch.push_back({entity(row.id),linkScript,links[i]});
            if (row.tagged) {
                row.text = "setting Ω "+std::to_string(row.value);
                tags[i] = {tagScript,1,row.text};
                batch.push_back({entity(row.id),tagScript,{&tags[i],1}});
            }
        }
        std::ranges::shuffle(batch,random);
        if (invalid) {
            const auto revision = scene.revision();
            const auto budget = scene.historyBytes();
            reject([&] { scene.setScriptFieldsBatch(revision,batch); });
            check(revision == scene.revision() && scene.historyBytes() == budget,"Rejected group changed history");
            ++rejected;
        } else {
            scene.setScriptFieldsBatch(scene.revision(),batch);
            commit(std::move(next));
        }
    }

    void play() {
        const auto before = scene.revision();
        const auto target = any();
        const auto old = entity(target);
        scene.enterPlay(before);
        check(!scene.canUndo() && !scene.canRedo() && !scene.world().contains(old),"Play inherited edit handles");
        reject([&] { scene.simulate(std::array{TransformEdit{old,pose(3),{}}}); });
        const auto live = entity(target);
        scene.simulate(std::array{TransformEdit{live,pose(777),{}}});
        reject([&] { scene.erase(scene.revision(),live); });
        const auto snapshot = scene.snapshot();
        check(snapshot.objects[live.slot].transform.local == pose(777),"Snapshot missed simulation");
        for (const auto& object : snapshot.objects)
            check(object.scripts.empty() && object.scriptFields.empty(),"Snapshot retained gameplay");
        scene.leavePlay(scene.revision());
        check(scene.world().contains(old) && !scene.world().contains(live),"Play handle survived stop");
        reject([&] { scene.select(before,old); });
        commands += 2;
        ++plays;
    }

    void verify(bool roundtrip) const {
        const auto& doc = scene.document();
        const auto& graph = scene.world();
        check(!scene.playing() && doc.lastId == last && scene.selection() == current.selected &&
              scene.revision().edit == commands && scene.canUndo() == (cursor != 0) &&
              scene.canRedo() == (cursor < history.size()) && scene.historyBytes() <= Session::defaultHistoryBudget,
              "Incorrect history state, selection, high water mark or revision");
        check(current.rows.size() == doc.objects.size() && graph.size() == current.rows.size(),"Wrong membership");
        for (size_t i = 0; i < current.rows.size(); ++i) {
            const auto& row = current.rows[i];
            const auto& object = doc.objects[i];
            const auto handle = graph.find(row.id);
            check(handle && handle.slot == i && graph.id(handle) == row.id && object.transform.id == row.id &&
                  object.name == std::to_string(row.origin),"Unexpected ID, name or ordering");
            check(object.transform.parent == row.parent && graph.parent(handle) == graph.find(row.parent) &&
                  object.transform.local == pose(float(row.x)) && graph.local(handle) == object.transform.local,
                  "Wrong local pose or parent");
            int32_t x = row.x;
            auto id = row.parent;
            for (size_t depth = 1; id; ++depth) {
                const auto p = std::ranges::find(current.rows,id,&Record::id);
                check(depth < current.rows.size() && p != current.rows.end(),"Cycle or missing ancestor");
                x += p->x;
                id = p->parent;
            }
            check(graph.world(handle) == pose(float(x)),"Incorrect descendant world pose");
            const auto& scripts = object.scripts;
            check(scripts.size() == 1u+row.tagged && scripts.back() == linkScript &&
                  (!row.tagged || scripts.front() == tagScript),"Wrong script order");
            const auto fields = object.scriptFields.all();
            check(fields.size() == (row.text.empty() ? 2u : 3u) &&
                  fields[0] == ScriptField{linkScript,1,ObjectReference{row.target}} &&
                  fields[1] == ScriptField{linkScript,2,row.value} &&
                  (row.text.empty() || fields[2] == ScriptField{tagScript,1,row.text}),
                  "Wrong override or object link");
        }
        if (roundtrip) {
            const auto text = doc.encode();
            check(Document::decode(text).encode() == text,"History state failed a scene round trip");
        }
    }

    void undo() {
        scene.undo(scene.revision());
        current = history[--cursor].before;
        ++commands;
        ++undos;
    }
    void redo() {
        scene.redo(scene.revision());
        current = history[cursor++].after;
        ++commands;
        ++redos;
    }
    void choose() {
        const auto action = pick(100);
        if (action < 16 && cursor) return undo();
        if (action < 35 && cursor < history.size()) return redo();
        if (current.rows.empty() || (action < 32 && current.rows.size() < limit)) return create();
        if (action < 40) return duplicate();
        if (action < 54) return erase();
        if (action < 63) return reparent();
        if (action < 74) return toggle();
        if (action < 89) return fields(false);
        if (action < 94) return fields(true);
        if (action < 98) return play();
        const auto id = any();
        scene.select(scene.revision(),entity(id));
        if (id != current.selected) ++commands;
        current.selected = id;
    }

public:
    explicit Timeline(uint32_t seed) : random(seed) {}
    void run(uint32_t cycles) {
        uint32_t step = 0;
        try {
            for (; step < cycles; ++step) {
                choose();
                verify(step%31 == 0);
            }
            while (cursor) { undo(); verify(false); }
            while (cursor < history.size()) { redo(); verify(false); }
            verify(true);
        } catch (...) {
            std::cerr << "Diverged at step " << step << " after " << commands << " commands\n";
            throw;
        }
        std::cout << cycles << " choices, " << edits << " edits including " << copies << " copies, "
                  << rejected << " rejected groups, " << undos << " undo, " << redos << " redo, "
                  << branches << " branches, " << plays << " play sessions, " << last-initialId << " new IDs\n";
    }
};
uint32_t parse(std::string_view value) {
    uint32_t number{};
    const auto* end = value.data()+value.size();
    const auto result = std::from_chars(value.data(),end,number);
    check(result.ptr == end && result.ec == std::errc{} && number,"Expected positive unsigned integer");
    return number;
}
} // namespace

int main(int argc, char** argv) try {
    check(argc == 1 || argc == 3,"Use CosmicSceneTimelineTests [SEED STEPS]");
    const uint32_t seed = argc == 3 ? parse(argv[1]) : 6195321;
    const uint32_t steps = argc == 3 ? parse(argv[2]) : 4096;
    check(steps <= 10'000'000,"Too many steps");
    std::cout << "Seed " << seed << std::endl;
    Timeline{seed}.run(steps);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    return 1;
}
