#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace cosmic {

// GPU sprites are reconstructed from their birth index and the current
// fixed tick. No frame-rate-dependent particle state belongs to a camera.
// Tick zero emits the burst and the first regular particle, if requested.
// A duration of zero leaves the regular stream running indefinitely.
struct ParticleEmitter {
    static constexpr uint32_t hertz=120;
    static constexpr uint32_t maxParticles=262144, maxEmitters=4096;
    uint32_t seed=1, rate=60, burst{}, lifetime=120, duration{}, delay{}, warmup{};
    bool additive=true;
    glm::vec3 extent{}; // Half dimensions of the local box.
    glm::vec3 velocity{0,2,0}, acceleration{0,-2,0}; // Local metres and seconds.
    float spread=1, drag{}; // Isotropic speed jitter and linear drag coefficient.
    float radius=.04f, endRadius=.01f;
    glm::vec4 color{1800,680,80,1}, endColor{800,60,8,0}; // Linear RGB in cd/m² and opacity.
    float edge=.6f, fade=.08f, stretch{}; // Soft edge fraction, intersection distance, trail seconds.

    bool operator==(const ParticleEmitter&) const = default;
    uint64_t capacity() const noexcept {
        const auto span=duration ? std::min(duration,lifetime) : lifetime;
        return burst+(uint64_t(span)*rate+hertz-1)/hertz;
    }
    void validate() const {
        auto bounded=[](float x,float a,float b){ return x>=a && x<=b; };
        auto xyz=[](const glm::vec3& v,float limit) {
            return glm::all(glm::lessThanEqual(glm::abs(v),glm::vec3(limit)));
        };
        auto rgba=[&](const glm::vec4& v) {
            return glm::all(glm::greaterThanEqual(v,glm::vec4(0))) &&
                   xyz(glm::vec3(v),100000) && v.a<=1;
        };
        if (rate>maxParticles || !lifetime || lifetime>hertz*3600 ||
            (!rate && !burst) || (delay && warmup) || capacity()>maxParticles)
            throw std::invalid_argument("Invalid particle schedule or per-emitter capacity above 262144");
        if (!xyz(extent,1e6f) || !glm::all(glm::greaterThanEqual(extent,glm::vec3(0))) ||
            !xyz(velocity,1e5f) || !xyz(acceleration,1e5f) ||
            !bounded(spread,0,1e5f) || !bounded(drag,0,1000))
            throw std::invalid_argument("Invalid particle extent, velocity, acceleration, spread or drag");
        if (!rgba(color) || !rgba(endColor) || !bounded(radius,0,1e5f) || !bounded(endRadius,0,1e5f) ||
            !(radius+endRadius>0) || !bounded(edge,0,1) || !bounded(fade,0,1e5f) || !bounded(stretch,0,10))
            throw std::invalid_argument("Invalid particle color, radius, edge, fade or stretch");
    }

    struct Window {
        uint32_t burst{}, stream{};
        uint64_t latest{}; // Serial number, wraps modulo 2^64 on an unbounded stream.
        float burstAge{}, latestAge{}; // Seconds. Older particles are spaced by 1/rate.
        uint32_t count() const noexcept { return burst+stream; }
    };

    // Compute the occupied range in constant time per emitter. Keep integer
    // phase until converting the small, bounded ages for the shader.
    Window active(uint64_t ticks) const noexcept {
        Window result;
        if (ticks<delay) return result;
        ticks-=delay;
        if (duration && ticks>=uint64_t(duration)+lifetime) return result;
        const bool young=ticks<lifetime && ticks+warmup<lifetime;
        if (young) {
            result.burst=burst;
            result.burstAge=float(ticks+warmup)/hertz;
        }
        if (!rate) return result;
        uint64_t phase{};
        if (duration && ticks+warmup>=duration) {
            result.latest=(uint64_t(duration)*rate-1)/hertz;
            phase=(ticks+warmup)*rate-result.latest*hertz;
        } else {
            const uint64_t tail=(ticks%hertz+warmup)*rate;
            result.latest=(ticks/hertz)*rate+tail/hertz;
            phase=tail%hertz;
        }
        const uint64_t span=uint64_t(lifetime)*rate;
        if (phase<span) {
            const uint64_t alive=(span-phase+hertz-1)/hertz;
            result.stream=uint32_t(young ? std::min(result.latest+1,alive) : alive);
            result.latestAge=float(double(phase)/(double(rate)*hertz));
        }
        return result;
    }
};

// The entire effect follows its emitter. Inherited scale changes local
// kinematics, while sprite radius and depth fade are measured in world units.
struct ParticleSource {
    ParticleEmitter emitter;
    glm::mat4 world{1};
    uint64_t ticks{};
    bool visible=true;
    uint64_t objectId{}; // Optional owner identity for tools and per-view filtering.
};

struct ParticleBudget {
    uint64_t particles{}, emitters{};
    void add(const ParticleEmitter& emitter,uint64_t copies=1) {
        emitter.validate();
        reserve(emitter.capacity(),copies);
    }
    void reserve(uint64_t capacity,uint64_t copies=1) {
        if (!capacity) return;
        if (copies>ParticleEmitter::maxEmitters-emitters ||
            copies>(ParticleEmitter::maxParticles-particles)/capacity)
            throw std::length_error("Particle budget exceeded (4096 emitters or 262144 live particles including reserved copies)");
        emitters+=copies;
        particles+=copies*capacity;
    }
    void release(uint64_t capacity) {
        if (!capacity) return;
        if (!emitters || capacity>particles) throw std::logic_error("Unbalanced particle budget");
        --emitters;
        particles-=capacity;
    }
};

} // namespace cosmic
