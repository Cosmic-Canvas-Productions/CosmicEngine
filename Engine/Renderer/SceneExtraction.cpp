#include "RenderScene.hpp"

#include <Core/WorkBatch.hpp>
#include <algorithm>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace cosmic {
namespace {
constexpr uint32_t missing = UINT32_MAX;

// Only changed instances need prepared state. Preserve any borrowed
// materials before reallocating slots or publishing another edit.
struct Edit {
    uint32_t input, ordinal, slot;
    bool transform;
    std::vector<uint32_t> materials;
    InstanceData record;

    Edit(uint32_t source, uint32_t order, uint32_t destination, bool move)
        : input(source), ordinal(order), slot(destination), transform(move), record{} {}
};

template<class T>
void provide(std::vector<T>& list, size_t needed) {
    if (needed <= list.capacity()) return;
    list.reserve(std::max(needed,std::min(list.max_size(),list.capacity()+list.capacity()/2+8)));
}
} // namespace

std::optional<InstanceHandle> RenderScene::find(InstanceKey source) const {
    const auto here = std::ranges::lower_bound(indexed,source,{},&Binding::key);
    if (here == indexed.end() || here->key != source) return {};
    return InstanceHandle{sceneId,here->slot,data[here->slot].identity.y};
}

std::optional<InstanceKey> RenderScene::key(InstanceHandle handle) const {
    if (!contains(handle)) return {};
    const auto ordinal = slots[handle.slot].source;
    if (ordinal == missing) return {};
    return indexed[ordinal].key;
}

std::optional<InstanceKey> RenderScene::pickedKey(const PickResult& pick) const {
    // Movement after submission is fine for object selection. A different
    // scene, a missing part or a retired generation never selects its successor.
    if (!pick.hit || pick.scene != sceneId) return {};
    const auto handle=pick.hit->instance;
    if (!contains(handle) || !data[handle.slot].visible() ||
        pick.worldRevision<slots[handle.slot].visibilityStamp) return {};
    return key(handle);
}

std::span<const uint32_t> RenderScene::materialBindings(InstanceHandle handle) const {
    require(handle);
    return slots[handle.slot].bindings;
}

ExtractionStats RenderScene::updateMotion(std::span<const InstanceInput> ordered, std::span<const uint32_t> modified,
                                          uint64_t expectedRevision) {
    if (expectedRevision != instanceRevision() || ordered.size() != indexed.size())
        throw std::logic_error("Stale instance motion batch");
    if (modified.empty()) return {.unchanged = uint32_t(indexed.size())};
    for (size_t i=0;i<modified.size();++i)
        if (modified[i] >= indexed.size() || (i && modified[i] <= modified[i-1]))
            throw std::invalid_argument("Invalid instance motion ordinal");
    if (auto delta=moveSnapshot(ordered,nullptr,modified)) return *delta;
    throw std::invalid_argument("Instance motion changed a key, mesh or material");
}

// Ordered snapshots usually keep their meshes and bindings. Validate
// that fast path and prepare its sparse transform changes in one walk.
// A structural change anywhere uses the general merge below.
std::optional<ExtractionStats> RenderScene::moveSnapshot(std::span<const InstanceInput> snapshot, WorkBatch* workers,
                                                         std::span<const uint32_t> modified) {
    constexpr size_t width = 512;
    const auto size = modified.empty() ? snapshot.size() : modified.size();
    const auto count = (size+width-1)/width;
    // Keep dense worker storage warm across sparse updates.
    if (modified.empty() || count > motionBatches.size()) motionBatches.resize(count);
    auto batches = std::span(motionBatches).first(count);
    auto inspect = [&](size_t group) {
        auto& batch = batches[group];
        batch.structural = false;
        batch.transforms=batch.toggles=0;
        batch.changes.clear();
        const auto end = std::min(size,(group+1)*width);
        for (auto i = group*width; i < end; ++i) {
            const auto k = modified.empty() ? i : modified[i];
            const auto& item = snapshot[k];
            const auto& entry = indexed[k];
            const auto& record = data[entry.slot];
            if (item.key != entry.key || item.mesh != record.identity.z ||
                !std::ranges::equal(item.materials,slots[entry.slot].bindings)) {
                batch.structural = true;
                return;
            }
            const bool move=record.world!=item.world;
            const bool toggle=record.visible()!=item.visible;
            if (move || toggle) {
                auto& edit=batch.changes.emplace_back(MotionEdit{uint32_t(k),{}});
                if (move) edit.placement=place(item.world,meshes[item.mesh].bounds);
                batch.transforms+=uint32_t(move);
                batch.toggles+=uint32_t(toggle);
            }
        }
    };
    if (workers && count > 1) workers->run(count,inspect);
    else for (size_t group = 0; group < count; ++group) inspect(group);
    ExtractionStats stats;
    stats.unchanged=uint32_t(snapshot.size());
    for (const auto& batch : batches) {
        if (batch.structural) return {};
        stats.transformed+=batch.transforms;
        stats.visibilityChanged+=batch.toggles;
        stats.unchanged-=uint32_t(batch.changes.size());
    }
    provide(moving,moving.size()+stats.transformed);
    for (const auto& batch : batches)
        for (const auto& change : batch.changes) {
            const auto n = change.ordinal;
            const auto slot=indexed[n].slot;
            if (change.placement) moveInstance(slot,snapshot[n].world,*change.placement);
            showInstance(slot,snapshot[n].visible);
        }
    return stats;
}

