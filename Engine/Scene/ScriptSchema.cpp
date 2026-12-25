#include "Session.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>

namespace cosmic::scene {
namespace {

using Type = ScriptRule::Kind;
using Key = std::tuple<AssetId,uint32_t,Type>;

Key key(const ScriptRule& rule) noexcept {
    // At a given field ID the current definition always sorts first.
    return {rule.script,rule.field,rule.target ? rule.kind : Type::Script};
}

Type kind(const FieldValue& value) noexcept {
    static_assert(std::is_same_v<FieldValue,std::variant<bool,int32_t,float,glm::vec3,ObjectReference,std::string>>);
    constexpr Type types[]{Type::Boolean,Type::Integer,Type::Float,Type::Vector3,Type::Reference,Type::Text};
    return types[value.index()];
}

bool numeric(Type t) noexcept { return t==Type::Integer || t==Type::Float; }

void limits(const ScriptRule& rule) {
    const auto low = rule.minimum, high = rule.maximum;
    if (!std::isfinite(low) || !std::isfinite(high) || low>high)
        throw std::invalid_argument("Invalid script field range");
    if (rule.target) {
        if (low!=0 || high!=0) throw std::invalid_argument("Former fields use the current field limits");
    } else if (rule.kind==Type::Integer) {
        if (low<INT32_MIN || high>INT32_MAX || std::trunc(low)!=low || std::trunc(high)!=high)
            throw std::invalid_argument("Invalid integer field limits");
    } else if (rule.kind==Type::Float) {
        constexpr auto bound = std::numeric_limits<float>::max();
        if (low < -bound || high>bound || double(float(low))!=low || double(float(high))!=high)
            throw std::invalid_argument("Invalid float field limits");
    } else if (low!=0 || high!=0) throw std::invalid_argument("Unexpected limits on nonnumeric field");
}

class Schema {
    std::span<const ScriptRule> rules;
    bool aliases{};

public:
    const ScriptRule* find(AssetId script, uint32_t field, Type former=Type::Script) const noexcept {
        const Key target{script,field,former};
        const auto it=std::ranges::lower_bound(rules,target,{},key);
        return it!=rules.end() && key(*it)==target ? &*it : nullptr;
    }

    explicit Schema(std::span<const ScriptRule> input) : rules(input) {
        Key previous{};
        size_t fields{}, former{};
        for (const auto& rule : rules) {
            const bool marker=rule.kind==Type::Script;
            if (!rule.script || key(rule)<=previous || rule.kind>Type::Text ||
                marker!=(rule.field==0) || marker!=(rule.script!=std::get<0>(previous)) ||
                (marker && rule.target))
                throw std::invalid_argument("Expected ordered script markers and unique saved fields");
            if (marker) fields=former=0;
            else if (rule.target) {
                aliases=true;
                if (++former>ScriptFields::maxPerScript) throw std::invalid_argument("Too many former fields");
            } else if (++fields>ScriptFields::maxPerScript) {
                throw std::invalid_argument("Too many script fields");
            }
            previous=key(rule);
            limits(rule);
        }
        // Validate after the entire range is known to be ordered. A former
        // key resolves directly to a live field. Never follow alias chains.
        if (aliases) for (const auto& rule : rules) if (rule.target) {
            const auto* target=find(rule.script,rule.target);
            const auto* current=find(rule.script,rule.field);
            if (!target || (current && (current!=target || current->kind==rule.kind)) ||
                (rule.kind!=target->kind && !(numeric(rule.kind) && numeric(target->kind))))
                throw std::invalid_argument("Ambiguous or incompatible former script field");
        }
    }

    const ScriptRule* former(const ScriptField& value) const noexcept {
        return aliases ? find(value.script,value.id,kind(value.value)) : nullptr;
    }
};

[[noreturn]] void reject(bool history, ObjectId owner, AssetId script, uint32_t field, const char* message) {
    throw std::invalid_argument(std::string(history ? "Edit history" : "Scene") +
        " object " + std::to_string(owner) + message + std::to_string(script) +
        (field ? " field " + std::to_string(field) : ""));
}

// An explicitly declared numeric change is safe only when this individual
// value survives it exactly. Test bounds before narrowing to an integer.
bool fits(const FieldValue& value, const ScriptRule& rule) noexcept {
    if (!numeric(rule.kind)) return kind(value)==rule.kind;
    const auto* integer=std::get_if<int32_t>(&value);
    const auto* real=std::get_if<float>(&value);
    if (!integer && !real) return false;
    const double n=integer ? double(*integer) : double(*real);
    if (!(n>=rule.minimum && n<=rule.maximum)) return false;
    return rule.kind==Type::Integer ? std::trunc(n)==n : double(float(n))==n;
}

struct Review {
    Session::ScriptReview result{};
    uint64_t skip{};
    std::span<ScriptIssue> issues;
    uint32_t action{};

