#pragma once

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionDispatch.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/ScaleHelpers.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/TransformedShape.h>

#include <cmath>

namespace cosmic::physics {

// A sphere on a large box can send Jolt's generic convex test through
// iterative penetration solving every tick. Use the exact signed distance
// to the same reduced box plus its convex radius. Face, edge, corner and
// interior cases all produce a single contact. Casts still belong to Jolt.
inline void sphereBox(const JPH::Shape* first, const JPH::Shape* second,
                      JPH::Vec3Arg scale1, JPH::Vec3Arg scale2,
                      JPH::Mat44Arg sphere, JPH::Mat44Arg box,
                      const JPH::SubShapeIDCreator& id1, const JPH::SubShapeIDCreator& id2,
                      const JPH::CollideShapeSettings& settings, JPH::CollideShapeCollector& hits,
                      const JPH::ShapeFilter&) {
    using JPH::Vec3;
    const auto& ball = *static_cast<const JPH::SphereShape*>(first);
    const auto& block = *static_cast<const JPH::BoxShape*>(second);
    const float radius = ball.GetRadius()*std::abs(scale1.GetX());
    const float bevel = JPH::ScaleHelpers::ScaleConvexRadius(block.GetConvexRadius(),scale2);
    const Vec3 core = block.GetHalfExtent()*scale2.Abs()-Vec3::sReplicate(bevel);
    const Vec3 delta = sphere.GetTranslation()-box.GetTranslation();
    const Vec3 center = box.Multiply3x3Transposed(delta);
    const Vec3 offset = center-Vec3::sClamp(center,-core,core);
    const float squared = offset.LengthSq();
    const float limit = radius+bevel+settings.mMaxSeparationDistance;
    if (limit >= 0 && squared > limit*limit) return;

    Vec3 outward;
    float distance;
    if (squared>1.0e-30f) {
        distance = std::sqrt(squared);
        outward = offset/distance;
    } else {
        // The centre is inside the core, or lies on its boundary. Resolve
        // through a nearest face, breaking exact ties in X, Y, Z order.
        const auto room = core-center.Abs();
        const unsigned axis = room.GetX()<=room.GetY() && room.GetX()<=room.GetZ() ? 0 :
                         room.GetY()<=room.GetZ() ? 1 : 2;
        outward = Vec3::sZero();
        outward.SetComponent(axis,center[axis]<0 ? -1.0f : 1.0f);
        distance = -room[axis];
    }
    const float depth = radius+bevel-distance;
    if (depth < -settings.mMaxSeparationDistance || -depth >= hits.GetEarlyOutFraction()) return;

    const Vec3 axis = box.Multiply3x3(-outward);
    const Vec3 onBall = sphere.GetTranslation()+axis*radius;
    const Vec3 onBox = onBall-axis*depth;
    JPH::CollideShapeResult result(onBall,onBox,axis,depth,id1.GetID(),id2.GetID(),
                                     JPH::TransformedShape::sGetBodyID(hits.GetContext()));
    if (settings.mCollectFacesMode==JPH::ECollectFacesMode::CollectFaces)
        block.GetSupportingFace(JPH::SubShapeID(),-outward,scale2,box,result.mShape2Face);
    hits.AddHit(result);
}

inline void installSphereBox() {
    using namespace JPH;
    CollisionDispatch::sRegisterCollideShape(EShapeSubType::Sphere,EShapeSubType::Box,sphereBox);
    CollisionDispatch::sRegisterCollideShape(EShapeSubType::Box,EShapeSubType::Sphere,
                                             CollisionDispatch::sReversedCollideShape);
}

} // namespace cosmic::physics
