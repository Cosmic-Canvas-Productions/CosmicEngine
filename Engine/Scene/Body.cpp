#include "Body.hpp"
#include <Core/BodyRules.hpp>

#include <glm/geometric.hpp>
#include <cmath>
#include <stdexcept>
#include <vector>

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

namespace {

template<class T> std::vector<T> copySpan(const T* source,uint32_t count) {
    return count ? std::vector<T>(source,source+count) : std::vector<T>{};
}

// The public handle always points at a flat body view. Only advanced
// bodies pay for these owned arrays. Sharing the immutable owner preserves
// the view across history entries, prefabs, saves and live snapshots.
struct BodyStorage final {
    CosmicRigidBody settings;
    CosmicBodyGeometry view;
    std::vector<CosmicColliderPart> parts;
    std::vector<CosmicVector3> vertices;
    std::vector<uint32_t> indices;
    std::vector<CosmicJoint> joints;

    explicit BodyStorage(const CosmicRigidBody& input) : settings(input),view(*input.geometry),
        parts(copySpan(view.parts,view.partCount)),vertices(copySpan(view.vertices,view.vertexCount)),
        indices(copySpan(view.indices,view.indexCount)),joints(copySpan(view.joints,view.jointCount)) {
        view.parts=parts.data();
        view.vertices=vertices.data();
        view.indices=indices.data();
        view.joints=joints.data();
        settings.geometry=&view;
    }
    BodyStorage(const BodyStorage&)=delete;
    BodyStorage& operator=(const BodyStorage&)=delete;
};

bool same(CosmicVector3 a,CosmicVector3 b) noexcept { return a.x==b.x && a.y==b.y && a.z==b.z; }
bool equal(const CosmicBodyGeometry* a,const CosmicBodyGeometry* b) noexcept {
    if (a==b) return true;
    if (!a || !b || a->partCount!=b->partCount || a->vertexCount!=b->vertexCount ||
        a->indexCount!=b->indexCount || a->jointCount!=b->jointCount) return false;
    for (uint32_t i=0;i<a->partCount;++i) {
        const auto& u=a->parts[i];
        const auto& v=b->parts[i];
        const auto r=u.rotation,s=v.rotation;
        if (u.shape!=v.shape || u.vertexCount!=v.vertexCount || u.indexCount!=v.indexCount ||
            !same(u.size,v.size) || !same(u.position,v.position) ||
            r.x!=s.x || r.y!=s.y || r.z!=s.z || r.w!=s.w) return false;
    }
    for (uint32_t i=0;i<a->jointCount;++i) {
        const auto& u=a->joints[i];
        const auto& v=b->joints[i];
        if (u.other!=v.other || u.kind!=v.kind || u.flags!=v.flags || !same(u.pivot,v.pivot) ||
            !same(u.axis,v.axis) || u.minimum!=v.minimum || u.maximum!=v.maximum ||
            u.friction!=v.friction) return false;
    }
    for (uint32_t i=0;i<a->vertexCount;++i)
        if (!same(a->vertices[i],b->vertices[i])) return false;
    for (uint32_t i=0;i<a->indexCount;++i)
        if (a->indices[i]!=b->indices[i]) return false;
    return true;
}

} // namespace

BodyComponent::BodyComponent(const CosmicRigidBody& settings) {
    if (const char* problem = body::issue(settings)) throw std::invalid_argument(problem);
    if (!settings.geometry) value=std::make_shared<const CosmicRigidBody>(settings);
    else {
        const auto owned=std::make_shared<const BodyStorage>(settings);
        value=std::shared_ptr<const CosmicRigidBody>(owned,&owned->settings);
    }
}

size_t BodyComponent::storageBytes() const noexcept {
    if (!value) return 0;
    if (!value->geometry) return sizeof(CosmicRigidBody);
    return sizeof(BodyStorage)-sizeof(CosmicBodyGeometry)+body::geometryBytes(value->geometry);
}

bool BodyComponent::operator==(const BodyComponent& other) const noexcept {
    if (value==other.value) return true;
    if (!value || !other.value) return false;
    const auto& a = *value;
    const auto& b = *other.value;
    return a.motion==b.motion && a.shape==b.shape && a.flags==b.flags && a.layer==b.layer && a.mask==b.mask &&
           same(a.size,b.size) && same(a.linear,b.linear) && same(a.angular,b.angular) && a.mass==b.mass &&
           a.friction==b.friction && a.restitution==b.restitution && a.linearDamping==b.linearDamping &&
           a.angularDamping==b.angularDamping && a.gravityFactor==b.gravityFactor &&
           equal(a.geometry,b.geometry);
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