    void add(ObjectId owner,AssetId script,uint32_t field,ScriptIssue::Reason reason) {
        if (action) ++result.historical;
        else ++result.current;
        if (skip) { --skip; return; }
        if (result.written<issues.size()) issues[result.written++]={owner,script,field,action,reason};
    }
};

// The write path fails on the first invalid binding. Review uses the
// identical resolver but visits all records and returns structured issues.
size_t upgradeFields(const Schema& schema,ObjectId owner,std::span<const AssetId> scripts,
                     const ScriptFields& values,ScriptFields& replacement,bool historical,Review* review=nullptr) {
    using Reason=ScriptIssue::Reason;
    auto issue=[&](AssetId script,uint32_t field,Reason why,const char* message) {
        if (!review) reject(historical,owner,script,field,message);
        review->add(owner,script,field,why);
    };
    for (auto script : scripts)
        if (!schema.find(script,0)) issue(script,0,Reason::MissingScript," needs script ");
    const auto saved=values.all();
    if (saved.empty()) return 0;
    std::vector<ScriptField> changed;
    size_t count{};
    for (size_t i=0; i<saved.size(); ++i) {
        const auto& field=saved[i];
        if (review && !schema.find(field.script,0)) {
            // A field-only edit has no attachment list. The fields are
            // sorted by script ID, so one diagnostic per missing ID suffices.
            if (scripts.empty() && (!i || saved[i-1].script!=field.script))
                issue(field.script,0,Reason::MissingScript," needs script ");
            continue;
        }
        const auto* rule=schema.find(field.script,field.id);
        if (rule && rule->kind==kind(field.value)) {
            if (!fits(field.value,*rule))
                issue(field.script,field.id,Reason::IncompatibleValue," has an incompatible type or value for script ");
            continue;
        }
        const auto* former=schema.former(field);
        if (!former) {
            issue(field.script,field.id,rule ? Reason::IncompatibleValue : Reason::MissingField,
                  rule ? " has an incompatible type or value for script " : " needs script ");
            continue;
        }
        if (review) ++review->result.formerValues;
        const auto& target=*schema.find(field.script,former->target);
        if (!fits(field.value,target)) {
            issue(field.script,field.id,Reason::LossyMigration," cannot migrate without loss or a range violation for script ");
            continue;
        }
        if (!count) changed.assign(saved.begin(),saved.end());
        auto& out=changed[i];
        out.id=target.field;
        if (target.kind!=former->kind) {
            if (target.kind==Type::Integer) out.value=int32_t(std::get<float>(field.value));
            else out.value=float(std::get<int32_t>(field.value));
        }
        ++count;
    }
    if (!count) return 0;
    // A scene containing both keys, or two old spellings of the same
    // field, has no unambiguous winner. Reject even if the values match.
    if (review) {
        std::ranges::sort(changed,{},[](const ScriptField& v){return std::tuple{v.script,v.id};});
        for (size_t i=1;i<changed.size();++i)
            if (changed[i-1].script==changed[i].script && changed[i-1].id==changed[i].id)
                review->add(owner,changed[i].script,changed[i].id,Reason::ConflictingValues);
        return count;
    }
    try {
        replacement=ScriptFields(std::move(changed));
    } catch (const std::invalid_argument& issueText) {
        throw std::invalid_argument(std::string(historical ? "Edit history" : "Scene") +
            " object " + std::to_string(owner) + " has conflicting saved values. " + issueText.what());
    }
    return count;
}

struct Patch {
    ScriptFields* destination;
    ScriptFields replacement;
};

// Stage immutable replacements for just the blocks that change. Even a
// conversion in a deleted object or a redo record can reject the load.
class Upgrade {
    Schema schema;
    std::vector<Patch> patches;

public:
    ScriptMigration summary{};

    explicit Upgrade(std::span<const ScriptRule> rules) : schema(rules) {}

    int64_t inspect(ObjectId owner, std::span<const AssetId> scripts, ScriptFields& values, size_t* bytes=nullptr) {
        const bool historical=bytes!=nullptr;
        ScriptFields replacement;
        const auto count=upgradeFields(schema,owner,scripts,values,replacement,historical);
        if (!count) return 0;
        patches.push_back({&values,std::move(replacement)});
        const auto& next=patches.back().replacement;
        if (historical) {
            *bytes=*bytes-values.storageBytes()+next.storageBytes();
            summary.historyValues+=count;
        } else {
            ++summary.objects;
            summary.fields+=count;
        }
        return int64_t(count);
    }

