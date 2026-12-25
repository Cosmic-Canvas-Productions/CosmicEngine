#pragma once

#include "Collision.hpp"

#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <cstdio>
#include <span>

namespace cosmic::physics {

inline JPH::RefConst<JPH::Shape> checkedShape(const JPH::ShapeSettings& settings,uint64_t object,uint32_t part) {
    auto result=settings.Create();
    if (result.HasError()) {
        thread_local char message[384];
        std::snprintf(message,sizeof(message),"Collision shape %u could not be built. %s",part,result.GetError().c_str());
        throw Failure{COSMIC_PHYSICS_ARGUMENT,message,object};
    }
    return result.Get().GetPtr();
}

// Settings own their shape references while the compound is assembled.
// Even a single offset part must pass through the compound builder so its
// local frame and centre of mass survive shape construction.
inline JPH::RefConst<JPH::Shape> buildGeometry(const CosmicBody& desc,auto& primitiveCache) {
    const auto& g=*desc.geometry;
    JPH::StaticCompoundShapeSettings compound;
    uint32_t first=0,base=0;
    for (uint32_t i=0;i<g.partCount;++i) {
        const auto& part=g.parts[i];
        JPH::RefConst<JPH::Shape> child;
        if (part.shape==COSMIC_TRIANGLE_MESH) {
            JPH::VertexList vertices;
            vertices.reserve(part.vertexCount);
            for (uint32_t v=0;v<part.vertexCount;++v) {
                const auto p=g.vertices[base+v];
                vertices.emplace_back(p.x,p.y,p.z);
            }
            JPH::IndexedTriangleList triangles;
            triangles.reserve(part.indexCount/3);
            for (uint32_t k=first;k<first+part.indexCount;k+=3)
                triangles.emplace_back(g.indices[k],g.indices[k+1],g.indices[k+2],0);
            JPH::MeshShapeSettings mesh(std::move(vertices),std::move(triangles));
            child=checkedShape(mesh,desc.object,i);
        } else if (part.shape==COSMIC_CONVEX_HULL) {
            JPH::ConvexHullShapeSettings hull;
            hull.mMaxConvexRadius=JPH::cDefaultConvexRadius;
            hull.mPoints.reserve(part.vertexCount);
            for (uint32_t v=0;v<part.vertexCount;++v) hull.mPoints.push_back(vector(g.vertices[base+v]));
            child=checkedShape(hull,desc.object,i);
            require(child->GetVolume()>0,"Convex collider has no enclosed volume at solver precision",desc.object);
        } else {
            CosmicBody primitive{};
            primitive.shape=part.shape;
            primitive.size=part.size;
            child=primitiveCache.find(primitive);
        }
        compound.AddShape(vector(part.position),rotation(part.rotation),child.GetPtr(),i);
        first+=part.indexCount;
        base+=part.vertexCount;
    }
    const auto shape=checkedShape(compound,desc.object,g.partCount);
    require(!(desc.flags&COSMIC_CONTINUOUS) || (desc.flags&COSMIC_SENSOR) || shape->GetInnerRadius()>0,
            "Continuous motion needs a shape with positive thickness",desc.object);
    return shape;
}

class JointTable {
    std::vector<JPH::Ref<JPH::TwoBodyConstraint>> joints;

    struct Placement {
        JPH::Vec3 position;
        JPH::Quat orientation;
    };
    static Placement reference(const CosmicBody& body) {
        const auto q=body.referenceRotation;
        if (q.x==0 && q.y==0 && q.z==0 && q.w==0) return {vector(body.position),rotation(body.rotation)};
        return {vector(body.referencePosition),rotation(q)};
    }

