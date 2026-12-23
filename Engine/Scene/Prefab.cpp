#include "Session.hpp"
#include "BranchCopy.h"

#include <Core/BodyRules.hpp>
#include <Core/Utf8.h>
#include <algorithm>
#include <map>
#include <stdexcept>
#include <utility>

namespace cosmic::scene {
PrefabInfo::Id PrefabInfo::parseId(std::string_view value) {
    Id result;
    if (value.size()!=result.size()*2) throw std::invalid_argument("Expected a 128-bit prefab or project ID");
    auto digit=[](char c) {
        if (c>='0' && c<='9') return c-'0';
        if (c>='a' && c<='f') return c-'a'+10;
        throw std::invalid_argument("Expected lowercase hexadecimal prefab and project IDs");
    };
    for (size_t i=0; i<result.size(); ++i)
        result[i]=std::byte((digit(value[2*i])<<4)+digit(value[2*i+1]));
    return result;
}

void PrefabInfo::validate() const {
    if (id==Id{} || project==Id{})
        throw std::invalid_argument("Prefab and project IDs must be nonzero");
    const auto& text=name;
    if (text.empty() || text.size()>Prefab::maxNameBytes || !validUtf8(text) ||
        text.front()==' ' || text.back()==' ' ||
        std::ranges::any_of(text,[](unsigned char c){ return c<32 || c==127; }))
        throw std::invalid_argument("Invalid prefab name");
}

namespace {
// A lower bound stops a repeated, material-heavy placement from allocating
// several gigabytes before commit() charges the actual retained capacities.
// Root names can be replaced per placement. The final accounting includes
// them, all string capacities and the migrated field blocks.
size_t minimumPayload(const Object& object, bool root) {
    size_t bytes=object.scripts.size()*sizeof(AssetId)+object.body.storageBytes();
    if (!root) bytes+=object.name.size();
    if (object.mesh) bytes+=object.mesh->materials.size()*sizeof(AssetId);
    for (const auto& field : object.scriptFields.all()) {
        bytes+=sizeof(ScriptField);
        if (const auto* text=std::get_if<std::string>(&field.value)) bytes+=text->size();
    }
    return bytes;
}
} // namespace

Prefab::Prefab(PrefabInfo info, std::vector<Object> rows, std::vector<std::string> names)
    : identity(std::move(info)), branch(std::move(rows)), labels(std::move(names)) {
    identity.validate();
    if (branch.empty() || branch.size()>Document::maxObjects || labels.size()>Document::maxObjects-branch.size())
        throw std::invalid_argument("Invalid prefab size");
    std::vector<unsigned char> used(labels.size());
    std::vector<Transform> poses;
    poses.reserve(branch.size());
    for (const auto& object : branch) {
        const auto& t=object.transform;
        if (t.id!=poses.size()+1 || t.parent>=t.id || (t.parent==0)!=poses.empty())
            throw std::invalid_argument("Expected a single prefab root followed by its descendants in local ID order");
        object.validateComponents();
        poses.push_back(t);
        for (const auto& field : object.scriptFields.all()) {
            const auto* ref=std::get_if<ObjectReference>(&field.value);
            if (!ref || ref->id<=branch.size()) continue;
            const auto index=ref->id-branch.size()-1;
            if (index>=used.size()) throw std::invalid_argument("Prefab reference has no matching object or input");
            used[size_t(index)]=1;
        }
    }
    if (std::ranges::find(used,0)!=used.end()) throw std::invalid_argument("Unused prefab input");
    // A small parent scale in the source scene can hide an overflowing
    // detached world transform. Check the branch in its own space as well.
    (void)TransformGraph(poses);
}

Prefab Prefab::fromModel(PrefabInfo info, Document model) {
    info.validate();
    const auto count=model.objects.size();
    if (!count || count>=Document::maxObjects || model.lastId!=count || model.physics || model.environment)
        throw std::invalid_argument("Expected a dense model with room for an assembly root");

    // Imported IDs are dense but the rows need not be topologically sorted.
    // Link backwards so each parent's children retain their source order.
    constexpr uint32_t none=UINT32_MAX;
    std::vector<uint32_t> first(count+1,none), next(count);
    std::vector<uint8_t> seen(count+1);
    bool meshes=false;
    for (uint32_t i=uint32_t(count); i--;) {
        const auto& object=model.objects[i];
        const auto& t=object.transform;
        if (!t.id || t.id>count || t.parent>count || std::exchange(seen[t.id],uint8_t{1}))
            throw std::invalid_argument("Invalid model node ID or parent");
        if (object.body || object.camera || object.light || !object.scripts.empty() ||
            !object.scriptFields.all().empty())
            throw std::invalid_argument("A model may contain only transforms and mesh instances");
        meshes |= object.mesh.has_value();
        next[i]=std::exchange(first[t.parent],i);
    }
    if (!meshes) throw std::invalid_argument("Model has no mesh instances");

    std::vector<Object> rows;
    rows.reserve(count+1);
    rows.push_back({{},info.name});
    for (size_t slot=0; slot<rows.size(); ++slot) {
        auto& current=rows[slot].transform;
        const auto source=std::exchange(current.id,ObjectId(slot+1));
        for (auto i=first[source]; i!=none; i=next[i]) {
            auto& child=rows.emplace_back(std::move(model.objects[i]));
            child.transform.parent=current.id;
        }
    }
    if (rows.size()!=count+1) throw std::invalid_argument("Cycle in model hierarchy");
    return Prefab(std::move(info),std::move(rows),{});
}

size_t Prefab::storageBytes() const noexcept {
    size_t result=sizeof(Prefab)+identity.name.capacity()+1+
        branch.capacity()*sizeof(Object)+labels.capacity()*sizeof(std::string);
    for (const auto& text:labels) result+=text.capacity()+1;
    for (const auto& row:branch) {
        result+=row.name.capacity()+1+row.scripts.capacity()*sizeof(AssetId);
        if (row.mesh) result+=row.mesh->materials.capacity()*sizeof(AssetId);
        result+=row.scriptFields.storageBytes()+row.body.storageBytes();
    }
    return result;
}

Prefab Session::capturePrefab(Revision expected, Entity subtree, PrefabInfo info) const {
    require(expected);
    info.validate();
    const auto slots=editing->subtree(subtree);
    std::vector<Object> rows;
    rows.reserve(slots.size());
    std::vector<std::string> names;
    std::map<ObjectId,ObjectId> external;
    detail::copyBranch(*editing,authored,slots,1,0,
        [&](ObjectId target) {
            const auto [it,created]=external.try_emplace(target,slots.size()+1+names.size());
            if (created) names.push_back(authored.objects[editing->find(target).slot].name);
            return it->second;
        },
        [&](uint32_t,Object copy) {rows.push_back(std::move(copy));});
    return Prefab(std::move(info),std::move(rows),std::move(names));
}

Session::Instances Session::instantiate(Revision expected, const Prefab& prefab,
                                       std::span<const PrefabPlacement> placements,
                                       std::optional<std::span<const ScriptRule>> rules) {
    require(expected);
    const auto source=prefab.objects();
    if (source.empty() || placements.empty()) throw std::invalid_argument("Empty prefab placement");
    if (placements.size()>(Document::maxObjects-editing->size())/source.size()) throw std::length_error("Scene is full");
    const auto count=placements.size()*source.size();
    if (count>UINT64_MAX-authored.lastId) throw std::overflow_error("Scene ID space exhausted");
    if (source.front().body && placements.size()>body::maxCount-bodies)
        throw std::length_error("Physics body limit exceeded");

    const auto perCopy=budget/placements.size();
    size_t bytes{};
    for (const auto& object : source) {
        const auto minimum=sizeof(Saved)+minimumPayload(object,object.transform.id==1);
        if (minimum>perCopy-bytes) throw std::length_error("Edit exceeds undo memory budget");
        bytes+=minimum;
        if (library && object.mesh) library->validate(*object.mesh);
    }
    const auto first=authored.lastId+1;
    Instances result{first,uint32_t(placements.size()),uint32_t(source.size())};
    // Validate the immutable prototype once. Migrations keep local
    // references until the target table for each placement is known.
    std::vector<ScriptFields> updated;
    if (rules) {
        result.migration=preparePrefab(source,first,*rules,updated);
        result.migration.objects*=result.count;
        result.migration.fields*=result.count;
    }
    Entry entry{Kind::Insert,selected,first};
    entry.records.reserve(count);
    std::vector<ObjectId> inputs(prefab.inputs().size());
    for (const auto& placement : placements) {
        if (placement.inputs.size()!=inputs.size())
            throw std::invalid_argument("Supply one target per prefab input");
        for (size_t i=0; i<inputs.size(); ++i) inputs[i]=editing->id(placement.inputs[i]);
        const auto parent=placement.parent==Entity{} ? ObjectId{} : editing->id(placement.parent);
        if (placement.rootName) Object::validateName(*placement.rootName);
        const auto base=authored.lastId+entry.records.size();
        for (const auto& row : source) {
            auto copy=row;
            auto& t=copy.transform;
            if (!t.parent) {
                t.parent=parent;
                if (placement.local) t.local=*placement.local;
                if (placement.rootName) copy.name=*placement.rootName;
            } else t.parent+=base;
            if (!updated.empty() && !updated[size_t(t.id-1)].empty())
                copy.scriptFields=updated[size_t(t.id-1)];
            t.id+=base;
            copy.scriptFields=copy.scriptFields.mapReferences([&](ObjectId id) -> ObjectId {
                return id<=source.size() ? base+id : inputs[size_t(id-source.size()-1)];
            });
            entry.records.push_back({editing->size()+uint32_t(entry.records.size()),std::move(copy)});
        }
    }
    commit(std::move(entry));
    return result;
}

} // namespace cosmic::scene