ExtractionStats RenderScene::extract(std::span<const InstanceInput> snapshot, WorkBatch* workers) {
    if (snapshot.size() > UINT32_MAX) throw std::length_error("Too many instance keys");
    const auto count = uint32_t(snapshot.size());
    if (count == indexed.size())
        if (auto delta = moveSnapshot(snapshot,workers)) return *delta;
    // An ordered publication with the same keys skips sorting and rebuilding
    // the index. A repeated stationary snapshot requires no allocation.
    const bool aligned = std::ranges::equal(snapshot,indexed,{},&InstanceInput::key,&Binding::key);
    std::vector<uint32_t> order;
    std::vector<Binding> next;
    if (!aligned) {
        if (!std::ranges::is_sorted(snapshot,{},&InstanceInput::key)) {
            order.resize(count);
            std::iota(order.begin(),order.end(),0u);
            std::ranges::sort(order,{},[&](uint32_t i){ return snapshot[i].key; });
        }
        next.resize(count);
    }

    ExtractionStats stats;
    std::vector<Edit> edits;
    std::vector<uint32_t> retired;
    size_t old = 0;
    for (uint32_t n = 0; n < count; ++n) {
        const auto i = order.empty() ? n : order[n];
        const auto& item = snapshot[i];
        uint32_t slot = missing;
        if (aligned) {
            slot = indexed[n].slot;
        } else {
            if (n && next[n-1].key == item.key)
                throw std::invalid_argument("Duplicate instance key");
            while (old < indexed.size() && indexed[old].key < item.key) {
                retired.push_back(indexed[old++].slot);
                ++stats.removed;
            }
            if (old < indexed.size() && indexed[old].key == item.key) slot = indexed[old++].slot;
            next[n] = {item.key,slot};
        }

        if (slot == missing) {
            ++stats.added;
        } else if (data[slot].identity.z != item.mesh) {
            // A primitive number from a previous mesh has no meaning in
            // this one. Force a fresh generation even if the key survives.
            retired.push_back(slot);
            ++stats.replaced;
            slot = missing;
        }
        const bool insert = slot == missing;
        const bool move = insert || data[slot].world != item.world;
        const bool bind = insert || !std::ranges::equal(slots[slot].bindings,item.materials);
        const bool toggle=!insert && data[slot].visible()!=item.visible;
        if (!move && !bind && !toggle) {
            ++stats.unchanged;
            continue;
        }
        if (!insert) {
            stats.transformed += uint32_t(move);
            stats.rebound += uint32_t(bind);
            stats.visibilityChanged += uint32_t(toggle);
        }
        auto& edit = edits.emplace_back(i,n,slot,move);
        if (bind) {
            checkBindings(item.mesh,item.materials);
            edit.materials.assign(item.materials.begin(),item.materials.end());
        }
    }
    if (!aligned) {
        while (old < indexed.size()) {
            retired.push_back(indexed[old++].slot);
            ++stats.removed;
        }
    }
    if (edits.empty() && retired.empty()) return stats;

    // Normal matrices and transformed bounds can fail, including on the
    // last object. Finish every worker before touching published records.
    constexpr size_t chunk = 128;
    const auto chunks = (edits.size()+chunk-1)/chunk;
    auto prepare = [&](size_t group) {
        const auto end = std::min(edits.size(),(group+1)*chunk);
        for (auto i = group*chunk; i < end; ++i) {
            auto& edit = edits[i];
            if (!edit.transform) continue;
            const auto& item = snapshot[edit.input];
            edit.record = transformInstance(item.world,meshes[item.mesh].bounds);
        }
    };
    if (workers && chunks > 1) workers->run(chunks,prepare);
    else for (size_t g = 0; g < chunks; ++g) prepare(g);

    const size_t recyclable = std::ranges::count_if(retired,[&](uint32_t i){
        return data[i].identity.y != UINT32_MAX;
    });
    const auto available = freeSlots.size()+recyclable;
    const auto additions = size_t(stats.added)+stats.replaced;
    const auto growth = additions > available ? additions-available : 0;
    if (growth > UINT32_MAX-data.size()) throw std::length_error("Scene slot limit");
    provide(freeSlots,available);
    provide(moving,moving.size()+stats.transformed);
    provide(slots,slots.size()+growth);
    provide(data,data.size()+growth);

    // From here every binding, matrix and slot is valid and all storage
    // is reserved. Reuse the same revision and motion rules as direct edits.
    for (auto slot : retired) retire(slot);
    auto& output = aligned ? indexed : next;
    for (auto& edit : edits) {
        if (edit.slot == missing) {
            const auto id = attach(snapshot[edit.input].mesh,edit.record,std::move(edit.materials));
            output[edit.ordinal].slot = id.slot;
            slots[id.slot].source = edit.ordinal;
            showInstance(id.slot,snapshot[edit.input].visible);
        } else {
            const auto i = edit.slot;
            if (edit.transform) {
                const auto& r = edit.record;
                moveInstance(i,r.world,{glm::mat3(r.normal),{glm::vec3(r.lower),glm::vec3(r.upper)}});
            }
            showInstance(i,snapshot[edit.input].visible);
            const InstanceHandle handle{sceneId,i,data[i].identity.y};
            for (uint32_t j = 0; j < edit.materials.size(); ++j)
                setMaterial(handle,j,edit.materials[j]);
        }
    }
    if (!aligned) {
        indexed.swap(next);
        for (uint32_t n = 0; n < count; ++n) slots[indexed[n].slot].source = n;
    }
    return stats;
}
} // namespace cosmic
