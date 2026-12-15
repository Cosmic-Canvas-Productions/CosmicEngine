#include "Output.hpp"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_init.h>

#include <algorithm>
#include <stdexcept>

namespace cosmic::audio {
namespace {

void require(bool ok,const char* operation) {
    if (!ok) throw std::runtime_error(std::string(operation)+" failed. "+SDL_GetError());
}

// Balance only this object's audio reference. A host may own video,
// gamepads and other playback devices on the same SDL instance.
struct Subsystem {
    Subsystem() { require(SDL_InitSubSystem(SDL_INIT_AUDIO),"Audio initialization"); }
    ~Subsystem() { SDL_QuitSubSystem(SDL_INIT_AUDIO); }
    Subsystem(const Subsystem&)=delete;
    Subsystem& operator=(const Subsystem&)=delete;
};

struct Close {
    void operator()(SDL_AudioStream* stream) const noexcept {
        SDL_DestroyAudioStream(stream);
    }
};
} // namespace

struct Output::Impl {
    Transport queue;
    Subsystem audio;
    DeviceInfo info;
    std::array<Stereo,1024> pcm{};
    std::atomic_uint64_t callbacks{},failures{};
    bool paused=true;
    // Destruction closes the simplified device and detaches its callback
    // before any storage used by that callback can disappear.
    std::unique_ptr<SDL_AudioStream,Close> stream;

    static void SDLCALL fill(void* context,SDL_AudioStream* output,int additional,int) noexcept {
        if (additional<=0) return;
        auto& self=*static_cast<Impl*>(context);
        self.callbacks.fetch_add(1,std::memory_order_relaxed);
        auto remaining=(size_t(additional)+sizeof(Stereo)-1)/sizeof(Stereo);
        if (remaining>rate*2) {
            self.failures.fetch_add(1,std::memory_order_relaxed);
            return;
        }
        while (remaining) {
            const size_t count=std::min(self.pcm.size(),remaining);
            self.queue.pull(std::span(self.pcm).first(count));
            if (!SDL_PutAudioStreamData(output,self.pcm.data(),int(count*sizeof(Stereo)))) {
                self.failures.fetch_add(1,std::memory_order_relaxed);
                return;
            }
            remaining-=count;
        }
    }

    explicit Impl(TransportLimits limits):queue(limits) {
        const SDL_AudioSpec desired{SDL_AUDIO_F32,2,int(rate)};
        stream.reset(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&desired,&fill,this));
        require(bool(stream),"Open audio stream");
        SDL_AudioSpec actual{};
        int interval=0;
        require(SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream.get()),&actual,&interval),
                "Read audio device format");
        if (actual.freq<=0 || actual.channels<=0 || interval<=0)
            throw std::runtime_error("Invalid playback format");
        const auto* driver=SDL_GetCurrentAudioDriver();
        info={driver ? driver : "",uint32_t(actual.freq),uint32_t(actual.channels),uint32_t(interval)};
    }
};

Output::Output(TransportLimits limits):owner(std::make_unique<Impl>(limits)) {}
Output::~Output()=default;

void Output::resume() {
    if (!owner->paused) return;
    require(SDL_ResumeAudioStreamDevice(owner->stream.get()),"Resume audio");
    owner->paused=false;
}

void Output::pause() {
    if (owner->paused) return;
    require(SDL_PauseAudioStreamDevice(owner->stream.get()),"Pause audio");
    owner->paused=true;
}

void Output::reset() {
    pause();
    auto* stream=owner->stream.get();
    // Take the callback lock only on this explicit host operation. The
    // device is paused when the writer discards the old session.
    require(SDL_LockAudioStream(stream),"Acquire audio stream");
    owner->queue.discard();
    const bool cleared=SDL_ClearAudioStream(stream);
    require(SDL_UnlockAudioStream(stream),"Release audio stream");
    require(cleared,"Clear audio stream");
}

bool Output::paused() const noexcept { return owner->paused; }
bool Output::submit(std::span<const Stereo> data) noexcept { return owner->queue.push(data); }
uint32_t Output::writable() const noexcept { return owner->queue.writable(); }
const DeviceInfo& Output::opened() const noexcept { return owner->info; }

DeviceStatus Output::status() const noexcept {
    return {owner->queue.delivery(),owner->callbacks.load(std::memory_order_relaxed),
            owner->failures.load(std::memory_order_relaxed)};
}

} // namespace cosmic::audio
