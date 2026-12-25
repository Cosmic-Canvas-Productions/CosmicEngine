#pragma once

#include "Clip.hpp"

#include <array>
#include <compare>
#include <memory>

namespace cosmic::audio {

using SoundId=uint64_t;
using VoiceId=uint64_t;

// Object and script IDs are full-width, so no hashing or bit packing can
// preserve every address. Script-scoped channels live for the current
// level. A game explicitly owns channels with owner==script==0. A single
// VoiceId retains the native SDK's legacy bus-dependent travel behavior.
struct VoiceKey {
    VoiceId owner{};
    uint64_t script{},channel{};
    constexpr VoiceKey()=default;
    constexpr VoiceKey(VoiceId id):owner(id) {}
    constexpr VoiceKey(VoiceId id,uint64_t attachment,uint64_t slot)
        :owner(id),script(attachment),channel(slot) {}
    static constexpr VoiceKey persistent(uint64_t channel) { return {0,0,channel}; }
    explicit constexpr operator bool() const noexcept { return owner || channel; }
    constexpr bool valid() const noexcept { return (!script || owner) && (!owner || !channel || script); }
    constexpr auto operator<=>(const VoiceKey&) const=default;
};

struct Sound {
    SoundId id;
    Clip clip;
};

// Stable digest of sorted clip IDs, geometry and decoded sample bits.
// The same operations are used during a bounded cook and when reopening.
struct BankDigest {
    uint64_t value=14695981039346656037ull;
    void begin(SoundId id,uint32_t channels,uint32_t frames) noexcept;
    void append(std::span<const float> samples) noexcept;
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
    VoiceKey voice{}; // Empty requests an anonymous one-shot.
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
    bool adjust(VoiceKey,Level,uint32_t fadeFrames=0) noexcept;
    bool pause(VoiceKey,bool held) noexcept;
    bool stop(VoiceKey,uint32_t fadeFrames=0) noexcept;
    bool position(VoiceKey,Position&) const noexcept;
    // End local sounds when pooled owners retire. The caller's scratch
    // IDs may be reordered. Anonymous one-shots and game channels survive.
    void retire(std::span<uint64_t> owners,uint32_t fadeFrames=240) noexcept;
    bool volume(Bus,float gain,uint32_t fadeFrames=0) noexcept;
    bool volume(float master,uint32_t fadeFrames=0) noexcept;
    void silence() noexcept; // Drop all voices and releases, retain bus settings.
    void reset() noexcept; // Restore the constructor state, including gain and counters.
    // Copy into a private destination before a level becomes visible.
    // Retire local voices regardless of bus. Explicit game channels,
    // legacy native music and anonymous one-shots continue.
    [[nodiscard]] bool enterLevel(const Mixer& previous,uint32_t fadeFrames=240) noexcept;

    Meter render(std::span<Stereo>) noexcept;
    Activity activity() const noexcept;
    const Bank& bank() const noexcept { return *source; }
    uint32_t capacity() const noexcept;

    // Between blocks. A failed restore leaves the previous mix intact.
    // The fingerprint is for asset compatibility, not authentication.
    size_t snapshotBytes() const noexcept;
    void capture(std::span<std::byte>) const;
    void restore(std::span<const std::byte>,bool adoptLegacyOwners=false);

private:
    struct State;
    std::shared_ptr<const Bank> source;
    std::unique_ptr<State> state;
};

} // namespace cosmic::audio
