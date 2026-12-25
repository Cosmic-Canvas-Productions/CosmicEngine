#pragma once

#include "Collision.hpp"

#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/TransformedShape.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>

#include <limits>
#include <span>
#include <type_traits>

namespace cosmic::physics {

inline float boxBevel(CosmicVector3 size) noexcept {
    return std::min({0.05f,size.x*0.25f,size.y*0.25f,size.z*0.25f});
}

namespace queries {

// Order the same way for one hit, a truncated prefix or a full list.
// A nearest contact at the start has fraction zero. Prefer the deepest
// such contact. The scene ID breaks exact ties independently of Jolt IDs.
inline bool precedes(const CosmicShapeHit& a, const CosmicShapeHit& b) noexcept {
    if (a.fraction!=b.fraction) return a.fraction<b.fraction;
    if (a.depth!=b.depth) return a.depth>b.depth;
    return a.object<b.object;
}

template<class Base>
class Hits final : public Base {
    std::span<CosmicShapeHit> output;
    JPH::Vec3 offset;
    bool closest;
    uint64_t id{};
    uint32_t sensor{}, total{};
    CosmicShapeHit candidate{};
    const JPH::RShapeCast* path{};

    // GJK can round a contact at exactly the segment end beyond Jolt's
    // exclusive fraction bound. Retry just those candidates at the final
    // pose. Never extend the gameplay segment to match the search margin.
    bool touchesEnd() const {
        auto end = path->mCenterOfMassStart;
        end.SetTranslation(offset+path->mDirection);
        JPH::CollideShapeSettings settings;
        settings.mMaxSeparationDistance = 1.0e-6f;
        JPH::AnyHitCollisionCollector<JPH::CollideShapeCollector> contact;
        this->GetContext()->CollideShape(path->mShape,path->mScale,end,settings,end.GetTranslation(),contact,{});
        return contact.HadHit();
    }

public:
    Hits(std::span<CosmicShapeHit> buffer, JPH::Vec3Arg origin, bool first)
        : output(buffer), offset(origin), closest(first) {}

    void sweep(const JPH::RShapeCast& cast) {
        path = &cast;
        const float slack = std::max(4*std::numeric_limits<float>::epsilon(),2.0e-6f/cast.mDirection.Length());
        this->ResetEarlyOutFraction(1.0f+slack);
    }

    void OnBody(const JPH::Body& body) override {
        id = body.GetUserData();
        sensor = uint32_t(body.IsSensor());
        candidate.object = 0;
    }

    void AddHit(const typename Base::ResultType& hit) override {
        float fraction{};
        if constexpr (std::is_same_v<Base,JPH::CastShapeCollector>) {
            fraction = hit.mFraction;
            if (fraction>1) {
                if (!touchesEnd()) return;
                fraction = 1;
            }
        }
        const float depth = fraction==0 ? std::max(hit.mPenetrationDepth,0.0f) : 0;
        const auto normal = (-hit.mPenetrationAxis).NormalizedOr(JPH::Vec3::sZero());
        CosmicShapeHit item{id,unpack(offset+hit.mContactPointOn2),fraction,unpack(normal),depth,sensor,0};
        if (!candidate.object || precedes(item,candidate)) candidate = item;
    }

    void OnBodyEnd() override {
        if (!candidate.object) return;
        const auto index = total++;
        if (output.empty()) return;
        if (closest) {
            if (!index || precedes(candidate,output[0])) {
                output[0] = candidate;
                if constexpr (std::is_same_v<Base,JPH::CastShapeCollector>) {
                    // Let equal-distance hits through for tie breaking.
                    // Keep a positive bound for other initial overlaps.
                    const float limit = candidate.fraction+std::numeric_limits<float>::epsilon();
                    if (candidate.fraction<1 && limit<this->GetEarlyOutFraction()) this->UpdateEarlyOutFraction(limit);
                }
            }
            return;
        }
        // Keep only the best k hits in the caller's storage. Still count
        // every body, even when the caller supplied a zero-length buffer.
        auto* begin = output.data();
        if (index<output.size()) {
            begin[index] = candidate;
            std::push_heap(begin,begin+index+1,precedes);
        } else if (precedes(candidate,begin[0])) {
            auto* end = begin+output.size();
            std::pop_heap(begin,end,precedes);
            end[-1] = candidate;
            std::push_heap(begin,end,precedes);
        }
    }

    uint32_t finish() {
        const auto count = std::min<size_t>(total,output.size());
        if (!closest && count>1) std::sort_heap(output.data(),output.data()+count,precedes);
        return total;
    }
};

// The stack shape and filter are borrowed by this synchronous query only.
// Compute contacts relative to the starting centre to preserve precision.
inline uint32_t run(const JPH::NarrowPhaseQuery& scene,const Layers& layers,const CosmicShapeQuery& q,
                    const JPH::Shape& shape, std::span<CosmicShapeHit> output, bool closest) {
    const auto at = vector(q.origin);
    const auto start = JPH::RMat44::sRotationTranslation(rotation(q.rotation),at);
    const auto scale = JPH::Vec3::sReplicate(1);
    const QueryFilter filter(q,layers);
    if (body::stationary(q.displacement)) {
        Hits<JPH::CollideShapeCollector> hits(output,at,closest);
        scene.CollideShape(&shape,scale,start,{},at,hits,{},{},filter);
        return hits.finish();
    }
    JPH::ShapeCastSettings settings;
    settings.mBackFaceModeConvex = JPH::EBackFaceMode::CollideWithBackFaces;
    settings.mUseShrunkenShapeAndConvexRadius = true;
    settings.mReturnDeepestPoint = true;
    Hits<JPH::CastShapeCollector> hits(output,at,closest);
    const JPH::RShapeCast cast(&shape,scale,start,vector(q.displacement));
    hits.sweep(cast);
    scene.CastShape(cast,settings,at,hits,{},{},filter);
    return hits.finish();
}

inline uint32_t query(const JPH::NarrowPhaseQuery& scene,const Layers& layers,const CosmicShapeQuery& q,
                      std::span<CosmicShapeHit> output, bool closest) {
    if (!q.mask) return 0;
    const auto size = q.size;
    if (q.shape==COSMIC_SPHERE)
        return run(scene,layers,q,JPH::SphereShape(size.x),output,closest);
    if (q.shape==COSMIC_BOX)
        return run(scene,layers,q,JPH::BoxShape(vector(size),boxBevel(size)),output,closest);
    return run(scene,layers,q,JPH::CapsuleShape(size.y,size.x),output,closest);
}

} // namespace queries
} // namespace cosmic::physics
