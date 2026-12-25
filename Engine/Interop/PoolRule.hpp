#pragma once
#include "ScriptABI.h"
#include <Scene/Document.hpp>
#include <algorithm>
#include <stdexcept>
#include <unordered_map>
#include <string>

namespace cosmic::managed {
// Shared by script expansion and character slot planning. Both paths run
// before any game constructors. Never infer a reservation from a live field.
inline uint32_t poolCapacity(const CosmicPoolRule& rule,const scene::Object& root) {
    if (rule.capacityField) {
        for (const auto& field:root.scriptFields.forScript(rule.script)) {
            if (field.id!=rule.capacityField) continue;
            const auto* count=std::get_if<int32_t>(&field.value);
            if (!count || *count<=0 || uint32_t(*count)>scene::Document::maxObjects)
                throw std::invalid_argument("Invalid pool capacity on object "+std::to_string(root.transform.id)+
                    ", script "+std::to_string(rule.script)+", field "+std::to_string(rule.capacityField)+
                    ". Expected a positive integer up to "+std::to_string(scene::Document::maxObjects));
            return uint32_t(*count);
        }
    }
    return rule.capacity;
}

inline void validatePoolRules(std::span<const CosmicPoolRule> rules) {
    uint64_t previous{};
    for (const auto& rule:rules) {
        if (rule.script<=previous || !rule.capacity || rule.capacity>scene::Document::maxObjects)
            throw std::invalid_argument("Invalid or unordered pool rule");
        previous=rule.script;
    }
}

inline uint32_t templateCapacity(const scene::Object& object,std::span<const CosmicPoolRule> rules) {
    uint32_t capacity{};
    for (auto script:object.scripts) {
        const auto rule=std::ranges::lower_bound(rules,script,{},&CosmicPoolRule::script);
        if (rule==rules.end() || rule->script!=script) continue;
        if (capacity) throw std::invalid_argument("Only one pool script can define a template");
        capacity=poolCapacity(*rule,object);
    }
    return capacity;
}

// A document has no play slots yet. Resolve the same pool rule as the live
// dispatcher and cache the result for all descendants, in any file order.
class PlannedPools {
    struct Branch { scene::ObjectId parent; uint32_t capacity; };
    std::unordered_map<scene::ObjectId,Branch> tree;
    std::vector<Branch*> trail;
public:
    PlannedPools(const scene::Document& scene,std::span<const CosmicPoolRule> rules) {
        if (rules.empty()) return;
        validatePoolRules(rules);
        tree.reserve(scene.objects.size());
        for (const auto& item:scene.objects) {
            const auto capacity=templateCapacity(item,rules);
            if (capacity && item.transform.parent)
                throw std::invalid_argument("A pool needs a unique root template");
            tree.emplace(item.transform.id,Branch{item.transform.parent,capacity});
        }
        ParticleBudget budget;
        for (const auto& item:scene.objects)
            if (item.particles) budget.reserve(item.particles.capacity(),std::max(1u,reserved(item.transform.id)));
    }

    // Zero denotes an ordinary object. A pool of capacity one still reserves a slot.
    uint32_t reserved(scene::ObjectId id) {
        if (tree.empty()) return 0;
        trail.clear();
        uint32_t count{};
        while (id) {
            auto& current=tree.at(id);
            if (!current.parent) { count=current.capacity; break; }
            if (trail.size()>=tree.size()) throw std::invalid_argument("Cyclic pool hierarchy");
            trail.push_back(&current);
            id=current.parent;
        }
        for (auto* item:trail) *item=Branch{0,count};
        return count;
    }
};
} // namespace cosmic::managed
