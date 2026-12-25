#include "Session.hpp"
#include "BranchCopy.h"

#include <Core/BodyRules.hpp>
#include <Core/Utf8.h>
#include <algorithm>
#include <charconv>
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
    size_t bytes=object.scripts.size()*sizeof(AssetId)+object.body.storageBytes()+object.particles.storageBytes();
    if (object.mount) bytes+=sizeof(ActorNode);
    if (!root) bytes+=object.name.size();
    if (object.mesh) bytes+=object.mesh->materials.size()*sizeof(AssetId)+object.mesh->motion.storageBytes()+object.mesh->attributes.storageBytes();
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
    ParticleBudget budget;
    std::vector<unsigned char> used(labels.size());
    std::vector<Transform> poses;
    poses.reserve(branch.size());
    for (const auto& object : branch) {
        const auto& t=object.transform;
        if (t.id!=poses.size()+1 || t.parent>=t.id || (t.parent==0)!=poses.empty())
            throw std::invalid_argument("Expected a single prefab root followed by its descendants in local ID order");
        object.validateComponents();
        budget.reserve(object.particles.capacity());
        poses.push_back(t);
        object.body.validateReferences(t.id,[&](ObjectId target) {
            if (target<=branch.size()) return bool(branch[size_t(target-1)].body);
            const auto index=target-branch.size()-1;
            if (index>=used.size()) return false;
            used[size_t(index)]=1;
            return true;
        });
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

Prefab Prefab::fromModel(PrefabInfo info, Document model, AssetId imageLight) {
    info.validate();
    const auto count=model.objects.size();
    if ((!count && !imageLight) || count>=Document::maxObjects || model.lastId!=count || model.physics || model.environment)
        throw std::invalid_argument("Expected a dense model with room for an assembly root");

    // Imported IDs are dense but the rows need not be topologically sorted.
    // Link backwards so each parent's children retain their source order.
    constexpr uint32_t none=UINT32_MAX;
    std::vector<uint32_t> first(count+1,none), next(count);
    std::vector<uint8_t> seen(count+1);
    bool hasComponents=false;
    for (uint32_t i=uint32_t(count); i--;) {
        const auto& object=model.objects[i];
        const auto& t=object.transform;
        if (!t.id || t.id>count || t.parent>count || std::exchange(seen[t.id],uint8_t{1}))
            throw std::invalid_argument("Invalid model node ID or parent");
        if (object.body || (object.camera && object.camera->output!=CameraOutput::Disabled) || object.particles || !object.scripts.empty() ||
            !object.scriptFields.all().empty())
            throw std::invalid_argument("A model may contain only transforms, mesh instances, inactive cameras and local lights");
        hasComponents |= bool(object.mesh || object.camera || object.light);
        next[i]=std::exchange(first[t.parent],i);
    }
    if (!hasComponents && !imageLight) throw std::invalid_argument("Model has no meshes, cameras or lights");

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
        if (row.mount) result+=sizeof(ActorNode);
        if (row.mesh) result+=row.mesh->materials.capacity()*sizeof(AssetId)+row.mesh->motion.storageBytes()+row.mesh->attributes.storageBytes();
        result+=row.scriptFields.storageBytes()+row.body.storageBytes()+row.particles.storageBytes();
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
                                       std::optional<std::span<const ScriptRule>> rules, AssetId imageLight) {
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
        if (library) library->validateBindings(object);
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
    // Importing into a populated level never changes its lighting.
    // On the first visual placement, treat the model and its sky as one edit.
    if (imageLight && !authored.environment &&
        std::ranges::none_of(authored.objects,[](const auto& item){return item.mesh || item.light || item.particles;}))
        entry.environment=std::make_unique<SettingsChange<EnvironmentSettings>>(
            authored.environment,EnvironmentSettings::imageBased(imageLight));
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
            const auto replace=[&](ObjectId id) -> ObjectId {
                return id<=source.size() ? base+id : inputs[size_t(id-source.size()-1)];
            };
            copy.scriptFields=copy.scriptFields.mapReferences(replace);
            copy.body=copy.body.mapReferences(replace);
            entry.records.push_back({editing->size()+uint32_t(entry.records.size()),std::move(copy)});
        }
    }
    commit(std::move(entry));
    return result;
}

