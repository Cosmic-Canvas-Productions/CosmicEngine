#pragma once

#include "Validation.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CollisionDispatch.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/ContactListener.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <span>
#include <tuple>
#include <vector>

namespace cosmic::physics {

inline JPH::Vec3 vector(CosmicVector3 v) { return {v.x,v.y,v.z}; }
inline CosmicVector3 unpack(JPH::Vec3Arg v) { return {v.GetX(),v.GetY(),v.GetZ()}; }
inline JPH::Quat rotation(CosmicQuaternion q) { return JPH::Quat(q.x,q.y,q.z,q.w).Normalized(); }
inline CosmicQuaternion unpack(JPH::QuatArg q) { return {q.GetX(),q.GetY(),q.GetZ(),q.GetW()}; }

// ObjectLayer is a compact Jolt handle. Resolve it through the world's
// immutable table of unique (layer, mask, mobility) profiles. A body can
// address any of 32 bits without allocating in a filter or using a process
// global registry. The all-ones Jolt handle is reserved for invalid bodies.
class Layers final : public JPH::BroadPhaseLayerInterface, public JPH::ObjectVsBroadPhaseLayerFilter,
                     public JPH::ObjectLayerPairFilter {
    static constexpr uint64_t moving = 1ull<<37;
    std::vector<uint64_t> profiles;
    static uint64_t key(const CosmicBody& b) {
        return b.mask | (uint64_t(b.layer)<<32) | (b.motion==COSMIC_STATIC ? 0 : moving);
    }
public:
    void prepare(std::span<const CosmicBody> bodies) {
        profiles.reserve(bodies.size());
        for (const auto& b:bodies) profiles.push_back(key(b));
        std::sort(profiles.begin(),profiles.end());
        profiles.erase(std::unique(profiles.begin(),profiles.end()),profiles.end());
        if (profiles.size()>65535)
            throw exhausted(COSMIC_BUDGET_LAYER_PROFILES,
                "Too many distinct collision profiles. Share layer, mask and mobility combinations",
                65535,profiles.size());
    }
    JPH::ObjectLayer encode(const CosmicBody& b) const {
        return JPH::ObjectLayer(std::lower_bound(profiles.begin(),profiles.end(),key(b))-profiles.begin());
    }
    uint32_t mask(JPH::ObjectLayer layer) const { return uint32_t(profiles[layer]); }
    uint32_t bit(JPH::ObjectLayer layer) const { return 1u<<((profiles[layer]>>32)&31u); }
    JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
        return JPH::BroadPhaseLayer((profiles[layer] & moving) ? 1 : 0);
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override {
        return layer == JPH::BroadPhaseLayer(0) ? "static" : "moving";
    }
#endif
    bool ShouldCollide(JPH::ObjectLayer a, JPH::BroadPhaseLayer b) const override {
        return (profiles[a] & moving) || b == JPH::BroadPhaseLayer(1);
    }
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        return ((profiles[a]|profiles[b]) & moving) && (mask(a) & bit(b)) && (mask(b) & bit(a));
    }
};

class QueryFilter final : public JPH::BodyFilter {
    const Layers& layers;
    uint64_t ignore;
    uint32_t mask, includeSensors;
public:
    QueryFilter(const auto& query,const Layers& table) : layers(table),
        ignore(query.ignore), mask(query.mask), includeSensors(query.includeSensors) {}
    bool ShouldCollideLocked(const JPH::Body& body) const override {
        return body.GetUserData() != ignore && (includeSensors || !body.IsSensor()) &&
               (mask & layers.bit(body.GetObjectLayer()));
    }
};