    void publish() noexcept {
        static_assert(std::is_nothrow_move_assignable_v<ScriptFields>);
        for (auto& pending : patches) *pending.destination=std::move(pending.replacement);
    }
};
} // namespace

ScriptMigration Session::preparePrefab(std::span<const Object> source,ObjectId first,
                                        std::span<const ScriptRule> rules,std::vector<ScriptFields>& updated) {
    Schema schema(rules);
    ScriptMigration summary{};
    for (size_t i=0;i<source.size();++i) {
        const auto& row=source[i];
        ScriptFields replacement;
        const auto changed=upgradeFields(schema,first+i,row.scripts,row.scriptFields,replacement,false);
        if (!changed) continue;
        if (updated.empty()) updated.resize(source.size());
        updated[i]=std::move(replacement);
        ++summary.objects;
        summary.fields+=changed;
        summary.states=1;
    }
    return summary;
}

// Share the inventory between preflight and publication. A negative
// coefficient describes the old state and a positive one the new state.
template<class Item,class Visitor>
void Session::visitScriptRecords(Item& entry,Visitor visit) {
    for (auto& saved : entry.records) {
        auto& obj=saved.object;
        int direction{};
        if (entry.kind==Kind::Insert || entry.kind==Kind::Group) direction=1;
        else if (entry.kind==Kind::Erase) direction=-1;
        else if (entry.kind==Kind::Replace) direction=(&saved-entry.records.data())%2 ? 1 : -1;
        visit(obj.transform.id,obj.scripts,obj.scriptFields,direction);
    }
    if (entry.kind==Kind::Scripts) {
        visit(entry.scriptTarget,entry.oldScripts,entry.oldFields,-1);
        visit(entry.scriptTarget,entry.newScripts,entry.newFields,1);
    }
    for (auto& change : entry.fieldChanges) {
        visit(change.object,{},change.before,-1);
        visit(change.object,{},change.after,1);
    }
}

Session::ScriptReview Session::reviewScripts(Revision expected, std::span<const ScriptRule> rules,
        bool includeHistory,uint64_t offset,std::span<ScriptIssue> issues) const {
    require(expected);
    Schema schema(rules);
    Review review{{},offset,issues};
    auto inspect=[&](ObjectId id,std::span<const AssetId> scripts,const ScriptFields& values,int) {
        ScriptFields ignored;
        upgradeFields(schema,id,scripts,values,ignored,review.action!=0,&review);
    };
    for (const auto& object : authored.objects)
        inspect(object.transform.id,object.scripts,object.scriptFields,0);
    if (includeHistory) {
        for (const auto& entry : history) {
            ++review.action;
            visitScriptRecords(entry,inspect);
        }
    }
    return review.result;
}

void Session::refreshScripts(Revision expected, std::span<const ScriptRule> rules) {
    require(expected);
    Upgrade plan(rules);
    for (auto& object : authored.objects)
        plan.inspect(object.transform.id,object.scripts,object.scriptFields);

    // Every reachable authored state has a save identity. An edit that
    // touches a migrated field can change which states need a fresh one.
    // Count affected values on each side, without rebuilding old scenes.
    std::vector<int64_t> difference(history.size());
    std::vector<size_t> sizes(history.size());
    size_t total{};
    for (size_t i=0; i<history.size(); ++i) {
        auto& entry=history[i];
        auto& delta=difference[i];
        auto& bytes=sizes[i];
        bytes=entry.bytes;
        visitScriptRecords(entry,[&](ObjectId id,std::span<const AssetId> scripts,ScriptFields& values,int direction){
            delta+=direction*plan.inspect(id,scripts,values,&bytes);
        });
        if (bytes>budget-total) throw std::length_error("Script migration exceeds the undo memory budget");
        total+=bytes;
    }

    auto serial=contentSerial;
    std::vector<uint64_t> identities(history.size()+1);
    if (plan.summary.fields || plan.summary.historyValues) {
        auto count=int64_t(plan.summary.fields);
        for (size_t i=0; i<cursor; ++i) count-=difference[i];
        for (size_t i=0; i<=history.size(); ++i) {
            if (count<0 || (i==cursor && count!=int64_t(plan.summary.fields)))
                throw std::logic_error("Invalid migration history");
            if (count) {
                if (serial==UINT64_MAX) throw std::overflow_error("Document identities exhausted");
                identities[i]=++serial;
                ++plan.summary.states;
            } else {
                identities[i]=i==cursor ? content : i ? history[i-1].nextContent : history[i].previousContent;
            }
            if (i<history.size()) count+=difference[i];
        }

        // Every check and allocation has completed. Preserving field kinds
        // for references also preserves the per-object reference index.
        plan.publish();
        for (size_t i=0; i<history.size(); ++i) {
            history[i].bytes=sizes[i];
            history[i].previousContent=identities[i];
            history[i].nextContent=identities[i+1];
        }
        retained=total;
        content=identities[cursor];
        contentSerial=serial;
    }
    lastMigration=plan.summary;
    ++sequence;
    ++components;
}

} // namespace cosmic::scene