namespace {
using FieldKey=std::pair<AssetId,uint32_t>;
using AssetKey=std::pair<AssetKind,AssetId>;

// Only destination fields explicitly declared as assets participate.
AssetId readAsset(const ScriptField& field) {
    const auto* text=std::get_if<std::string>(&field.value);
    AssetId id{};
    if (!text || text->empty() || (text->size()>1 && text->front()=='0'))
        throw std::invalid_argument("Invalid script asset reference");
    const auto* end=text->data()+text->size();
    const auto parsed=std::from_chars(text->data(),end,id);
    if (parsed.ec!=std::errc{} || parsed.ptr!=end) throw std::invalid_argument("Invalid script asset ID");
    return id;
}
}

Prefab Session::remapPrefab(Revision expected,const Prefab& source,PrefabInfo::Id project,
        PrefabInfo::Id identity,std::span<const PrefabAssetMap> mappings,
        std::span<const PrefabAssetField> assets,std::span<const ScriptRule> schema) const {
    require(expected);
    auto info=source.info();
    info.project=project;
    info.id=identity;
    info.validate();
    std::map<AssetKey,AssetId> table;
    for (const auto& map:mappings) {
        if (map.kind<AssetKind::Mesh || map.kind>AssetKind::TransformTrack || !map.source || !map.target ||
            !table.emplace(AssetKey{map.kind,map.source},map.target).second)
            throw std::invalid_argument("Expected one nonzero mapping for each source asset");
    }
    const auto remap=[&](AssetKind kind,AssetId old) {
        const auto key=table.find({kind,old});
        if (key==table.end()) {
            const char* type=kind==AssetKind::Mesh ? "mesh" : kind==AssetKind::Material ? "material" :
                             kind==AssetKind::Sound ? "sound" : kind==AssetKind::TransformTrack ? "transform track" : "script";
            throw std::invalid_argument(std::string("Missing prefab mapping for ")+type+" "+std::to_string(old));
        }
        auto id=key->second;
        if (kind==AssetKind::Script) {
            const auto found=std::ranges::lower_bound(schema,id,{},&ScriptRule::script);
            if (found==schema.end() || found->script!=id)
                throw std::invalid_argument("Missing destination prefab script "+std::to_string(id));
        } else if ((kind==AssetKind::Mesh || kind==AssetKind::Material) && library && !library->find(kind,id))
            throw std::invalid_argument("Missing destination prefab asset "+std::to_string(id));
        return id;
    };
    std::map<FieldKey,AssetKind> references;
    for (auto field:assets) {
        if (!field.script || !field.field || field.kind<AssetKind::Mesh || field.kind>AssetKind::Sound ||
            !references.emplace(FieldKey{field.script,field.field},field.kind).second)
            throw std::invalid_argument("Invalid prefab asset field");
    }
    std::vector<Object> rows(source.objects().begin(),source.objects().end());
    for (auto& object:rows) {
        if (object.light && object.light->projectionMaterial)
            object.light->projectionMaterial=remap(AssetKind::Material,object.light->projectionMaterial);
        if (object.mesh) {
            auto& mesh=*object.mesh;
            mesh.asset=remap(AssetKind::Mesh,mesh.asset);
            for (size_t i=0;i<mesh.materials.size();++i)
                mesh.materials.replace(i,remap(AssetKind::Material,mesh.materials[i]));
            if (library) library->validate(mesh);
        }
        if (object.mount) {
            auto mount=*object.mount;
            const auto kind=mount.kind==ActorNode::Kind::Mesh ? AssetKind::Mesh : AssetKind::TransformTrack;
            mount.asset=remap(kind,mount.asset);
            object.mount=ActorMount(mount);
        }
        for (size_t i=0;i<object.scripts.size();++i)
            object.scripts.replace(i,remap(AssetKind::Script,object.scripts[i]));
        auto original=object.scriptFields.all();
        if (original.empty()) continue;
        std::vector<ScriptField> fields(original.begin(),original.end());
        for (auto& field:fields) field.script=remap(AssetKind::Script,field.script);
        object.scriptFields=ScriptFields(std::move(fields));
    }
    // Upgrade before interpreting typed fields. A former key may now refer
    // to an asset under a new number in the receiving project's schema.
    std::vector<ScriptFields> migrated;
    preparePrefab(rows,1,schema,migrated);
    for (size_t i=0;i<rows.size();++i) {
        auto& object=rows[i];
        if (!migrated.empty() && !migrated[i].empty()) object.scriptFields=std::move(migrated[i]);
        if (references.empty() || object.scriptFields.empty()) continue;
        auto originals=object.scriptFields.all();
        std::vector<ScriptField> fields(originals.begin(),originals.end());
        for (auto& field:fields) {
            const auto match=references.find({field.script,field.id});
            if (match==references.end()) continue;
            if (auto old=readAsset(field)) field.value=std::to_string(remap(match->second,old));
        }
        object.scriptFields=ScriptFields(std::move(fields));
    }
    return Prefab(std::move(info),std::move(rows),source.labels);
}

