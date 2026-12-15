#pragma once

#include <Core/RigidBody.h>
#include "TransformGraph.hpp"

#include <cstddef>
#include <memory>

namespace cosmic::scene {

// The collider's local centre and orientation come from the scene root.
// Size is authored in metres, independent of all child mesh transforms.
constexpr CosmicRigidBody bodyDefaults(CosmicMotion motion, CosmicShape shape, CosmicVector3 size) noexcept {
    CosmicRigidBody result{};
    result.motion = motion;
    result.shape = shape;
    result.mask = 255;
    result.size = size;
    result.mass = motion == COSMIC_DYNAMIC ? 1.f : 0.f;
    result.friction = .5f;
    result.linearDamping = result.angularDamping = .05f;
    result.gravityFactor = 1.f;
    return result;
}

constexpr CosmicScenePhysics physicsDefaults() noexcept {
    return {{0,-9.81f,0},1,1,4096,2048,1024,4u<<20,4096};
}

// Empty scene settings leave configuration to the game. A present value
// overrides the defaults and owns the one physics configuration for Play.
class PhysicsSettings {
public:
    explicit PhysicsSettings(const CosmicScenePhysics& definition);
    const CosmicScenePhysics& get() const noexcept { return value; }
    bool operator==(const PhysicsSettings& other) const noexcept;
private:
    CosmicScenePhysics value;
};

// Cache immutable definitions in the document, history and save copies.
// An empty component needs no heap storage. A change replaces a whole
// value. No solver or managed runtime is needed to edit or serialize it.
class BodyComponent {
public:
    BodyComponent() = default;
    explicit BodyComponent(const CosmicRigidBody& settings);
    explicit operator bool() const noexcept { return bool(value); }
    const CosmicRigidBody* get() const noexcept { return value.get(); }
    const CosmicRigidBody& operator*() const noexcept { return *value; }
    bool operator==(const BodyComponent& other) const noexcept;
    size_t storageBytes() const noexcept { return value ? sizeof(CosmicRigidBody) : 0; }
    static const char* rootIssue(const Transform& transform) noexcept;
    void validateRoot(const Transform& transform) const;

private:
    std::shared_ptr<const CosmicRigidBody> value;
};

} // namespace cosmic::scene
