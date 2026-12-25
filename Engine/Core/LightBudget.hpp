#pragma once

#include <array>
#include <cstddef>
#include <numbers>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

namespace cosmic {

// Punctual uses radius in world metres. Other emitters use a local
// radius and the object's full linear transform, including shear.
enum class LightShape : uint8_t { Punctual, Rectangle, Sphere, Volume };
enum class LightDecay : uint8_t { Quadratic, Constant, Linear, Cubic };

// Distances are in metres, independent of the emitter's transform.
// Disabled ramps retain their endpoints for later edits and animation.
struct LightFalloff {
    float decayStart{};
    float nearStart{},nearEnd{},farStart{},farEnd{};
    bool nearEnabled{},farEnabled{};

    constexpr bool valid() const noexcept {
        const auto distance=[](float d) { return d>=0 && d<=std::numeric_limits<float>::max(); };
        return distance(decayStart) && distance(nearStart) && distance(nearEnd) &&
               distance(farStart) && distance(farEnd);
    }
    bool operator==(const LightFalloff&) const = default;
};

// Shadow RGB is the fraction of light retained under a full occlusion.
// Fog is a multiplier on this source's contribution to the world medium.
// Door angles rotate outward from the central ray, in local light space.
struct LightControls {
    static constexpr float defaultAngle=float(std::numbers::pi/9);
    std::array<float,3> shadowColor{};
    float fogIntensity=1;
    std::array<float,4> doorAngles{defaultAngle,defaultAngle,defaultAngle,defaultAngle}; // left, right, top, bottom
    bool barnDoors{},volumetric=true;
    // Unfiltered surfaces and disabled camera-facing beams remain independent.
    bool groundProjection=true, frontFacingVolumetric=true;

    constexpr bool valid() const noexcept {
        constexpr float limit=std::numeric_limits<float>::max();
        for (auto v:shadowColor) if (!(v>=0 && v<=limit)) return false;
        for (auto v:doorAngles) if (!(v>=-limit && v<=limit)) return false;
        return fogIntensity>=0 && fogIntensity<=limit;
    }
    bool operator==(const LightControls&) const = default;
};

struct LightEmission {
    LightShape shape{};
    LightDecay decay{};
    bool shadows=true, enabled=true;

    // Keep an explicitly closed cone distinct from a point source.
    bool cone{};
    LightFalloff falloff{};
    LightControls controls{};

    bool valid() const noexcept {
        return shape<=LightShape::Volume && decay<=LightDecay::Cubic && falloff.valid() && controls.valid() &&
               (!cone || shape==LightShape::Punctual);
    }
    bool operator==(const LightEmission&) const = default;
};

// Lighting distances have a finite transport range. A camera may see
// farther, without requiring the same reach for secondary rays.
struct LightingRange {
    static constexpr float minimum=.01f, maximum=1e7f;

    // A zero radius models a point. Range zero means inverse-square
    // illumination without a distance cutoff. Both are valid independently.
    static constexpr bool validSource(float range,float radius) noexcept {
        constexpr float largest=std::numeric_limits<float>::max();
        return radius>=0 && radius<=largest && range<=largest && (range==0 || range>=radius);
    }
    static constexpr bool legacySource(float range,float radius) noexcept {
        return radius>=.001f && range>=radius && range<=1e5f;
    }
    static constexpr bool valid(float distance) noexcept {
        return distance>=minimum && distance<=maximum;
    }
};

// Both the serialized scene review and the extracted draw list reserve
// every light that might be enabled without rebuilding the scene.
struct LightBudget {
    // Each cluster mask in one page stores two 32-bit words. GPU storage
    // grows with the number of pages, subject to the actual device range.
    static constexpr uint32_t perPage=64;
    static constexpr size_t pages(size_t lights) noexcept {
        return lights ? 1+(lights-1)/perPage : 1;
    }
    // The shared sky frame carries a binary32 count. Headless checks
    // enforce the representation here, device checks use the buffer size.
    static constexpr uint32_t capacity=1u<<std::numeric_limits<float>::digits;
    uint64_t active{},hidden{},reserved{},emitters{},hiddenEmitters{},firstOver{};

    uint64_t required() const { return active+hidden+reserved+emitters; }

    void observe(uint64_t id) {
        if (!firstOver && required()>capacity) firstOver=id;
    }

    void validate() const {
        if (!firstOver) return;
        throw std::invalid_argument("Local light budget exceeded at object "+std::to_string(firstOver)+
            ". Active="+std::to_string(active)+", hidden="+std::to_string(hidden)+", reserved="+
            std::to_string(reserved)+", potential mesh lights="+std::to_string(emitters)+
            " ("+std::to_string(hiddenEmitters)+" hidden). The player supports up to "+
            std::to_string(capacity)+" local lights in total");
    }
};

} // namespace cosmic