namespace {
struct PrefabMerge {
    PrefabPolicy policy;
    std::span<PrefabConflict> conflicts;
    PrefabChanges changes{};
    ObjectId root{},object{};
    bool blocked{};

    bool conflict(PrefabProperty part,AssetId script=0,uint32_t field=0) {
        if (changes.conflicts<conflicts.size())
            conflicts[changes.conflicts]={root,object,script,field,part};
        ++changes.conflicts;
        blocked|=part==PrefabProperty::Structure || policy==PrefabPolicy::Abort;
        return policy==PrefabPolicy::TakeSource && part!=PrefabProperty::Structure;
    }

    template<class T>
    void property(PrefabProperty part,const T& prior,const T& revised,T& current) {
        if (prior==revised || current==revised) return;
        if (current==prior || conflict(part)) current=revised;
    }

    void mesh(const Object& prior,const Object& revised,Object& current) {
        if (!prior.mesh || !revised.mesh || !current.mesh ||
            prior.mesh->asset!=revised.mesh->asset || current.mesh->asset!=prior.mesh->asset ||
            prior.mesh->materials.size()!=revised.mesh->materials.size() ||
            current.mesh->materials.size()!=prior.mesh->materials.size()) {
            property(PrefabProperty::Mesh,prior.mesh,revised.mesh,current.mesh);
            return;
        }
        property(PrefabProperty::Mesh,prior.mesh->motion,revised.mesh->motion,current.mesh->motion);
        property(PrefabProperty::Mesh,prior.mesh->attributes,revised.mesh->attributes,current.mesh->attributes);
        auto& ids=current.mesh->materials;
        for (size_t i=0;i<ids.size();++i) {
            auto old=prior.mesh->materials[i],next=revised.mesh->materials[i];
            if (old==next || ids[i]==next) continue;
            if (ids[i]==old || conflict(PrefabProperty::Material,0,uint32_t(i)))
                ids.replace(i,next);
        }
    }

    void scripts(const Object& prior,const Object& revised,Object& current) {
        if (prior.scripts!=revised.scripts || current.scripts!=prior.scripts) {
            auto original=std::pair(prior.scripts,prior.scriptFields);
            auto next=std::pair(revised.scripts,revised.scriptFields);
            auto local=std::pair(current.scripts,current.scriptFields);
            property(PrefabProperty::Scripts,original,next,local);
            current.scripts=std::move(local.first);
            current.scriptFields=std::move(local.second);
            return;
        }
        if (prior.scriptFields==revised.scriptFields || current.scriptFields==revised.scriptFields) return;
        // A missing value is a meaningful reset to the script initializer.
        std::map<FieldKey,std::array<std::optional<FieldValue>,3>> values;
        const auto read=[&](const Object& source,size_t index) {
            for (const auto& field:source.scriptFields.all()) values[{field.script,field.id}][index]=field.value;
        };
        read(prior,0);
        read(revised,1);
        read(current,2);
        std::vector<ScriptField> merged;
        for (auto& [key,versions]:values) {
            auto& [old,next,local]=versions;
            if (old!=next && local!=next && (old==local || conflict(PrefabProperty::Field,key.first,key.second)))
                local=std::move(next);
            if (local) merged.push_back({key.first,key.second,std::move(*local)});
        }
        current.scriptFields=ScriptFields(std::move(merged));
    }

