#pragma once

#include "Physics.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace trial {

inline void check(bool result, const char* message) {
    if (!result) throw std::runtime_error(std::string(message) + ". " + cosmic_physics_error());
}
inline void ok(int code) { check(code == COSMIC_PHYSICS_OK,"Physics API failure"); }

inline CosmicPhysicsSettings settings(uint32_t workers = 1) {
    return {COSMIC_PHYSICS_VERSION,workers,1,4096,2048,1024,4u<<20,1.0f/120,{0,0,-9.81f},0};
}
inline CosmicBody box(uint64_t id, CosmicVector3 at, CosmicVector3 half,
                      uint32_t motion = COSMIC_STATIC) {
    CosmicBody b{};
    b.object = id;
    b.motion = motion;
    b.shape = COSMIC_BOX;
    b.mask = 255;
    b.size = half;
    b.position = at;
    b.rotation.w = 1;
    b.mass = motion == COSMIC_DYNAMIC ? 1.0f : 0.0f;
    b.gravityFactor = 1.0f;
    b.friction = 0.5f;
    return b;
}
inline CosmicBody ball(uint64_t id, CosmicVector3 at, float radius = 0.5f) {
    auto b = box(id,at,{radius,0,0},COSMIC_DYNAMIC);
    b.shape = COSMIC_SPHERE;
    return b;
}

struct World {
    std::unique_ptr<CosmicPhysics,decltype(&cosmic_physics_close)> handle{nullptr,cosmic_physics_close};
    CosmicPhysicsFrame frame{};
    std::vector<CosmicBodyPose> poses;
    std::vector<CosmicContact> events;

    explicit World(const std::vector<CosmicBody>& bodies, CosmicPhysicsSettings cfg = settings()) :
        poses(bodies.size()), events(cfg.maxEvents) {
        CosmicPhysics* result{};
        ok(cosmic_physics_open(&cfg,bodies.data(),uint32_t(poses.size()),&result,&frame));
        handle.reset(result);
        ok(cosmic_physics_poses(get(),frame.stamp,poses.data(),frame.bodies));
    }
    CosmicPhysics* get() const { return handle.get(); }

    int attempt(std::span<const CosmicPhysicsCommand> input) {
        return cosmic_physics_step(get(),frame.stamp,input.data(),uint32_t(input.size()),poses.data(),frame.bodies,&frame);
    }
    void advance(std::span<const CosmicPhysicsCommand> input = {}) {
        ok(attempt(input));
        if (frame.events) ok(cosmic_physics_contacts(get(),frame.stamp,events.data(),uint32_t(events.size())));
    }
    void command(uint32_t slot, uint32_t op, CosmicVector3 value, CosmicQuaternion rotation = {}) {
        CosmicPhysicsCommand input{slot,op,value,rotation};
        advance({&input,1});
    }
    CosmicRayHit cast(CosmicRay ray) const {
        CosmicRayHit hit{};
        ok(cosmic_physics_ray(get(),frame.stamp,&ray,&hit));
        return hit;
    }
    CosmicShapeHit query(const CosmicShapeQuery& q) const {
        CosmicShapeHit hit{};
        ok(cosmic_physics_query_shapes(get(),frame.stamp,&q,1,&hit,1));
        return hit;
    }
    uint32_t queryAll(const CosmicShapeQuery& q, std::span<CosmicShapeHit> hits = {}) const {
        uint32_t count=UINT32_MAX;
        ok(cosmic_physics_query_all(get(),frame.stamp,&q,hits.data(),uint32_t(hits.size()),&count));
        return count;
    }
    std::span<const CosmicContact> contacts() const { return {events.data(),frame.events}; }
};

// Digest only value bytes with no padding. Never fold in run IDs,
// allocation counters or the input order.
inline uint64_t mix(uint64_t hash, const void* data, size_t count) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    while (count--) hash = (hash ^ *bytes++) * 1099511628211ull;
    return hash;
}

inline std::vector<CosmicBody> field(unsigned count, bool stacks, bool active) {
    std::vector<CosmicBody> bodies;
    bodies.reserve(size_t(count)+1);
    auto floor = box(UINT64_MAX,{0,0,-1},{2048,2048,1});
    bodies.push_back(floor);
    for (unsigned i=0; i<count; ++i) {
        const auto lane = stacks ? i/4 : i;
        float z = stacks ? 0.41f+float(i%4)*0.84f : 0.7f+float(i%5)*0.01f;
        const CosmicVector3 at{float(lane%64)*2-63,float(lane/64)*2-63,z};
        const auto id = (uint64_t(i)+1)*0x100000001ull;
        auto b = stacks ? box(id,at,{0.4f,0.4f,0.4f},COSMIC_DYNAMIC) : ball(id,at,0.4f);
        if (active) b.flags = COSMIC_NO_SLEEP;
        bodies.push_back(b);
    }
    return bodies;
}

} // namespace trial