// Jolt reports transitions while bodies are locked and may use several
// workers. Copy value records only. Never invoke game code, acquire a body
// lock or allocate in a callback. Slots keep their ID even while suspended.
class Contacts final : public JPH::ContactListener, public JPH::BodyActivationListener {
    struct Key { uint64_t object{}; const JPH::Body* body{}; uint32_t slot{}; bool sensor{},many{},swept{}; };
    struct Pair {
        uint32_t first, second;
        bool operator==(const Pair&) const = default;
    };
    struct Entry { CosmicContact event; Pair pair; uint32_t ordinal; };
    std::vector<Key> keys;
    std::vector<std::atomic<uint64_t>> changed;
    std::vector<Entry> raw;
    std::vector<CosmicContact> events;
    std::vector<Pair> resting, retained;
    uint32_t maxResting;
    std::vector<uint64_t> excluded;
    struct Count { Pair pair; uint32_t manifolds; };
    std::vector<Count> counts,merged;
    static uint64_t key(const JPH::Body& a,const JPH::Body& b) {
        const auto i=a.GetID().GetIndex(),j=b.GetID().GetIndex();
        return uint64_t(std::min(i,j))<<32 | std::max(i,j);
    }
    JPH::ValidateResult OnContactValidate(const JPH::Body& a,const JPH::Body& b,JPH::RVec3Arg,
                                         const JPH::CollideShapeResult&) override {
        // Continuous sensors own both overlap and crossing transitions.
        // Mixing the discrete stream in would duplicate entries one tick later.
        if (keys[a.GetID().GetIndex()].swept || keys[b.GetID().GetIndex()].swept || excludedPair(a,b))
            return JPH::ValidateResult::RejectAllContactsForThisBodyPair;
        return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
    }

    // One body pair may own many sub-shape contacts. Count outstanding
    // manifolds so crossing a mesh seam or touching two wheels creates
    // one gameplay contact, with one exit after the final part separates.
    uint32_t collapse(uint32_t count) {
        if (!counts.capacity()) return count;
        merged.clear();
        const auto retain=[&](Count entry) {
            if (merged.size()==maxResting)
                throw exhausted(COSMIC_BUDGET_COMPOUND_PAIRS,"Compound contact pairs exhausted. Increase maxPairs",
                                maxResting,uint64_t(maxResting)+1);
            merged.push_back(entry);
        };
        size_t old=0;
        uint32_t used=0;
        for (uint32_t i=0;i<count;) {
            const auto pair=raw[i].pair;
            if (!keys[pair.first].many && !keys[pair.second].many) {
                raw[used++]=raw[i++];
                continue;
            }
            while (old<counts.size()) {
                const auto p=counts[old].pair;
                if (std::tie(keys[p.first].object,keys[p.second].object)>=
                    std::tie(keys[pair.first].object,keys[pair.second].object)) break;
                retain(counts[old++]);
            }
            uint32_t live=0;
            if (old<counts.size() && counts[old].pair==pair) live=counts[old++].manifolds;
            do {
                const auto& item=raw[i++];
                if (item.event.transition==COSMIC_CONTACT_ADDED) {
                    if (!live++) raw[used++]=item;
                } else if (live && !--live) raw[used++]=item;
            } while (i<count && raw[i].pair==pair);
            if (live) retain({pair,live});
        }
        while (old<counts.size()) retain(counts[old++]);
        counts.swap(merged);
        return used;
    }
    std::atomic<uint32_t> next{};
    std::atomic<bool> woke{};
    bool revisit{};

    void OnBodyActivated(const JPH::BodyID& id, JPH::uint64) override {
        mark(keys[id.GetIndex()].slot);
        woke.store(true,std::memory_order_relaxed);
    }
    void OnBodyDeactivated(const JPH::BodyID&, JPH::uint64) override {}

    CosmicContact contact(Pair p, uint32_t transition) const {
        const auto& a = keys[p.first];
        const auto& b = keys[p.second];
        return {a.object,b.object,transition,uint32_t(a.sensor || b.sensor),{},{}};
    }

    void capture(JPH::BodyID one, JPH::BodyID two, const JPH::ContactManifold* manifold) {
        const auto i = next.fetch_add(1,std::memory_order_relaxed);
        if (i >= raw.size()) return;
        auto& dst = raw[i];
        dst.ordinal = i;
        dst.pair = {one.GetIndex(),two.GetIndex()};
        const bool flip = keys[dst.pair.first].object > keys[dst.pair.second].object;
        if (flip) std::swap(dst.pair.first,dst.pair.second);
        auto& c = dst.event;
        c = contact(dst.pair,manifold ? COSMIC_CONTACT_ADDED : COSMIC_CONTACT_REMOVED);
        if (manifold) {
            const auto normal = manifold->mWorldSpaceNormal;
            c.normal = unpack(flip ? -normal : normal);
            if (!manifold->mRelativeContactPointsOn1.empty())
                c.point = unpack((manifold->GetWorldSpaceContactPointOn1(0) +
                                  manifold->GetWorldSpaceContactPointOn2(0))*0.5f);
        }
    }