    Object combine(const Object& prior,const Object& revised,const Object& current) {
        Object result=current;
        property(PrefabProperty::Name,prior.name,revised.name,result.name);
        property(PrefabProperty::Local,prior.transform.local,revised.transform.local,result.transform.local);
        property(PrefabProperty::Camera,prior.camera,revised.camera,result.camera);
        property(PrefabProperty::Light,prior.light,revised.light,result.light);
        property(PrefabProperty::Local,prior.mount,revised.mount,result.mount);
        // Merge each boolean independently. When both sides changed a
        // bit they necessarily chose the same value.
        const auto changed=prior.nodeFlags ^ revised.nodeFlags;
        result.nodeFlags=uint8_t((current.nodeFlags & ~changed) | (revised.nodeFlags & changed));
        property(PrefabProperty::Particles,prior.particles,revised.particles,result.particles);
        property(PrefabProperty::Body,prior.body,revised.body,result.body);
        mesh(prior,revised,result);
        scripts(prior,revised,result);
        return result;
    }
};

bool samePrefabRow(const Object& left,const Object& right) {
    return left.name==right.name && left.transform.local==right.transform.local &&
           left.mount==right.mount && left.nodeFlags==right.nodeFlags && left.camera==right.camera &&
           left.light==right.light && left.mesh==right.mesh && left.particles==right.particles &&
           left.body==right.body && left.scripts==right.scripts && left.scriptFields==right.scriptFields;
}
}

PrefabChanges Session::updatePrefabs(Revision expected,const Prefab& before,const Prefab& after,
        std::span<const ObjectId> roots,std::span<const ObjectId> inputs,PrefabPolicy policy,
        std::span<PrefabConflict> conflicts,std::span<const ScriptRule> schema) {
    require(expected);
    if (before.info().id!=after.info().id || before.info().project!=after.info().project)
        throw std::invalid_argument("Expected the original and revised versions of the same prefab");
    const auto width=before.objects().size();
    const auto links=before.inputs().size();
    if (policy>PrefabPolicy::TakeSource || roots.empty() || roots.size()>Document::maxObjects/width ||
        inputs.size()!=roots.size()*links)
        throw std::invalid_argument("Invalid prefab update selections or bindings");
    std::vector<ObjectId> sorted(roots.begin(),roots.end());
    std::ranges::sort(sorted);
    for (size_t i=0;i<sorted.size();++i)
        if (!sorted[i] || width-1>UINT64_MAX-sorted[i] || (i && sorted[i]-sorted[i-1]<width))
            throw std::invalid_argument("Expected nonoverlapping prefab root IDs");
    for (auto target:inputs)
        if (!editing->find(target)) throw std::invalid_argument("Missing prefab update input");
    PrefabMerge merge{policy,conflicts};
    const bool structural=width!=after.objects().size() || !std::ranges::equal(before.inputs(),after.inputs());
    if (structural) {
        for (auto id:roots) {
            merge.root=merge.object=id;
            merge.conflict(PrefabProperty::Structure);
        }
        return merge.changes;
    }
    std::vector<ScriptFields> original,revised;
    preparePrefab(before.objects(),1,schema,original);
    preparePrefab(after.objects(),1,schema,revised);

    Entry action{Kind::Replace,selected,selected};
    size_t minimum{};
    for (size_t i=0;i<roots.size();++i) {
        merge.root=roots[i];
        const auto bindings=inputs.subspan(i*links,links);
        const auto id=[&](ObjectId local) { return merge.root+(local-1); };
        const auto rebind=[&](ObjectId local) {
            return local<=width ? id(local) : bindings[size_t(local-width-1)];
        };
        for (size_t j=0;j<width;++j) {
            merge.object=merge.root+j;
            auto entity=editing->find(merge.object);
            const auto priorParent=before.objects()[j].transform.parent;
            if (!entity || priorParent!=after.objects()[j].transform.parent ||
                (priorParent && authored.objects[entity.slot].transform.parent!=id(priorParent))) {
                merge.conflict(PrefabProperty::Structure);
                continue;
            }
            const auto& current=authored.objects[entity.slot];
            auto placed=[&](const Prefab& asset,const std::vector<ScriptFields>& fields) {
                auto row=asset.objects()[j];
                if (!fields.empty() && !fields[j].empty()) row.scriptFields=fields[j];
                row.scriptFields=row.scriptFields.mapReferences(rebind);
                row.body=row.body.mapReferences(rebind);
                return row;
            };
            auto replacement=merge.combine(placed(before,original),placed(after,revised),current);
            if (samePrefabRow(current,replacement)) continue;
            replacement.validateComponents();
            if (library) library->validateBindings(replacement);
            ++merge.changes.objects;
            if (policy==PrefabPolicy::Preview || merge.blocked) continue;
            minimum+=current.storageBytes()+replacement.storageBytes();
            if (minimum>budget) throw std::length_error("Prefab changes exceed the undo memory budget");
            action.records.push_back({entity.slot,current});
            action.records.push_back({entity.slot,std::move(replacement)});
        }
    }
    if (!merge.blocked && policy!=PrefabPolicy::Preview) {
        if (!action.records.empty()) commit(std::move(action));
        merge.changes.applied=true;
    }
    return merge.changes;
}

