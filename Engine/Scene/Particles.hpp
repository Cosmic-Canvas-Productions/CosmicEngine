#pragma once

#include <Core/Particles.hpp>
#include <memory>

namespace cosmic::scene {

enum class ParticlePlayback : uint32_t { Playing, Paused, Stopped };

struct ParticleState {
    ParticleEmitter emitter;
    ParticlePlayback playback=ParticlePlayback::Playing;
    // A snapshot stores elapsed time, never an absolute gameplay tick.
    uint64_t age{}, origin{};

    bool operator==(const ParticleState&) const = default;
    ParticleState at(uint64_t tick,uint64_t activation=0) const noexcept {
        auto result=*this;
        if (playback==ParticlePlayback::Playing && tick>std::max(origin,activation))
            result.age+=std::min(UINT64_MAX-age,tick-std::max(origin,activation));
        result.origin=tick;
        return result;
    }
};

// Keep rows without particles small. Copies of an authored prefab and undo
// records share immutable values. An edit replaces only the changed value.
class ParticleComponent {
public:
    ParticleComponent()=default;
    explicit ParticleComponent(ParticleState state) {
        state.emitter.validate();
        if (state.playback>ParticlePlayback::Stopped || (state.playback==ParticlePlayback::Stopped && state.age))
            throw std::invalid_argument("Invalid particle playback or stopped emitter age");
        data=std::make_shared<const ParticleState>(state);
    }
    explicit operator bool() const noexcept { return bool(data); }
    const ParticleState* operator->() const { return data.get(); }
    const ParticleState& operator*() const { return *data; }
    size_t storageBytes() const noexcept { return data ? sizeof(ParticleState) : 0; }
    uint64_t capacity() const noexcept { return data ? data->emitter.capacity() : 0; }
    bool operator==(const ParticleComponent& other) const {
        return data==other.data || (data && other.data && *data==*other.data);
    }
private:
    std::shared_ptr<const ParticleState> data;
};

} // namespace cosmic::scene
