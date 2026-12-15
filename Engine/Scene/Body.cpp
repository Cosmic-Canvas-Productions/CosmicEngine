#include "Body.hpp"
#include <Core/BodyRules.hpp>

#include <glm/geometric.hpp>
#include <cmath>
#include <stdexcept>

namespace cosmic::scene {

PhysicsSettings::PhysicsSettings(const CosmicScenePhysics& definition) : value(definition) {
    if (const char* problem=body::settingsIssue(value)) throw std::invalid_argument(problem);
}

bool PhysicsSettings::operator==(const PhysicsSettings& other) const noexcept {
    const auto& a=value;
    const auto& b=other.value;
    return a.gravity.x==b.gravity.x && a.gravity.y==b.gravity.y && a.gravity.z==b.gravity.z &&
           a.workers==b.workers && a.steps==b.steps && a.maxPairs==b.maxPairs &&
           a.maxConstraints==b.maxConstraints && a.maxEvents==b.maxEvents &&
           a.scratchBytes==b.scratchBytes && a.maxCommands==b.maxCommands;
}

BodyComponent::BodyComponent(const CosmicRigidBody& settings) {
    if (const char* problem = body::issue(settings)) throw std::invalid_argument(problem);
    value = std::make_shared<const CosmicRigidBody>(settings);
}

bool BodyComponent::operator==(const BodyComponent& other) const noexcept {
    if (value==other.value) return true;
    if (!value || !other.value) return false;
    const auto& a = *value;
    const auto& b = *other.value;
    const auto same=[](CosmicVector3 u,CosmicVector3 v) {
        return u.x==v.x && u.y==v.y && u.z==v.z;
    };
    return a.motion==b.motion && a.shape==b.shape && a.flags==b.flags && a.layer==b.layer && a.mask==b.mask &&
           same(a.size,b.size) && same(a.linear,b.linear) && same(a.angular,b.angular) && a.mass==b.mass &&
           a.friction==b.friction && a.restitution==b.restitution && a.linearDamping==b.linearDamping &&
           a.angularDamping==b.angularDamping && a.gravityFactor==b.gravityFactor;
}

const char* BodyComponent::rootIssue(const Transform& transform) noexcept {
    if (transform.parent) return "A physics body must be a scene root. Attach visuals below it";
    const auto& m = transform.local;
    if (!body::bounded({m[3].x,m[3].y,m[3].z},body::maxPosition))
        return "Invalid body position";
    // All columns must form a right-handed orthonormal basis. Negative
    // determinants, nonfinite values, shear and scaling cannot be silently
    // dropped while converting the orientation to a unit quaternion.
    const glm::vec3 x(m[0]), y(m[1]), z(m[2]);
    constexpr auto close = [](float f) { return std::abs(f)<=0.000005f; };
    if (!(close(glm::dot(x,x)-1) && close(glm::dot(y,y)-1) && close(glm::dot(z,z)-1) &&
          close(glm::dot(x,y)) && close(glm::dot(x,z)) && close(glm::dot(y,z)) &&
          glm::dot(glm::cross(x,y),z)>0 && m[0].w==0 && m[1].w==0 && m[2].w==0 && m[3].w==1))
        return "A physics root needs a finite rigid pose. Scale the child mesh";
    return nullptr;
}

void BodyComponent::validateRoot(const Transform& transform) const {
    if (!value) return;
    if (const char* issue=rootIssue(transform)) throw std::invalid_argument(issue);
}

} // namespace cosmic::scene