// Undo and redo retain full endpoint records, including attachment order,
// aliases and local object references. No object IDs are consumed by a merge.
void Session::replaceRows(const Entry& action,bool forward) {
    std::vector<Saved> prepared;
    std::vector<BodyChange> bodyEdits;
    std::vector<TransformEdit> batch;
    prepared.reserve(action.records.size()/2);
    batch.reserve(action.records.size()/2);
    uint32_t count=bodies;
    for (size_t i=forward ? 1u : 0u;i<action.records.size();i+=2) {
        const auto& [slot,next]=action.records[i];
        const auto entity=editing->find(next.transform.id);
        if (!entity || entity.slot!=slot || next.transform.parent!=authored.objects[slot].transform.parent)
            throw std::invalid_argument("Prefab instance hierarchy changed");
        Object::validateName(next.name);
        next.validateComponents();
        if (library) library->validateBindings(next);
        for (const auto& field:next.scriptFields.all()) {
            const auto* target=std::get_if<ObjectReference>(&field.value);
            if (target && target->id && !editing->find(target->id))
                throw std::invalid_argument("Missing updated prefab reference");
        }
        if (next.body!=authored.objects[slot].body)
            bodyEdits.push_back({next.transform.id,slot,authored.objects[slot].body,next.body});
        count-=uint32_t(bool(authored.objects[slot].body));
        count+=uint32_t(bool(next.body));
        if (authored.objects[slot].transform.local!=next.transform.local)
            batch.push_back({entity,next.transform.local,{}});
        prepared.push_back(action.records[i]);
    }
    if (count>body::maxCount) throw std::length_error("Updated prefabs exceed the physics body budget");
    std::ranges::sort(bodyEdits,{},&BodyChange::slot);
    validateBodyChanges(bodyEdits,true);
    if (!batch.empty()) editing->apply(batch);
    static_assert(std::is_nothrow_move_assignable_v<Object>);
    for (auto& [slot,next]:prepared) {
        authored.objects[slot]=std::move(next);
        indexReferences(slot);
        indexActor(slot);
    }
    bodies=count;
    ++components;
}

} // namespace cosmic::scene