    void OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& m,
                        JPH::ContactSettings&) override { capture(a.GetID(),b.GetID(),&m); }
    void OnContactRemoved(const JPH::SubShapeIDPair& pair) override {
        capture(pair.GetBody1ID(),pair.GetBody2ID(),nullptr);
    }

    // Only after Update, with the world's mutex held. Jolt drops inactive
    // pairs when both bodies sleep. Keep the gameplay contact until the
    // shapes actually separate. Match Jolt's solid and sensor tolerances.
    bool present(Pair p) const {
        return keys[p.first].body->IsInBroadPhase() && keys[p.second].body->IsInBroadPhase();
    }
    bool touching(Pair p, float distance) const {
        if (!present(p)) return false;
        const auto& a = *keys[p.first].body;
        const auto& b = *keys[p.second].body;
        JPH::CollideShapeSettings options;
        options.mMaxSeparationDistance = a.IsSensor() || b.IsSensor() ? 0.0f : distance;
        JPH::AnyHitCollisionCollector<JPH::CollideShapeCollector> hits;
        JPH::CollisionDispatch::sCollideShapeVsShape(a.GetShape(),b.GetShape(),
            JPH::Vec3::sOne(),JPH::Vec3::sOne(),a.GetCenterOfMassTransform(),b.GetCenterOfMassTransform(),
            JPH::SubShapeIDCreator(),JPH::SubShapeIDCreator(),options,hits);
        return hits.HadHit();
    }

    bool active(Pair p) const {
        return keys[p.first].body->IsActive() || keys[p.second].body->IsActive();
    }
    void publish(const CosmicContact& c) {
        if (events.size() == raw.size())
            throw exhausted(COSMIC_BUDGET_EVENTS,"Published physics contact events overflowed. Increase maxEvents",
                            uint32_t(raw.size()),events.size()+1);
        events.push_back(c);
    }
    void keep(Pair pair) {
        if (retained.size() >= maxResting)
            throw exhausted(COSMIC_BUDGET_RESTING_PAIRS,"Sleeping contact capacity exhausted. Increase maxPairs",
                            maxResting,uint64_t(maxResting)+1);
        retained.push_back(pair);
    }
    void unmatched(Pair pair, float distance) {
        if (!present(pair) || active(pair)) {
            if (!touching(pair,distance)) {
                publish(contact(pair,COSMIC_CONTACT_REMOVED));
                return;
            }
            // An activation can occur after contact generation. Check
            // again on the next step if no Added callback has arrived.
            revisit = true;
        }
        keep(pair);
    }
