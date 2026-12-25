#pragma once

#include "Document.hpp"

#include <algorithm>
#include <utility>

namespace cosmic::scene::detail {
// Both duplication and prefab capture take a validated branch from the
// edit graph. A duplicate keeps external IDs. A prefab makes them inputs.
inline void copyBranch(const TransformGraph& graph, const Document& document,
                       std::span<const uint32_t> slots, ObjectId first, ObjectId parent,
                       auto&& external, auto&& append) {
    // Sparse copies should not zero a table the size of the whole scene.
    // Large subtrees keep the direct mapping for dense internal links.
    std::vector<ObjectId> dense;
    std::vector<std::pair<uint32_t,ObjectId>> sparse;
    if (slots.size()*32 < graph.size()) {
        sparse.reserve(slots.size());
        for (size_t i=0; i<slots.size(); ++i) sparse.emplace_back(slots[i],first+i);
        std::ranges::sort(sparse);
    } else {
        dense.resize(graph.size());
        for (size_t i=0; i<slots.size(); ++i) dense[slots[i]] = first+i;
    }
    const auto remap = [&](uint32_t slot) -> ObjectId {
        if (!dense.empty()) return dense[slot];
        const auto it = std::ranges::lower_bound(sparse,slot,{},&std::pair<uint32_t,ObjectId>::first);
        return it!=sparse.end() && it->first==slot ? it->second : 0;
    };
    // subtree() emits every parent before its children, independent of file order.
    for (uint32_t i = 0; i < slots.size(); ++i) {
        const auto slot = slots[i];
        auto copy = document.objects[slot];
        copy.transform.id = first+i;
        const auto replace=[&](ObjectId id) {
            const auto slotId=remap(graph.find(id).slot);
            return slotId ? slotId : external(id);
        };
        copy.scriptFields=copy.scriptFields.mapReferences(replace);
        copy.body=copy.body.mapReferences(replace);
        copy.transform.parent = i ? remap(graph.parent(graph.at(slot)).slot) : parent;
        append(i,std::move(copy));
    }
}

} // namespace cosmic::scene::detail
