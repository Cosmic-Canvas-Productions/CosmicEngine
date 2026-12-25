#pragma once

#include "Collision.hpp"

#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/PhysicsStepListener.h>
#include <Jolt/Physics/PhysicsSystem.h>

namespace cosmic::physics {

inline bool continuousSensor(uint32_t flags) {
    constexpr uint32_t swept=COSMIC_SENSOR|COSMIC_CONTINUOUS;
    return (flags&swept)==swept;
}

// Jolt's solid-body continuous solver excludes sensors. Capture actual
// trajectories at each collision substep, then sweep pairs in relative
// coordinates after all jobs join. No impulses, teleports between ticks or
// solver callbacks are introduced by this additional detection pass.
class SweptSensors final : public JPH::PhysicsStepListener {
    struct Member {
        const JPH::Body* body{};
        uint32_t path{};
        bool sensor{};
        JPH::AABox bounds;
    };
    struct Pair {
        uint64_t key;
        bool visited;
    };
    struct Candidates final : JPH::CollideShapeBodyCollector {
        std::vector<uint32_t> ids;
        void AddHit(const JPH::BodyID& id) override { ids.push_back(id.GetIndex()); }
    } candidates;
    std::vector<Member> members;
    std::vector<uint32_t> sensors,movers;
    std::vector<JPH::RMat44> paths;
    std::vector<Pair> live,retained;
    uint32_t samples{},maxPairs{};
    bool installed{};

    void OnStep(const JPH::PhysicsStepListenerContext&) override {
        // The listener runs once per collision substep before integration.
        // Jolt holds the body locks. No queries or allocations in this callback.
        for (auto index:movers) {
            const auto& member=members[index];
            if (member.body->IsInBroadPhase())
                paths[samples*movers.size()+member.path]=member.body->GetCenterOfMassTransform();
        }
        ++samples;
    }

    JPH::RMat44 transform(const Member& m,uint32_t step) const {
        if (step==samples || m.body->IsStatic()) return m.body->GetCenterOfMassTransform();
        return paths[step*movers.size()+m.path];
    }

    // Query the final broad phase. Inflate by the largest observed travel
    // of any moving bound, then compare the two swept bounds. This includes
    // a fast object even when both endpoint AABBs miss the trigger.
    JPH::Vec3 updateBounds() {
        auto growth=JPH::Vec3::sZero();
        for (auto index:movers) {
            auto& m=members[index];
            if (!m.body->IsInBroadPhase()) continue;
            const auto& final=m.body->GetWorldSpaceBounds();
            m.bounds=final;
            for (uint32_t i=0;i<samples;++i)
                m.bounds.Encapsulate(m.body->GetShape()->GetWorldSpaceBounds(transform(m,i),JPH::Vec3::sOne()));
            growth=JPH::Vec3::sMax(growth,JPH::Vec3::sMax(final.mMin-m.bounds.mMin,m.bounds.mMax-final.mMax));
        }
        return growth;
    }
    void test(uint32_t a,uint32_t b,Contacts& contacts) {
        const auto key=uint64_t(std::min(a,b))<<32 | std::max(a,b);
        auto previous=std::lower_bound(live.begin(),live.end(),key,[](const Pair& p,uint64_t v){return p.key<v;});
        bool inside=previous!=live.end() && previous->key==key;
        if (inside) previous->visited=true;

        // A static mesh can be a trigger. Always cast the moving shape.
        if (members[a].body->IsStatic()) std::swap(a,b);
        const auto& one=members[a];
        const auto& two=members[b];
        const auto* shape1=one.body->GetShape();
        const auto* shape2=two.body->GetShape();
        const auto unit=JPH::Vec3::sOne();
        const auto enter=[&](const auto& hit,JPH::Vec3Arg offset) {
            const auto point=offset+(hit.mContactPointOn1+hit.mContactPointOn2)*.5f;
            contacts.sensorTransition(a,b,true,unpack(point),unpack(hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero())));
            inside=true;
        };

