#include "Session.hpp"
#include "SlotSet.hpp"
#include "BranchCopy.h"
#include <Core/BodyRules.hpp>

#include <glm/matrix.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>

namespace cosmic::scene {
namespace {
uint32_t editCapacity(size_t count) {
    if (count > Document::maxObjects) throw std::length_error("Scene is full");
    const auto spare = std::clamp<size_t>(count/16,64,8192);
    return uint32_t(std::min(Document::maxObjects,count+spare));
}

} // namespace

Session::Session(Document scene, size_t historyBudget)
    : Session(std::move(scene),historyBudget,nullptr) {}

Session::Session(Document scene, size_t historyBudget, std::shared_ptr<std::pmr::memory_resource> storage)
    : authored(std::move(scene)), graphStorage(std::move(storage)),
      editing(graphStorage ? authored.compile(graphStorage.get())
                           : authored.compile(std::pmr::get_default_resource(),editCapacity(authored.objects.size()))),
      rowIndex((editing->capacity+63)/64), budget(historyBudget) {
    authored.objects.reserve(editing->capacity);
    rebuildIndices();
    if (!graphStorage) history.reserve(maxActions);
}

Session Session::load(const std::filesystem::path& path, size_t historyBudget) {
    return Session(Document::parseFile(path),historyBudget);
}

Document Session::snapshot() const {
    const auto& input=document();
    Document result{input.lastId};
    result.environment=input.environment;
    const auto& graph = world();
    result.objects.reserve(graph.size());
    for (uint32_t slot = 0; slot < graph.size(); ++slot) {
        const auto entity = graph.at(slot);
        const auto parent = graph.parent(entity);
        const auto& source = input.objects[slot];
        const Transform pose{graph.id(entity),parent ? graph.id(parent) : 0,graph.local(entity)};
        if (visible(entity)) result.objects.push_back({pose,source.name,source.mesh,source.camera,source.light,{}});
        else result.objects.push_back({pose,source.name,{},source.camera,{},{}});
    }
    return result;
}

void Session::require(Revision expected, bool play) const {
    if (retiredLevel) throw std::logic_error("The play level was retired");
    if (publishingCatalog) throw std::logic_error("Cannot edit while publishing assets");
    if (expected != revision()) throw std::logic_error("Stale scene revision");
    if (playing() != play) throw std::logic_error(play ? "No play session" : "Cannot edit while playing");
    if (sequence == UINT64_MAX) throw std::overflow_error("Scene command revision exhausted");
}

CatalogChange::CatalogChange(std::shared_ptr<const AssetCatalog> previous, AssetCatalog replacement)
    : before(std::move(previous)), after(std::make_shared<const AssetCatalog>(std::move(replacement))) {
    // Catalogs sort unique (kind, id) pairs. The slot count is the only
    // other part of an entry consulted by AssetCatalog::validate.
    auto binding = [](const Asset& entry) { return std::tuple{entry.kind,entry.id,entry.slots}; };
    covers = before && std::ranges::includes(after->entries(),before->entries(),{},binding,binding);
}

std::shared_ptr<const AssetCatalog> Session::setCatalog(Revision expected, AssetCatalog catalog) {
    require(expected);
    installCatalog(expected,CatalogChange(library,std::move(catalog)));
    return library;
}

void Session::installCatalog(Revision expected, const CatalogChange& change,
                             const std::function<void()>& publish) {
    require(expected);
    if (!change.after || change.before != library) throw std::logic_error("Stale catalog change");
    auto next = change.after;
    if (!change.covers) {
        // Deletions and both sides of component edits are reachable via
        // undo and redo. None may lose a previously available binding.
        for (const auto& object : authored.objects)
            if (object.mesh) next->validate(*object.mesh);
        for (const auto& entry : history)
            for (const auto& saved : entry.records)
                if (saved.object.mesh) next->validate(*saved.object.mesh);
    }
    if (publish) {
        publishingCatalog = true;
        struct Guard { bool& active; ~Guard() { active = false; } } guard{publishingCatalog};
        publish();
    }
    library = std::move(next);
    ++sequence;
    ++components;
}

void Session::select(Revision expected, Entity entity) {
    require(expected);
    const auto id = entity == Entity{} ? ObjectId{} : editing->id(entity);
    if (id == selected) return;
    selected = id;
    ++sequence;
}

void Session::rename(Revision expected, Entity entity, std::string_view name) {
    require(expected);
    const auto id = editing->id(entity);
    Object::validateName(name);
    const auto& previous = authored.objects[entity.slot].name;
    if (previous == name) return;
    Entry entry{Kind::Name,selected,selected};
    entry.name = std::make_unique<NameChange>(id,previous,std::string(name));
    commit(std::move(entry));
}

void Session::transform(Revision expected, std::span<const Transform> replacements) {
    require(expected);
    if (replacements.empty()) return;
    if (replacements.size() > editing->size()) throw std::invalid_argument("Too many scene edits");
    Entry entry{Kind::Transform,selected,selected};
    entry.before.reserve(replacements.size());
    entry.after.assign(replacements.begin(),replacements.end());
    for (const auto& value : replacements) {
        const auto entity = editing->find(value.id);
        if (!entity) throw std::invalid_argument("No matching scene object");
        entry.before.push_back(authored.objects[entity.slot].transform);
    }
    commit(std::move(entry));
}

void Session::setPhysics(Revision expected, std::optional<PhysicsSettings> settings) {
    require(expected);
    if (authored.physics==settings) return;
    Entry entry{Kind::Physics,selected,selected};
    entry.physics = std::make_unique<SettingsChange<PhysicsSettings>>(authored.physics,settings);
    commit(std::move(entry));
}

void Session::setEnvironment(Revision expected, std::optional<EnvironmentSettings> settings) {
    require(expected);
    if (settings) settings->validate();
    if (authored.environment==settings) return;
    Entry entry{Kind::Environment,selected,selected};
    entry.environment=std::make_unique<SettingsChange<EnvironmentSettings>>(authored.environment,settings);
    commit(std::move(entry));
}

void Session::setBodies(Revision expected, std::span<const BodyEdit> changes) {
    require(expected);
    if (changes.empty() || changes.size()>1024) throw std::invalid_argument("Expected 1 to 1024 physics body edits");
    Entry entry{Kind::Bodies,selected,selected};
    auto& edits = entry.bodyChanges;
    edits.reserve(changes.size());
    for (const auto& change : changes) {
        const auto id = editing->id(change.entity);
        const auto slot = change.entity.slot;
        edits.push_back({id,slot,authored.objects[slot].body,change.body});
    }
    std::ranges::sort(edits,{},&BodyChange::slot);
    for (size_t i=1;i<edits.size();++i)
        if (edits[i].slot==edits[i-1].slot) throw std::invalid_argument("Duplicate body edit target");
    std::erase_if(edits,[](const BodyChange& change) { return change.before==change.after; });
    if (!edits.empty()) commit(std::move(entry));
}

void Session::setScripts(Revision expected, Entity entity, std::span<const AssetId> scripts) {
    require(expected);
    validateScripts(scripts);
    Entry entry{Kind::Scripts,selected,selected};
    entry.scriptTarget = editing->id(entity);
    const auto& current = authored.objects[entity.slot];
    if (std::ranges::equal(current.scripts,scripts)) return;
    entry.oldScripts = current.scripts;
    entry.newScripts.assign(scripts.begin(),scripts.end());
    entry.oldFields = current.scriptFields;
    std::vector<ScriptField> retainedValues;
    for (const auto& field : current.scriptFields.all())
        if (std::ranges::contains(scripts,field.script)) retainedValues.push_back(field);
    entry.newFields = ScriptFields(std::move(retainedValues));
    commit(std::move(entry));
}

void Session::setScriptFields(Revision expected, Entity entity, AssetId script, std::span<const ScriptField> fields) {
    const ScriptFieldEdit edit{entity,script,fields};
    setScriptFieldsBatch(expected,{&edit,1});
}

void Session::setScriptFieldsBatch(Revision expected, std::span<const ScriptFieldEdit> edits) {
    changeScriptFields(expected,edits);
}

void Session::patchScriptFieldsBatch(Revision expected, std::span<const ScriptFieldPatch> patches) {
    changeScriptFields(expected,patches);
}

namespace {
using FieldMask = std::bitset<ScriptFields::maxPerObject>;

// Prior fields for this script are already ordered. A sorted list of
// the touched IDs lets us detect conflicting operations and mark the
// overwritten rows in one pass, without allocating per script.
size_t markOverrides(const ScriptFields& previous, const ScriptFieldPatch& patch, FieldMask& changed) {
    if (patch.reset.size() > ScriptFields::maxPerScript - patch.fields.size() ||
        (patch.fields.empty() && patch.reset.empty()))
        throw std::invalid_argument("Expected 1 to 64 field operations");
    std::array<uint32_t,ScriptFields::maxPerScript> ids;
    auto keys = std::span(ids).first(patch.fields.size()+patch.reset.size());
    auto out = std::ranges::copy(patch.reset,keys.begin()).out;
    for (const auto& value : patch.fields) *out++ = value.id;
    std::ranges::sort(keys);
    if (!keys.front() || std::ranges::adjacent_find(keys) != keys.end())
        throw std::invalid_argument("Expected distinct nonzero field IDs");
    const auto existing = previous.forScript(patch.script);
    size_t matches = 0;
    for (const auto& old : existing) {
        while (!keys.empty() && keys.front() < old.id) keys = keys.subspan(1);
        if (keys.empty()) break;
        if (old.id == keys.front()) {
            changed.set(size_t(&old-previous.all().data()));
            ++matches;
            keys = keys.subspan(1);
        }
    }
    if (existing.size()-matches+patch.fields.size() > ScriptFields::maxPerScript)
        throw std::invalid_argument("Too many fields on a script");
    return matches;
}
} // namespace

template<class Edit>
void Session::changeScriptFields(Revision expected, std::span<const Edit> edits) {
    constexpr bool patch = std::is_same_v<Edit,ScriptFieldPatch>;
    require(expected);
    if (edits.empty() || edits.size() > 1024) throw std::invalid_argument("Expected 1 to 1024 component edits");
    const auto key = [](const Edit& edit) { return std::pair{edit.entity.slot,edit.script}; };
    std::vector<Edit> sorted;
    if (edits.size() > 1) {
        sorted.assign(edits.begin(),edits.end());
        std::ranges::sort(sorted,{},key);
        edits = sorted;
    }

    // An object can have several scripts in this transaction. Merge them
    // before enforcing the per-object limit and keep just one undo block.
    Entry entry{Kind::Fields,selected,selected};
    while (!edits.empty()) {
        const auto entity = edits.front().entity;
        const auto id = editing->id(entity);
        const auto& object = authored.objects[entity.slot];
        const auto& previous = object.scriptFields;
        size_t count = previous.all().size();
        [[maybe_unused]] FieldMask changed;
        size_t end = 0;
        while (end < edits.size() && edits[end].entity.slot == entity.slot) {
            const auto& edit = edits[end];
            if (edit.entity != entity) throw std::invalid_argument("Stale script target");
            if (end && edit.script == edits[end-1].script) throw std::invalid_argument("Duplicate script replacement");
            if (!std::ranges::contains(object.scripts,edit.script)) throw std::invalid_argument("Script is not attached");
            if (edit.fields.size() > ScriptFields::maxPerScript ||
                !std::ranges::all_of(edit.fields,[&](const auto& f) { return f.script == edit.script; }))
                throw std::invalid_argument("Invalid script field replacement");
            if constexpr (patch) count -= markOverrides(previous,edit,changed);
            else count -= previous.forScript(edit.script).size();
            count += edit.fields.size();
            ++end;
        }
        if (count > ScriptFields::maxPerObject) throw std::invalid_argument("Too many script fields on an object");
        const auto group = edits.first(end);
        std::vector<ScriptField> values;
        values.reserve(count);
        for (const auto& field : previous.all()) {
            if constexpr (patch) {
                if (changed.test(size_t(&field-previous.all().data()))) continue;
            } else if (std::ranges::binary_search(group,field.script,{},&Edit::script)) continue;
            values.push_back(field);
        }
        for (const auto& edit : group)
            values.insert(values.end(),edit.fields.begin(),edit.fields.end());
        ScriptFields next(std::move(values));
        if (next != previous) {
            next.validateReferences(*editing);
            entry.fieldChanges.push_back({id,previous,std::move(next)});
        }
        edits = edits.subspan(end);
    }
    if (!entry.fieldChanges.empty()) commit(std::move(entry));
}

void Session::setComponents(Revision expected, Entity entity, std::optional<Mesh> mesh,
                            std::optional<Camera> camera, std::optional<PointLight> light) {
    require(expected);
    if (!editing->contains(entity)) throw std::invalid_argument("Stale component target");
    const auto& original = authored.objects[entity.slot];
    if (original.mesh == mesh && original.camera == camera && original.light == light) return;
    Object next{original.transform,original.name,std::move(mesh),camera,light,original.scripts,original.scriptFields,original.body};
    next.validateComponents();
    if (library && next.mesh) library->validate(*next.mesh);
    Entry entry{Kind::Components,selected,selected};
    entry.records.reserve(2);
    entry.records.push_back({entity.slot,original});
    entry.records.push_back({entity.slot,std::move(next)});
    commit(std::move(entry));
}

ObjectId Session::create(Revision expected, Object object) {
    Creation single{std::move(object),{}};
    return insert(expected,{&single,1});
}

ObjectId Session::createBatch(Revision expected, std::vector<Creation> objects) {
    return insert(expected,objects);
}

ObjectId Session::insert(Revision expected, std::span<Creation> objects) {
    require(expected);
    if (objects.empty()) throw std::invalid_argument("Empty creation batch");
    if (objects.size() > Document::maxObjects-editing->size()) throw std::length_error("Scene is full");
    if (objects.size() > UINT64_MAX-authored.lastId) throw std::overflow_error("Scene ID space exhausted");
    const auto first = authored.lastId+1;
    Entry entry{Kind::Insert,selected,first};
    entry.records.reserve(objects.size());
    for (uint32_t i = 0; i < objects.size(); ++i) {
        auto& [object,parentIndex,references] = objects[i];
        auto& pose = object.transform;
        if (pose.id) throw std::invalid_argument("New objects must have an unassigned ID");
        if (parentIndex) {
            if (pose.parent || *parentIndex >= objects.size())
                throw std::invalid_argument("Invalid parent index in creation batch");
            pose.parent = first+*parentIndex;
        } else if (pose.parent > authored.lastId) {
            // Never interpret a guessed future ID as a reference to a new
            // object. Missing older IDs are caught by graph compilation.
            throw std::invalid_argument("Missing creation parent");
        }
        object.scriptFields.validateReferences(*editing);
        if (!references.empty()) {
            const auto prior = object.scriptFields.all();
            if (references.size() > ScriptFields::maxPerObject-prior.size())
                throw std::invalid_argument("Too many draft script references");
            std::vector<ScriptField> values(prior.begin(),prior.end());
            for (const auto& ref : references) {
                if (ref.targetIndex >= objects.size()) throw std::invalid_argument("Invalid script reference index");
                values.push_back({ref.script,ref.field,ObjectReference{first+ref.targetIndex}});
            }
            object.scriptFields = ScriptFields(std::move(values));
        }
        if (library && object.mesh) library->validate(*object.mesh);
        pose.id = first+i;
        entry.records.push_back({editing->size()+i,std::move(object)});
    }
    commit(std::move(entry));
    return first;
}

ObjectId Session::group(Revision expected, std::span<const Entity> members, std::string_view name,
                        std::optional<glm::mat4> pivot, BodyComponent body) {
    require(expected);
    if (members.empty() || members.size()>1024) throw std::invalid_argument("Expected 1 to 1024 scene group members");
    if (editing->size()>=Document::maxObjects) throw std::length_error("Scene is full");
    if (authored.lastId==UINT64_MAX) throw std::overflow_error("Scene ID space exhausted");
    Object::validateName(name);
    const auto id=authored.lastId+1;
    Object root{{id,0},std::string(name)};
    root.body=std::move(body);
    auto& matrix=root.transform.local;
    if (pivot) matrix=*pivot;
    else matrix[3]=editing->world(members.front())[3];
    root.validateComponents();
    // Check invertibility before taking the inverse. The graph also
    // verifies the final float matrices, including every descendant.
    const auto basis=glm::dmat4(matrix);
    const auto det=glm::determinant(basis);
    if (!std::isfinite(det) || det==0) throw std::invalid_argument("Invalid group matrix");
    const auto inverse=glm::inverse(basis);
    Entry entry{Kind::Group,selected,id};
    entry.before.reserve(members.size());
    entry.after.reserve(members.size());
    for (const auto member : members) {
        const auto& world=editing->world(member);
        const auto& object=authored.objects[member.slot];
        if (object.body) throw std::invalid_argument("A physics body must remain a scene root");
        entry.before.push_back(object.transform);
        entry.after.push_back({object.transform.id,id,glm::mat4(inverse*glm::dmat4(world))});
    }
    entry.records.push_back({editing->size(),std::move(root)});
    commit(std::move(entry));
    return id;
}

ObjectId Session::duplicate(Revision expected, Entity subtree) {
    require(expected);
    const auto slots = editing->subtree(subtree);
    if (slots.size() > Document::maxObjects-editing->size()) throw std::length_error("Scene is full");
    if (slots.size() > UINT64_MAX-authored.lastId) throw std::overflow_error("Scene ID space exhausted");
    const auto first = authored.lastId+1;
    Entry entry{Kind::Insert,selected,first};
    entry.records.reserve(slots.size());
    const auto parent=authored.objects[subtree.slot].transform.parent;
    detail::copyBranch(*editing,authored,slots,first,parent,[](ObjectId id){return id;},
        [&](uint32_t i,Object object) {entry.records.push_back({editing->size()+i,std::move(object)});});
    commit(std::move(entry));
    return first;
}

// Two bits per slot, at most 64 KiB for 262,144 objects. A field edit
// updates the reference bit. A binding change updates the actor bit.
void Session::indexReferences(uint32_t slot) noexcept {
    const auto fields = authored.objects[slot].scriptFields.all();
    const auto found = std::ranges::any_of(fields,[](const ScriptField& field) {
        const auto* ref = std::get_if<ObjectReference>(&field.value);
        return ref && ref->id;
    });
    const auto mask = uint64_t{1} << (slot%64);
    auto& word = rowIndex[slot/64].references;
    if (found) word |= mask;
    else word &= ~mask;
}

void Session::indexActor(uint32_t slot) noexcept {
    const auto& object=authored.objects[slot];
    const auto mask=uint64_t{1} << (slot%64);
    auto& word=rowIndex[slot/64].actors;
    if (object.body || !object.scripts.empty()) word |= mask;
    else word &= ~mask;
}

void Session::rebuildIndices() noexcept {
    bodies=0;
    for (uint32_t slot=0; slot<editing->size(); ++slot) {
        indexReferences(slot);
        indexActor(slot);
        bodies+=uint32_t(bool(authored.objects[slot].body));
    }
}

std::vector<uint32_t> Session::playSlots() const {
    std::vector<uint32_t> result;
    collectPlaySlots(result);
    return result;
}

void Session::playSlots(std::pmr::vector<uint32_t>& result) const {
    result.clear();
    collectPlaySlots(result);
}

template<class Slots> void Session::collectPlaySlots(Slots& result) const {
    if (expanded()) {
        const auto& objects=document().objects;
        size_t count{};
        for (const auto& object : objects) count+=size_t(object.body || !object.scripts.empty());
        result.reserve(count);
        for (auto slot : simulation->ordered)
            if (objects[slot].body || !objects[slot].scripts.empty()) result.push_back(slot);
        return;
    }
    // A dense script set can reuse the graph's sorted ID index. Sparse
    // scenes pay one word scan and only visit the slots with components.
    size_t count{}, owners{};
    for (const auto& flags : rowIndex) {
        count+=std::popcount(flags.actors);
        owners+=std::popcount(flags.references & flags.actors);
    }
    if (!count) return;
    // The host appends distinct read-only targets. Allow for one per
    // referring object without scanning every field or assuming uniqueness.
    result.reserve(std::min(count+owners,authored.objects.size()));
    if (count>=rowIndex.size()) {
        for (auto slot : world().ordered)
            if ((rowIndex[slot/64].actors >> (slot%64)) & 1u) result.push_back(slot);
    } else {
        for (uint32_t i=0;i<rowIndex.size();++i)
            for (auto bits=rowIndex[i].actors;bits;bits&=bits-1)
                result.push_back(i*64+uint32_t(std::countr_zero(bits)));
        const auto ids=world().objectIds();
        auto byId=[&](uint32_t slot) { return ids[slot]; };
        if (!std::ranges::is_sorted(result,{},byId)) std::ranges::sort(result,{},byId);
    }
}

void Session::shiftIndex(const SlotSet& rows, bool inserting) noexcept {
    // Move whole runs, splitting only at source or destination word
    // boundaries. Source and destination can overlap within one word.
    const auto move=[&](uint32_t from,uint32_t to,uint32_t count) {
        while (count) {
            const uint32_t src=inserting ? 1+(from+count-1)%64 : 64-from%64;
            const uint32_t dst=inserting ? 1+(to+count-1)%64 : 64-to%64;
            const auto step=std::min(count,std::min(src,dst));
            count-=step;
            const auto a=inserting ? from+count : from;
            const auto b=inserting ? to+count : to;
            const auto old=rowIndex[a/64];
            auto& target=rowIndex[b/64];
            const auto mask=(UINT64_MAX >> (64-step)) << (b%64);
            const auto replace=[&](uint64_t bits,uint64_t& word) {
                word=(word & ~mask) | (((bits >> (a%64)) << (b%64)) & mask);
            };
            replace(old.references,target.references);
            replace(old.actors,target.actors);
            if (!inserting) {
                from+=step;
                to+=step;
            }
        }
    };
    const auto after=editing->size();
    rows.moveRuns(inserting ? after : after+rows.count,inserting,move);
    if (inserting) {
        for (uint32_t i=0;i<rows.count;++i) {
            indexReferences(rows[i]);
            indexActor(rows[i]);
        }
    } else {
        if (after%64) {
            auto& last=rowIndex[after/64];
            const auto mask=(uint64_t{1} << (after%64))-1;
            last.references &= mask;
            last.actors &= mask;
        }
        for (auto i=(after+63)/64;i<(after+rows.count+63)/64;++i) rowIndex[i]={};
    }
}

void Session::erase(Revision expected, Entity subtree) {
    require(expected);
    eraseSlots(editing->subtree(subtree));
}

std::vector<ObjectId> Session::editBranches(Revision expected, std::span<const Entity> roots, bool copy) {
    require(expected);
    if (roots.empty() || roots.size()>1024) throw std::invalid_argument("Expected 1 to 1024 branches");
    if (roots.size()==1) {
        if (copy) return {duplicate(expected,roots.front())};
        erase(expected,roots.front());
        return {};
    }
    // Use one dense mapping for all branches. Even at the document limit
    // this needs 1 MiB. Build and validate everything before publication.
    std::vector<uint32_t> slots, remap(editing->size()), offsets;
    offsets.reserve(roots.size());
    for (const auto root : roots) {
        offsets.push_back(uint32_t(slots.size()));
        for (auto slot : editing->subtree(root)) {
            if (remap[slot]) throw std::invalid_argument("Overlapping scene branches");
            slots.push_back(slot);
            remap[slot]=uint32_t(slots.size());
        }
    }
    if (!copy) {
        eraseSlots(std::move(slots));
        return {};
    }
    if (slots.size()>Document::maxObjects-editing->size()) throw std::length_error("Scene is full");
    if (slots.size()>UINT64_MAX-authored.lastId) throw std::overflow_error("Scene ID space exhausted");
    const auto first=authored.lastId+1;
    Entry entry{Kind::Insert,selected,first};
    entry.records.reserve(slots.size());
    auto replace=[&](ObjectId id) {
        if (!id) return id;
        const auto mapped=remap[editing->find(id).slot];
        return mapped ? authored.lastId+mapped : id;
    };
    for (uint32_t i=0;i<slots.size();++i) {
        auto item=authored.objects[slots[i]];
        item.transform.id=first+i;
        item.transform.parent=replace(item.transform.parent);
        item.scriptFields=item.scriptFields.mapReferences(replace);
        entry.records.push_back({editing->size()+i,std::move(item)});
    }
    std::vector<ObjectId> result;
    result.reserve(offsets.size());
    for (auto offset : offsets) result.push_back(first+offset);
    commit(std::move(entry));
    return result;
}

void Session::eraseSlots(std::vector<uint32_t> slots) {
    std::ranges::sort(slots);
    Entry entry{Kind::Erase,selected,selected};
    entry.records.reserve(slots.size());
    for (auto index : slots) {
        const auto& object = authored.objects[index];
        if (object.transform.id == selected) entry.next = 0;
        entry.records.push_back({index,object});
    }
    for (uint32_t i=0; i<rowIndex.size(); ++i) {
        for (auto bits=rowIndex[i].references; bits; bits &= bits-1) {
            const auto slot = i*64+uint32_t(std::countr_zero(bits));
            if (std::ranges::binary_search(slots,slot)) continue;
            const auto& object = authored.objects[slot];
            auto next = object.scriptFields.mapReferences([&](ObjectId id) {
                return std::ranges::binary_search(slots,editing->find(id).slot) ? ObjectId{} : id;
            });
            if (next != object.scriptFields)
                entry.fieldChanges.push_back({object.transform.id,object.scriptFields,std::move(next)});
        }
    }
    commit(std::move(entry));
}

void Session::commit(Entry action) {
    action.bytes = (action.before.capacity()+action.after.capacity())*sizeof(Transform) +
                   action.records.capacity()*sizeof(Saved) + action.bodyChanges.capacity()*sizeof(BodyChange) +
                   (action.oldScripts.capacity()+action.newScripts.capacity())*sizeof(AssetId) +
                   action.fieldChanges.capacity()*sizeof(FieldChange)+action.oldFields.storageBytes()+action.newFields.storageBytes();
    if (action.physics) action.bytes += sizeof(*action.physics);
    if (action.environment) action.bytes += sizeof(*action.environment);
    if (action.name)
        action.bytes += sizeof(NameChange)+action.name->before.capacity()+action.name->after.capacity()+2;
    for (const auto& edit : action.bodyChanges)
        action.bytes += edit.before.storageBytes()+edit.after.storageBytes();
    for (const auto& edit : action.fieldChanges)
        action.bytes += edit.before.storageBytes()+edit.after.storageBytes();
    for (const auto& record : action.records) {
        action.bytes += record.object.name.capacity()+1;
        action.bytes += record.object.scripts.capacity()*sizeof(AssetId);
        action.bytes += record.object.scriptFields.storageBytes()+record.object.body.storageBytes();
        action.bodyRecords+=uint32_t(bool(record.object.body));
        if (record.object.mesh) action.bytes += record.object.mesh->materials.capacity()*sizeof(AssetId);
    }
    if (action.bytes > budget) throw std::length_error("Edit exceeds undo memory budget");
    action.previousContent = content;
    if (contentSerial==UINT64_MAX) throw std::overflow_error("Document identities exhausted");
    action.nextContent = contentSerial+1;
    execute(action,true);
    ++contentSerial;

    // From here on no allocation can fail. A rejected operation must not
    // evict existing history or discard a redo branch.
    static_assert(std::is_nothrow_move_constructible_v<Entry> && std::is_nothrow_move_assignable_v<Entry>);
    while (history.size() > cursor) {
        retained -= history.back().bytes;
        history.pop_back();
    }
    while (history.size() >= maxActions || retained > budget-action.bytes) {
        retained -= history.front().bytes;
        history.erase(history.begin());
    }
    retained += action.bytes;
    history.push_back(std::move(action));
    cursor = history.size();
}

void Session::execute(const Entry& action, bool forward) {
    OutlineRange range{};
    bool refreshOutline = action.kind != Kind::Fields && action.kind != Kind::Transform;
    uint32_t changedSlot = UINT32_MAX;
    if (action.kind == Kind::Physics) {
        authored.physics = forward ? action.physics->after : action.physics->before;
        refreshOutline = false;
    } else if (action.kind == Kind::Environment) {
        authored.environment=forward ? action.environment->after : action.environment->before;
        refreshOutline = false;
    } else if (action.kind == Kind::Name) {
        const auto entity = editing->find(action.name->object);
        if (!entity) throw std::logic_error("Missing name target");
        auto value = forward ? action.name->after : action.name->before;
        authored.objects[entity.slot].name.swap(value);
        changedSlot = entity.slot;
    } else if (action.kind == Kind::Components) {
        const auto& record = action.records[forward ? 1 : 0];
        auto& current = authored.objects.at(record.slot);
        if (current.transform.id != record.object.transform.id)
            throw std::logic_error("Missing component target");
        auto next = record.object;
        static_assert(std::is_nothrow_move_assignable_v<Object>);
        current = std::move(next);
        changedSlot = record.slot;
        ++components;
    } else if (action.kind == Kind::Bodies) {
        // Check the final count, not the order of removals and insertions.
        // Validate the entire group before changing any shared pointer.
        auto count=bodies;
        for (const auto& change : action.bodyChanges) {
            const auto& object=authored.objects.at(change.slot);
            if (object.transform.id!=change.object) throw std::logic_error("Missing physics body target");
            const auto& next=forward ? change.after : change.before;
            if (next) next.validateRoot(object.transform);
            count+=uint32_t(bool(next));
            count-=uint32_t(bool(object.body));
        }
        if (count>body::maxCount) throw std::length_error("Physics body limit exceeded");
        static_assert(std::is_nothrow_copy_assignable_v<BodyComponent>);
        for (const auto& change : action.bodyChanges) {
            authored.objects[change.slot].body = forward ? change.after : change.before;
            indexActor(change.slot);
        }
        bodies=count;
        if (action.bodyChanges.size()==1) changedSlot=action.bodyChanges.front().slot;
    } else if (action.kind == Kind::Fields) {
        // Validate every target before the first assignment. Undo and
        // redo only swap immutable blocks and never allocate script arrays.
        for (const auto& change : action.fieldChanges)
            if (!editing->find(change.object)) throw std::logic_error("Missing field owner");
        for (const auto& change : action.fieldChanges) {
            const auto slot = editing->find(change.object).slot;
            authored.objects[slot].scriptFields = forward ? change.after : change.before;
            indexReferences(slot);
        }
    } else if (action.kind == Kind::Scripts) {
        const auto entity = editing->find(action.scriptTarget);
        if (!entity) throw std::logic_error("Missing script attachment target");
        auto scripts = forward ? action.newScripts : action.oldScripts;
        authored.objects[entity.slot].scripts.swap(scripts);
        authored.objects[entity.slot].scriptFields = forward ? action.newFields : action.oldFields;
        indexReferences(entity.slot);
        indexActor(entity.slot);
        changedSlot = entity.slot;
    } else if (action.kind == Kind::Transform) {
        const auto& poses = forward ? action.after : action.before;
        std::vector<TransformEdit> batch;
        batch.reserve(poses.size());
        for (const auto& pose : poses) {
            const auto entity = editing->find(pose.id);
            if (!entity) throw std::invalid_argument("Missing transform target");
            if (const auto& part=authored.objects[entity.slot].body) part.validateRoot(pose);
            TransformEdit update{entity,pose.local,{}};
            if (authored.objects[entity.slot].transform.parent != pose.parent) {
                refreshOutline = true;
                if (poses.size()==1) range = {entity.slot,1,1};
                const auto parent = editing->find(pose.parent);
                if (pose.parent && !parent) throw std::invalid_argument("Missing transform parent");
                update.parent = parent;
            }
            batch.push_back(update);
        }
        editing->apply(batch);
        for (size_t i = 0; i < poses.size(); ++i) authored.objects[batch[i].entity.slot].transform = poses[i];
    } else if (action.kind==Kind::Group) changeGroup(action,forward);
    else range = changeMembership(action,forward == (action.kind == Kind::Insert));
    selected = forward ? action.next : action.previous;
    content = forward ? action.nextContent : action.previousContent;
    if (refreshOutline) recordOutline(changedSlot,range,action,forward);
    ++sequence;
}

// Grouping changes both membership and retained parent links. A failed
// rebase must leave no extra object, revision, reserved ID or undo entry.
void Session::changeGroup(const Entry& action, bool adding) {
    const auto& saved=action.records.front();
    const auto& root=saved.object.transform;
    const auto& poses=adding ? action.after : action.before;
    auto& objects=authored.objects;
    if (objects.size()!=size_t(saved.slot)+(adding ? 0u : 1u))
        throw std::logic_error("Invalid scene group slot");
    if (adding) {
        if (action.bodyRecords>body::maxCount-bodies) throw std::length_error("Physics body limit exceeded");
        auto incoming=saved.object;
        const auto count=objects.size()+1;
        if (count>editing->capacity || count>objects.capacity()) {
            // Reserve a new graph privately. Keep the old graph and the
            // object array untouched until the last allocation succeeds.
            std::vector<Transform> originals;
            originals.reserve(objects.size());
            for (const auto& object : objects) originals.push_back(object.transform);
            auto next=std::make_unique<TransformGraph>(originals,std::pmr::get_default_resource(),editCapacity(count));
            next->changeGroup(root,poses,true);
            auto bits=rowIndex;
            bits.resize((next->capacity+63)/64);
            objects.reserve(next->capacity);
            rowIndex.swap(bits);
            editing=std::move(next);
        } else editing->changeGroup(root,poses,true);

        static_assert(std::is_nothrow_move_constructible_v<Object>);
        objects.push_back(std::move(incoming));
        authored.lastId=std::max(authored.lastId,root.id);
        bodies+=action.bodyRecords;
        indexReferences(saved.slot);
        indexActor(saved.slot);
    } else {
        editing->changeGroup(root,poses,false);
        bodies-=action.bodyRecords;
        rowIndex[saved.slot/64].actors &= ~(uint64_t{1} << (saved.slot%64));
        objects.pop_back();
    }
    for (const auto& pose : poses) objects[editing->find(pose.id).slot].transform=pose;
}

// Retain the graph, world transforms and component storage whenever
// the new document fits the capacity reserved by its last compilation.
void Session::changeRows(const Entry& action, bool inserting, const SlotSet& rows) {
    auto& objects = authored.objects;
    const auto& records = action.records;
    const auto count=rows.count, before=editing->size();

    // Validate saved references against the prospective object set before
    // either vector moves. Creation, duplication and instantiation assign
    // consecutive IDs. Verify the candidate ID in place. Undoing an erase
    // can restore unrelated IDs, so keep the sparse lookup as a fallback.
    const auto firstId=records.front().object.transform.id;
    std::optional<std::vector<ObjectId>> restored;
    const auto survives = [&](Entity e) {
        return e && (inserting || !rows.contains(e.slot));
    };
    const auto validate = [&](const ScriptFields& fields) {
        for (const auto& field : fields.all()) {
            const auto* ref = std::get_if<ObjectReference>(&field.value);
            if (!ref || !ref->id) continue;
            if (inserting && ref->id>=firstId) {
                const auto offset=ref->id-firstId;
                if (offset<count && records[size_t(offset)].object.transform.id==ref->id) continue;
            }
            if (survives(editing->find(ref->id))) continue;
            if (inserting && !restored) {
                auto& ids=restored.emplace();
                ids.reserve(count);
                for (const auto& record : records) ids.push_back(record.object.transform.id);
                if (!std::ranges::is_sorted(ids)) std::ranges::sort(ids);
            }
            if (!restored || !std::ranges::binary_search(*restored,ref->id))
                throw std::invalid_argument("Missing script object reference");
        }
    };
    for (const auto& edit : action.fieldChanges) {
        if (!survives(editing->find(edit.object))) throw std::logic_error("Missing script reference owner");
        validate(inserting ? edit.before : edit.after);
    }
    static_assert(std::is_nothrow_move_assignable_v<Object> && std::is_nothrow_copy_assignable_v<ScriptFields>);
    if (inserting) {
        std::vector<Transform> poses;
        std::vector<Object> incoming;
        poses.reserve(count);
        // An append can construct the document's copies directly in the
        // reserved tail. For an undo that opens gaps, stage those records
        // separately so no existing object moves until the graph accepts
        // the transaction. Neither path publishes a partial append.
        const bool append=rows.first==before;
        auto& staged=append ? objects : incoming;
        if (!append) incoming.reserve(count);
        auto lastId = authored.lastId;
        try {
            for (const auto& record : records) {
                const auto& object = record.object;
                object.validateComponents();
                validate(object.scriptFields);
                staged.push_back(object);
                poses.push_back(object.transform);
                lastId = std::max(lastId,object.transform.id);
            }
            if (!append) objects.resize(before+count);
            editing->insertRows(rows,poses);
        } catch (...) {
            objects.resize(before);
            throw;
        }
        if (!append) {
            rows.open(objects);
            for (uint32_t i=0;i<count;++i) objects[rows[i]]=std::move(incoming[i]);
        }
        authored.lastId = lastId;
    } else {
        for (uint32_t i=0; i<count; ++i)
            if (objects[rows[i]].transform.id != records[i].object.transform.id)
                throw std::logic_error("Scene history refers to a different object");
        editing->eraseRows(rows);
        rows.close(objects);
    }
    shiftIndex(rows,inserting);
    for (const auto& edit : action.fieldChanges) {
        const auto slot = editing->find(edit.object).slot;
        objects[slot].scriptFields = inserting ? edit.before : edit.after;
        indexReferences(slot);
    }
}

Session::OutlineRange Session::changeMembership(const Entry& action, bool inserting) {
    auto& objects = authored.objects;
    const auto& records = action.records;
    if (records.empty() || (!inserting && records.size() > objects.size()))
        throw std::logic_error("Invalid history record count");
    const auto count = inserting ? objects.size()+records.size() : objects.size()-records.size();
    if (count > Document::maxObjects) throw std::length_error("Scene is full");

    if (inserting && action.bodyRecords>body::maxCount-bodies) throw std::length_error("Physics body limit exceeded");
    const SlotSet rows(records,uint32_t(inserting ? count : objects.size()));
    OutlineRange range{};
    if (rows.adjacent()) range={rows.first,inserting ? 0u : rows.count,inserting ? rows.count : 0u};
    if (count<=editing->capacity && count<=objects.capacity()) {
        changeRows(action,inserting,rows);
        bodies=inserting ? bodies+action.bodyRecords : bodies-action.bodyRecords;
        return range;
    }
    if (!inserting) throw std::logic_error("Invalid edit storage capacity");

    // Retained records are already validated. Build the new graph using
    // just their transforms. The incoming records own their names and
    // share unchanged ID lists and fields with the undo entry.
    std::vector<Transform> poses;
    poses.reserve(count);
    std::vector<Object> incoming;
    incoming.reserve(records.size());
    auto lastId = authored.lastId;
    size_t source{}, saved{};
    for (size_t i=0; i<count; ++i) {
        if (saved < records.size() && records[saved].slot == i) {
            const auto& object = records[saved++].object;
            object.validateComponents();
            incoming.push_back(object);
            poses.push_back(object.transform);
            lastId = std::max(lastId,object.transform.id);
        } else poses.push_back(objects.at(source++).transform);
    }
    auto compiled = std::make_unique<TransformGraph>(poses,std::pmr::get_default_resource(),editCapacity(count));
    std::vector<RowFlags> preparedRows((compiled->capacity+63)/64);
    for (const auto& object : incoming) object.scriptFields.validateReferences(*compiled);
    std::vector<uint32_t> subjects;
    subjects.reserve(action.fieldChanges.size());
    for (const auto& edit : action.fieldChanges) {
        const auto subject = compiled->find(edit.object);
        if (!subject) throw std::logic_error("Missing script reference owner");
        subjects.push_back(subject.slot);
        edit.before.validateReferences(*compiled);
    }

    // Reserve and resize have the strong guarantee. Once storage is
    // available the remaining moves cannot throw.
    static_assert(std::is_nothrow_move_constructible_v<Object> && std::is_nothrow_move_assignable_v<Object>);
    objects.reserve(compiled->capacity);
    objects.resize(count);
    rows.open(objects);
    for (uint32_t i=0; i<rows.count; ++i) objects[rows[i]]=std::move(incoming[i]);
    for (size_t i=0; i<subjects.size(); ++i)
        objects[subjects[i]].scriptFields = action.fieldChanges[i].before;
    authored.lastId = lastId;
    editing = std::move(compiled);
    rowIndex.swap(preparedRows);
    rebuildIndices();
    return range;
}

void Session::undo(Revision expected) {
    require(expected);
    if (!canUndo()) throw std::logic_error("No scene edit to undo");
    execute(history[cursor-1],false);
    --cursor;
}

void Session::redo(Revision expected) {
    require(expected);
    if (!canRedo()) throw std::logic_error("No scene edit to redo");
    execute(history[cursor],true);
    ++cursor;
}

void Session::enterPlay(Revision expected) {
    enterPlay(expected,{});
}

void Session::enterPlay(Revision expected, std::span<const PlayReserve> requests, size_t byteLimit) {
    enterLevel(expected,requests,byteLimit,Document::maxObjects,{});
}

void Session::enterLevel(Revision expected, std::span<const PlayReserve> requests, size_t byteLimit,
                         uint32_t objectLimit, std::stop_token cancel) {
    require(expected);
    if (sequence==UINT64_MAX-1) throw std::overflow_error("No revision left to leave play");
    // Reserve all per-slot propagation storage before transferring the
    // graph's scratch buffers. Startup failure leaves the editor intact.
    // Transfer the display by pointer. Moving even an empty vector can
    // allocate an iterator proxy in checked standard library builds.
    auto initial=std::make_unique<PlayDisplay>();
    // A level has no editor history to restore. Before touching its
    // prepared graph, allocate the empty world that remains on retirement.
    // The empty graph also supplies a distinct play generation.
    auto empty=graphStorage ? Document{}.compile(graphStorage.get()) : nullptr;
    if (requests.empty()) {
        initial->flags.resize(editing->size());
        initial->affected.reserve(editing->size());
        if (!empty) simulation=editing->forkPlay();
    } else {
        simulation=preparePopulation(*initial,requests,byteLimit,objectLimit,cancel);
    }
    if (empty) {
        if (!simulation) {
            std::swap(empty->token,editing->token);
            simulation=std::move(editing);
        }
        editing=std::move(empty);
    }
    display=std::move(initial);
    if (expanded()) touchOutline();
    ++sequence;
}

void Session::leavePlay(Revision expected,RetiredWorld* retired) {
    require(expected,true);
    if (retired && !retired->empty()) throw std::logic_error("Retirement still holds a world");
    if (expanded()) touchOutline();
    else if (!graphStorage) editing->exchangeScratch(*simulation);
    if (graphStorage) {
        // This is a private one-shot level. Transfer the payload before
        // releasing the display. An old Session reference may inspect the
        // empty world, but cannot begin a new play or edit the document.
        if (retired) retired->objects.swap(authored.objects);
        else authored.objects.clear();
        authored.lastId=0;
        authored.physics.reset();
        authored.environment.reset();
        rowIndex.clear();
        bodies=0;
        selected=0;
        lastMigration={};
        retiredLevel=true;
    }
    if (retired) {
        retired->graphStorage=graphStorage;
        retired->simulation=std::move(simulation);
        retired->display=std::move(display);
    } else simulation.reset();
    display.reset();
    ++sequence;
}

bool Session::visible(Entity entity) const {
    if (!world().contains(entity)) throw std::invalid_argument("Invalid visibility target");
    return !playing() || display->flags[entity.slot]==0;
}

bool Session::localVisible(Entity entity) const {
    if (!world().contains(entity)) throw std::invalid_argument("Invalid visibility target");
    return !playing() || !(display->flags[entity.slot]&hiddenSelf);
}

namespace {
// Set only while handling a batch. Clear before the next reader, even
// when validation of a later row or the transform graph fails.
constexpr uint8_t marked=4;
}

void Session::simulate(std::span<const TransformEdit> batch, WorkBatch* workers,
                       std::span<const VisibilityEdit> visibility) {
    if (!playing()) throw std::logic_error("No play session");
    // Preserve the registered branches for their whole play generation.
    // Ordinary objects outside the reserves can still be reparented.
    if (hasPool()) {
        const auto member=[&](Entity e) {
            return simulation->contains(e) && display->pool->members[e.slot]!=ordinarySlot;
        };
        for (const auto& edit : batch)
            if (edit.parent && (member(edit.entity) || member(*edit.parent)) &&
                (!simulation->contains(edit.entity) || simulation->parent(edit.entity)!=*edit.parent))
                throw std::invalid_argument("Cannot reparent a reserved branch");
    }
    if (visibility.empty() && display->hidden==0) {
        simulation->apply(batch,{},workers);
        return;
    }
    if (display->version==UINT64_MAX) throw std::overflow_error("Play visibility revision exhausted");
    auto& flags=display->flags;
    size_t validated=0;
    bool changed=false;
    try {
        for (const auto& edit : visibility) {
            if (!simulation->contains(edit.entity)) throw std::invalid_argument("Invalid visibility target");
            auto& flag=flags[edit.entity.slot];
            if (flag&marked) throw std::invalid_argument("Repeated visibility edit");
            changed |= ((flag&hiddenSelf)==0)!=edit.visible;
            flag |= marked;
            ++validated;
        }
        simulation->apply(batch,{},workers);
    } catch (...) {
        for (const auto& edit : visibility.first(validated)) flags[edit.entity.slot]&=uint8_t(~marked);
        throw;
    }
    for (const auto& edit : visibility) flags[edit.entity.slot]&=uint8_t(~marked);
    const bool reparented=!batch.empty() && simulation->lastReparent==simulation->revision();
    if (changed || (reparented && display->hidden)) inheritVisibility(batch,visibility,reparented);
}

void Session::inheritVisibility(std::span<const TransformEdit> poses,
                                std::span<const VisibilityEdit> visibility, bool reparented) noexcept {
    const auto& graph=*simulation;
    const auto& links=graph.links;
    auto& flags=display->flags;
    auto& affected=display->affected;
    affected.clear();
    auto include=[&](uint32_t slot) {
        if (flags[slot]&marked) return;
        flags[slot]|=marked;
        affected.push_back(slot);
    };
    for (const auto& edit : visibility) {
        auto slot=edit.entity.slot;
        if (((flags[slot]&hiddenSelf)==0)==edit.visible) continue;
        flags[slot]^=hiddenSelf;
        if (edit.visible) --display->hidden;
        else ++display->hidden;
        include(slot);
    }
    if (reparented)
        for (const auto& pose : poses)
            if (pose.parent) include(pose.entity.slot);

    // Take the union before walking parent first. Even a reversed batch
    // covering every node of one deep chain touches each link a bounded
    // number of times. No recursion, sorting or per-frame allocation.
    constexpr auto none=TransformGraph::none;
    for (size_t i=0;i<affected.size();++i)
        for (auto child=links[affected[i]].first;child!=none;child=links[child].next) include(child);
    for (const auto root : affected) {
        if (!(flags[root]&marked)) continue;
        auto parent=links[root].parent;
        if (parent!=none && (flags[parent]&marked)) continue;
        for (auto slot=root;slot!=none;slot=graph.nextInBranch(root,slot)) {
            parent=links[slot].parent;
            flags[slot]&=hiddenSelf;
            if (parent!=none && flags[parent]) flags[slot]|=hiddenAncestor;
        }
    }
    ++display->version;
}

} // namespace cosmic::scene