    // Jolt uses centre-of-mass local frames. Authoring uses the visual
    // origin. Derive both constraint frames from the initial placement so
    // loading a swinging door halfway open cannot redefine its stops.
    static JPH::TwoBodyConstraint* create(const CosmicJoint& joint,
                                         JPH::Body& a,Placement parent,JPH::Body& b,Placement child) {
        const auto relative=parent.orientation.Conjugated()*child.orientation;
        const auto pivot=vector(joint.pivot);
        const auto parentPivot=parent.orientation.Conjugated()*(child.position-parent.position)+relative*pivot;
        const auto anchors=[&](auto& settings) {
            settings.mSpace=JPH::EConstraintSpace::LocalToBodyCOM;
            settings.mPoint1=parentPivot-(joint.other ? a.GetShape()->GetCenterOfMass() : JPH::Vec3::sZero());
            settings.mPoint2=pivot-b.GetShape()->GetCenterOfMass();
        };
        if (joint.kind==COSMIC_POINT) {
            JPH::PointConstraintSettings point;
            anchors(point);
            return point.Create(a,b);
        }
        if (joint.kind==COSMIC_FIXED) {
            JPH::FixedConstraintSettings fixed;
            anchors(fixed);
            fixed.mAxisX1=relative.RotateAxisX();
            fixed.mAxisY1=relative.RotateAxisY();
            return fixed.Create(a,b);
        }
        const auto axis=vector(joint.axis).Normalized();
        const auto normal=axis.GetNormalizedPerpendicular();
        if (joint.kind==COSMIC_HINGE) {
            JPH::HingeConstraintSettings hinge;
            anchors(hinge);
            hinge.mHingeAxis1=relative*axis;
            hinge.mHingeAxis2=axis;
            hinge.mNormalAxis1=relative*normal;
            hinge.mNormalAxis2=normal;
            hinge.mLimitsMin=joint.minimum;
            hinge.mLimitsMax=joint.maximum;
            hinge.mMaxFrictionTorque=joint.friction;
            return hinge.Create(a,b);
        }
        JPH::SliderConstraintSettings slider;
        anchors(slider);
        slider.mSliderAxis1=relative*axis;
        slider.mSliderAxis2=axis;
        slider.mNormalAxis1=relative*normal;
        slider.mNormalAxis2=normal;
        slider.mLimitsMin=joint.minimum;
        slider.mLimitsMax=joint.maximum;
        slider.mMaxFrictionForce=joint.friction;
        return slider.Create(a,b);
    }

    static bool present(const JPH::Body& a,const JPH::Body& b) {
        return b.IsInBroadPhase() && (&a==&JPH::Body::sFixedToWorld || a.IsInBroadPhase()) &&
               (a.IsDynamic() || b.IsDynamic());
    }
public:
    void install(JPH::PhysicsSystem& solver,Contacts& contacts,const auto& slots,
                 std::span<const CosmicBody> definitions,std::span<const uint32_t> order) {
        size_t count=0;
        for (const auto& desc:definitions) if (desc.geometry) count+=desc.geometry->jointCount;
        if (!count) return;
        if (count>262144) throw exhausted(COSMIC_BUDGET_JOINTS,"A world can have at most 262144 authored joints",262144,count);
        joints.reserve(count);
        for (const auto index:order) {
            const auto& desc=definitions[index];
            if (!desc.geometry || !desc.geometry->jointCount) continue;
            for (const auto& joint:std::span(desc.geometry->joints,desc.geometry->jointCount)) {
                auto* parent=&JPH::Body::sFixedToWorld;
                auto& child=*slots[index].body;
                Placement rest{JPH::Vec3::sZero(),JPH::Quat::sIdentity()};
                if (joint.other) {
                    const auto found=std::lower_bound(order.begin(),order.end(),joint.other,
                        [&](uint32_t slot,uint64_t other){ return definitions[slot].object<other; });
                    require(found!=order.end() && definitions[*found].object==joint.other && *found!=index,
                            "Joint must refer to a different registered body",desc.object);
                    parent=slots[*found].body;
                    rest=reference(definitions[*found]);
                    if (!(joint.flags&COSMIC_COLLIDE_CONNECTED)) contacts.exclude(*parent,child);
                }
                JPH::Ref<JPH::TwoBodyConstraint> constraint=create(joint,*parent,rest,child,reference(desc));
                constraint->SetEnabled(present(*parent,child));
                solver.AddConstraint(constraint.GetPtr());
                joints.push_back(constraint);
            }
        }
        contacts.finishExclusions();
    }

    // Disabled constraints remain registered. No step-time allocation, no
    // impulse cached across suspension and no force on a parked neighbour.
    void synchronize(JPH::BodyInterface& bodies) {
        for (const auto& constraint:joints) {
            const auto& a=*constraint->GetBody1();
            const auto& b=*constraint->GetBody2();
            const bool enabled=present(a,b);
            if (constraint->GetEnabled()==enabled) continue;
            constraint->SetEnabled(enabled);
            constraint->ResetWarmStart();
            for (const auto* body:{&a,&b})
                if (body->IsDynamic() && body->IsInBroadPhase()) bodies.ActivateBody(body->GetID());
        }
    }

    void remove(JPH::PhysicsSystem& solver) {
        for (auto& constraint:joints) solver.RemoveConstraint(constraint.GetPtr());
        joints.clear();
    }
};

} // namespace cosmic::physics
