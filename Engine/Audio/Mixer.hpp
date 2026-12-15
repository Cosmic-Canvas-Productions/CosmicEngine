#pragma once

#include "Clip.hpp"

#include <array>
#include <memory>

namespace cosmic::audio {

using SoundId=uint64_t;
using VoiceId=uint64_t;

struct Sound {
    SoundId id;
    Clip clip;
};

// The sounds must outlive the voices. The mixer retains a single strong
// reference to an immutable bank. No reference counting in the frame loop.
class Bank final {
public:
    explicit Bank(std::vector<Sound> sounds,uint64_t limit=256ull<<20);
    Bank(const Bank&)=delete;
    Bank& operator=(const Bank&)=delete;
    const Clip* find(SoundId id) const noexcept;
    std::span<const Sound> sounds() const noexcept { return entries; }
    uint64_t bytes() const noexcept { return storage; }
    uint64_t fingerprint() const noexcept { return identity; }
private:
    std::vector<Sound> entries;
    uint64_t storage{};
    uint64_t identity{};
};

enum class Bus:uint8_t { Effects, Music, Interface };
enum class StartResult:uint8_t { Started, Restarted, Stolen, Full, Missing, Invalid };

struct Stereo {
    float left{},right{};
    bool operator==(const Stereo&) const=default;
};
static_assert(sizeof(Stereo)==sizeof(float)*2);

struct Level {
    float gain=1.f; // Linear, [0,4]. Mono uses equal-power pan. Stereo uses balance.
    float pan{};   // -1 left, 0 center, 1 right.
};

struct Play {
    SoundId sound{};
    VoiceId voice{}; // Nonzero identifies a controllable voice. Zero requests an anonymous one-shot.
    Level level{};
    Bus bus=Bus::Effects;
    uint8_t priority=128;
    bool loop{};
    uint32_t firstFrame{};
    uint32_t fadeFrames{};
};

struct Position {
    SoundId sound{};
    uint32_t frame{}; // Next source frame.
    bool paused{},loop{};
};

struct Meter {
    float peak{}; // Pre-clamp peak across both channels.
    uint64_t clipped{}; // Output frames with either channel out of range.
    uint64_t frames{};
};

struct Activity {
    uint32_t active{},releasing{};
    uint64_t started{},restarts{},stolen{},refused{};
};

// Single producer of PCM. Use one owner thread for commands and rendering.
// Slices may have arbitrary lengths. All storage is reserved in the constructor.
class Mixer final {
public:
    explicit Mixer(std::shared_ptr<const Bank>,uint32_t voices=64);
    ~Mixer();
    Mixer(const Mixer&)=delete;
    Mixer& operator=(const Mixer&)=delete;

    [[nodiscard]] StartResult play(const Play&) noexcept;
    bool adjust(VoiceId,Level,uint32_t fadeFrames=0) noexcept;
    bool pause(VoiceId,bool held) noexcept;
    bool stop(VoiceId,uint32_t fadeFrames=0) noexcept;
    bool position(VoiceId,Position&) const noexcept;
    bool volume(Bus,float gain,uint32_t fadeFrames=0) noexcept;
    bool volume(float master,uint32_t fadeFrames=0) noexcept;
    void silence() noexcept; // Drop all voices and releases, retain bus settings.
    void reset() noexcept; // Restore the constructor state, including gain and counters.
    // Copy into a private destination before a level becomes visible.
    // Music and anonymous one-shots continue. Retire object-local voices.
    [[nodiscard]] bool enterLevel(const Mixer& previous,uint32_t fadeFrames=240) noexcept;

    Meter render(std::span<Stereo>) noexcept;
    Activity activity() const noexcept;
    const Bank& bank() const noexcept { return *source; }
    uint32_t capacity() const noexcept;

    // Between blocks. A failed restore leaves the previous mix intact.
    // The fingerprint is for asset compatibility, not authentication.
    size_t snapshotBytes() const noexcept;
    void capture(std::span<std::byte>) const;
    void restore(std::span<const std::byte>);

private:
    struct State;
    std::shared_ptr<const Bank> source;
    std::unique_ptr<State> state;
};

} // namespace cosmic::audio