        // Check both endpoints. A complete passage produces an enter and
        // exit in the same tick. A body that ends inside stays tracked.
        // As with solid LinearCast, rotation is sampled at substep boundaries.
        JPH::CollideShapeSettings overlap;
        overlap.mBackFaceMode=JPH::EBackFaceMode::CollideWithBackFaces;
        for (uint32_t i=0;i<=samples;++i) {
            const auto first=transform(one,i),second=transform(two,i);
            JPH::ClosestHitCollisionCollector<JPH::CollideShapeCollector> ends;
            JPH::CollisionDispatch::sCollideShapeVsShape(shape1,shape2,unit,unit,first,second,
                JPH::SubShapeIDCreator(),JPH::SubShapeIDCreator(),overlap,ends);
            if (ends.HadHit()) {
                if (!inside) enter(ends.mHit,JPH::Vec3::sZero());
                continue;
            }
            if (inside) {
                contacts.sensorTransition(a,b,false);
                inside=false;
            }
            if (i==samples) break;
            const auto travel=transform(two,i+1).GetTranslation()-second.GetTranslation();
            const auto relative=(transform(one,i+1).GetTranslation()-first.GetTranslation())-travel;
            if (relative.IsNearZero()) continue;
            JPH::ShapeCastSettings options;
            options.SetBackFaceMode(JPH::EBackFaceMode::CollideWithBackFaces);
            options.mUseShrunkenShapeAndConvexRadius=true;
            options.mReturnDeepestPoint=true;
            JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> hits;
            const JPH::ShapeCast sweep(shape1,unit,first,relative);
            JPH::CollisionDispatch::sCastShapeVsShapeWorldSpace(sweep,options,shape2,unit,{},second,
                JPH::SubShapeIDCreator(),JPH::SubShapeIDCreator(),hits);
            if (hits.HadHit()) enter(hits.mHit,travel*hits.mHit.mFraction);
        }
        if (inside) {
            if (retained.size()>=maxPairs)
                throw exhausted(COSMIC_BUDGET_SENSOR_PAIRS,"Continuous sensor pair capacity exhausted. Increase maxPairs",
                                maxPairs,uint64_t(maxPairs)+1);
            retained.push_back({key,false});
        }
    }

public:
    void install(JPH::PhysicsSystem& solver,const auto& slots,const CosmicPhysicsSettings& settings) {
        if (std::none_of(slots.begin(),slots.end(),[](const auto& slot){return continuousSensor(slot.flags);}))
            return;
        maxPairs=settings.maxPairs;
        live.reserve(maxPairs);
        retained.reserve(maxPairs);
        candidates.ids.reserve(slots.size());
        members.resize(slots.size());
        for (const auto& slot:slots) {
            const auto index=slot.body->GetID().GetIndex();
            auto& m=members.at(index);
            m.body=slot.body;
            m.sensor=continuousSensor(slot.flags);
            if (m.sensor) sensors.push_back(index);
            if (!slot.body->IsStatic()) {
                m.path=uint32_t(movers.size());
                movers.push_back(index);
            }
        }
        paths.resize(movers.size()*settings.steps);
        solver.AddStepListener(this);
        installed=true;
    }
    void remove(JPH::PhysicsSystem& solver) {
        if (installed) solver.RemoveStepListener(this);
        installed=false;
    }
    void begin() { samples=0; }

    void finish(const JPH::PhysicsSystem& solver,const Layers& layers,Contacts& contacts) {
        if (!installed) return;
        const auto growth=updateBounds();
        retained.clear();
        for (auto index:sensors) {
            auto& m=members[index];
            const auto& sensor=*m.body;
            if (!sensor.IsInBroadPhase() || !layers.mask(sensor.GetObjectLayer())) continue;
            if (sensor.IsStatic()) m.bounds=sensor.GetWorldSpaceBounds();
            auto query=m.bounds;
            query.ExpandBy(growth);
            candidates.Reset();
            candidates.ids.clear();
            solver.GetBroadPhaseQuery().CollideAABox(query,candidates,
                solver.GetDefaultBroadPhaseLayerFilter(sensor.GetObjectLayer()),
                solver.GetDefaultLayerFilter(sensor.GetObjectLayer()));
            for (auto hit:candidates.ids) {
                const auto& other=members[hit];
                if (hit==index || (other.sensor && hit<index) || contacts.excludedPair(sensor,*other.body)) continue;
                if (!m.bounds.Overlaps(other.body->IsStatic() ? other.body->GetWorldSpaceBounds() : other.bounds)) continue;
                test(index,hit,contacts);
            }
        }
        // An old pair outside the sweep bounds or with a suspended body
        // still needs one removal. No stale ID can escape to the next tick.
        for (const auto& pair:live)
            if (!pair.visited) contacts.sensorTransition(uint32_t(pair.key>>32),uint32_t(pair.key),false);
        std::sort(retained.begin(),retained.end(),[](const Pair& a,const Pair& b){return a.key<b.key;});
        live.swap(retained);
    }
};

} // namespace cosmic::physics