public:
    Contacts(uint32_t capacity, uint32_t bodies, uint32_t maxPairs) :
        keys(bodies), changed((bodies+63)/64), raw(capacity), maxResting(maxPairs) {
        events.reserve(capacity);
        retained.reserve(maxPairs);
        resting.reserve(maxPairs);
    }
    void install(const JPH::Body& body,uint32_t slot,bool detailed,bool swept) {
        keys.at(body.GetID().GetIndex()) = {body.GetUserData(),&body,slot,body.IsSensor(),detailed,swept};
        if (detailed && !counts.capacity()) {
            counts.reserve(maxResting);
            merged.reserve(maxResting);
        }
    }
    void exclude(const JPH::Body& a,const JPH::Body& b) { excluded.push_back(key(a,b)); }
    void finishExclusions() { std::sort(excluded.begin(),excluded.end()); }
    bool excludedPair(const JPH::Body& a,const JPH::Body& b) const {
        return !excluded.empty() && std::binary_search(excluded.begin(),excluded.end(),key(a,b));
    }
    void sensorTransition(uint32_t a,uint32_t b,bool enter,CosmicVector3 point={},CosmicVector3 normal={}) {
        // Called after all Jolt jobs have joined and before stable sorting.
        const auto i=next.fetch_add(1,std::memory_order_relaxed);
        if (i>=raw.size())
            throw exhausted(COSMIC_BUDGET_RAW_EVENTS,"Raw physics contact events overflowed. Increase maxEvents",
                            uint32_t(raw.size()),uint64_t(i)+1);
        if (keys[a].object>keys[b].object) {
            std::swap(a,b);
            normal={-normal.x,-normal.y,-normal.z};
        }
        auto& dst=raw[i];
        dst.pair={a,b};
        dst.ordinal=i;
        dst.event=contact(dst.pair,enter ? COSMIC_CONTACT_ADDED : COSMIC_CONTACT_REMOVED);
        if (enter) { dst.event.point=point; dst.event.normal=normal; }
    }
    // An activation sets the slot bit before the solver joins its jobs.
    // Keep that bit while the body is awake. Its first asleep sample
    // clears the bit after publishing the final pose. No body table scan
    // and no concurrent writes to the pose buffers or a shared vector.
    void mark(uint32_t slot) noexcept {
        changed[slot/64].fetch_or(uint64_t{1}<<(slot%64),std::memory_order_relaxed);
    }
    template<class Sample> void sampleChanged(Sample&& sample) {
        for (uint32_t i=0; i<changed.size(); ++i) {
            auto bits = changed[i].load(std::memory_order_relaxed);
            if (!bits) continue;
            uint64_t activeSlots{};
            do {
                const auto offset = std::countr_zero(bits);
                if (sample(i*64+uint32_t(offset))) activeSlots |= uint64_t{1}<<offset;
                bits &= bits-1;
            } while (bits);
            changed[i].store(activeSlots,std::memory_order_relaxed);
        }
    }
    // A sleeping contact can have left Jolt's cache without producing
    // an exit. Revisit those pairs even if the last moving body left.
    void membershipChanged() { revisit = true; }
    void begin() {
        next.store(0,std::memory_order_relaxed);
        woke.store(false,std::memory_order_relaxed);
    }
    uint32_t finish(float distance) {
        auto count = next.load(std::memory_order_relaxed);
        if (count > raw.size())
            throw exhausted(COSMIC_BUDGET_RAW_EVENTS,"Raw physics contact events overflowed. Increase maxEvents",
                            uint32_t(raw.size()),count);
        events.clear();
        if (!count && (resting.empty() || (!woke.load(std::memory_order_relaxed) && !revisit))) return 0;
        revisit = false;
        // Stabilize cross-worker order. Preserve the sequence of events
        // for the same pair across collision substeps.
        if (count > 1)
            std::sort(raw.begin(),raw.begin()+count,[](const Entry& a, const Entry& b) {
                return std::tie(a.event.first,a.event.second,a.ordinal) <
                       std::tie(b.event.first,b.event.second,b.ordinal);
            });

        if (count) count=collapse(count);
        // Merge the already sorted list of sleeping pairs with the new
        // transitions. Only the first add and final removal of each pair
        // can be sleep artefacts. Preserve real exits within a single tick.
        retained.clear();
        size_t old = 0;
        for (uint32_t i=0; i<count; ) {
            const Pair pair = raw[i].pair;
            const auto& c = raw[i].event;
            while (old<resting.size()) {
                const auto p = resting[old];
                if (std::tie(keys[p.first].object,keys[p.second].object) >= std::tie(c.first,c.second)) break;
                unmatched(p,distance);
                ++old;
            }
            uint32_t end = i+1;
            while (end<count && raw[end].pair==pair) ++end;
            if (old<resting.size() && resting[old]==pair) {
                ++old;
                if (c.transition==COSMIC_CONTACT_ADDED) ++i;
            }
            for (; i<end; ++i) {
                const auto& event = raw[i].event;
                if (i+1==end && event.transition==COSMIC_CONTACT_REMOVED &&
                    !keys[pair.first].swept && !keys[pair.second].swept &&
                    !active(pair) && touching(pair,distance)) keep(pair);
                else publish(event);
            }
        }
        while (old<resting.size()) unmatched(resting[old++],distance);
        resting.swap(retained);
        return uint32_t(events.size());
    }
    void read(CosmicContact* output, uint32_t capacity) const {
        require(capacity >= events.size() && (output || events.empty()),"Contact buffer too small");
        if (!events.empty()) std::copy(events.begin(),events.end(),output);
    }
};

} // namespace cosmic::physics
