# Mixing sound in Cosmic

`Cosmic::Audio` is a C++23 CPU library. It runs without a window, graphics driver or sound device. Add `Cosmic::AudioOutput` for live SDL playback. The simulation owns the mixer. The device reads only the resulting stereo frames. You can compare complete game recordings without speakers or a system audio clock.

## Play a clip

Link to `Cosmic::Audio` and pass a complete RIFF WAVE file as bytes. Compile the following example once. Keep the mixer and the bank alive throughout a level.

```cpp
#include <Audio/Mixer.hpp>

std::unique_ptr<cosmic::audio::Mixer> createMixer(std::span<const std::byte> file) {
    using namespace cosmic::audio;
    std::vector<Sound> sounds;
    sounds.push_back({1, Clip::wave(file)});
    auto bank=std::make_shared<const Bank>(std::move(sounds));
    auto mixer=std::make_unique<Mixer>(bank,64);
    Play cue{1,7};
    cue.level={.4f,0.f};
    cue.bus=Bus::Music;
    cue.loop=true;
    cue.fadeFrames=480;
    if (mixer->play(cue)!=StartResult::Started) return {};
    return mixer;
}
```

At 120 ticks per second each committed simulation tick produces 400 stereo frames at 48 kHz. Call `mixer->render(buffer)` once for that interval. You can split the buffer at a cue to apply a sample-accurate change. Render the mono and stereo sources together into a `std::span<cosmic::audio::Stereo>`. The meter reports the pre-clamp peak and number of output frames with at least one overloaded channel. Give dense scores enough headroom to avoid clipping.

A nonzero voice ID lets you update or stop a sound later. `adjust(7,{.3f,-.5f},240)` moves this sound toward the left over five milliseconds. `pause(7,true)` holds its cursor and gain ramps. `stop(7,960)` releases over twenty milliseconds and immediately retires ID 7. A voice with ID zero can play an anonymous one-shot. It cannot loop. A repeated ID restarts that voice. Larger priority values win, with the oldest voice chosen at equal priority. An active release gets preference as a replacement candidate. Each slot can hold one short extra tail when a voice is stolen. A burst that would forcibly truncate a pending tail can return `Full`. Inspect the result of `play` and the cumulative counters in `activity()`.

## File formats and limits

- Load mono or stereo [WAVE](https://learn.microsoft.com/en-us/windows/win32/xaudio2/resource-interchange-file-format--riff-) with a single format and data chunk. Integer PCM can be 8, 16, 24 or 32 bits. IEEE floating point uses 32 bits. Samples must be finite and have magnitude at most 8. The reader also accepts [extensible headers](https://learn.microsoft.com/en-us/windows/win32/api/mmreg/ns-mmreg-waveformatextensible) with matching container and precision widths, PCM or float subtype, and ordinary mono or left and right channel layouts. The supported source rates range from 8 to 192 kHz.
- `Clip::inspect` checks the container and predicts decoded storage. `Clip::wave` checks samples, converts to floating point and resamples on the importing thread. It uses a windowed sinc filter with integer phase tracking. `Clip::samples` accepts predecoded interleaved floats at 48 kHz. Import and sorting may allocate. Do them outside playback.
- Source and decoded sample limits each default to 256 MiB per clip. The immutable bank defaults to 256 MiB of decoded sample data in total, with at most 65,535 unique nonzero sound IDs. Metadata, the source buffer, import scratch, mixer and device storage are additional. Use `WaveInfo::bytes()` to budget before decoding. A resident stereo clip costs 384,000 bytes per second. Long-form compressed streaming is outside this API.
- The mixer reserves 1 to 1,024 voice slots. Mono sources use equal-power pan. Stereo sources keep both channels at center and attenuate the opposite channel toward each side. Gain ranges from 0 to 4, pan from -1 to 1. Music, effects, interface and master gain have independent ramps. A ramp starts with the first increment on the next sample and reaches its target on the final sample.

## Checkpoints

Between blocks, reserve `snapshotBytes()` bytes and call `capture` with that exact span. To resume, construct a mixer with matching bank content and voice capacity, then call `restore`. The snapshot keeps channel IDs, loop and pause state, sample cursors, releases, ramps, priority order and counters. It uses 144 bytes plus 76 per occupied voice or release. A failed restore leaves the previous mixer intact. Loading may allocate. Capture into an existing buffer can reuse storage. The checksum and bank fingerprint detect accidental changes. They do not authenticate files. Keep the snapshot inside the game's versioned save.

## Device output

Include `<Audio/Output.hpp>` and construct `Output` after platform startup. It starts paused. Feed it the mix with `submit` and call `resume`. Destroy the output on the application thread before platform shutdown. If device creation fails the simulation can keep mixing offline. Keep all device lifecycle calls on the owner thread.

The default queue starts with 1,600 frames of buffering, trims excessive delay above 4,800 and has 8,192 frames of storage. Hardware and SDL add their own latency. `submit` either copies the whole span or returns false. Use `status` to monitor rejections, missed frames, resets and starvation. `pause` retains buffered audio. `reset` pauses and clears both the transport and conversion stream, leaving already submitted hardware samples outside its reach. A level can restart from restored mixer state with a fresh queue.

The device uses [SDL's playback stream](https://wiki.libsdl.org/SDL3/SDL_OpenAudioDeviceStream) and [audio callback](https://wiki.libsdl.org/SDL3/SDL_AudioStreamCallback). The transport uses a single writer and a single reader. Neither calls game code or waits for the other. The allocation checks cover Cosmic's mixing and transport. SDL's mixer, device driver and operating system manage their own memory.

## Tests

In the source tree, run `ctest --test-dir out/Build/win-x64/Desktop -C Release -R "^audio[.]" --output-on-failure` with your build directory. The CPU configuration exercises decoding, mixing, checkpoints, queue recovery and two-thread handoff. A desktop build also checks a file-backed SDL device against the original stereo frames and opens and closes a virtual device during playback. These tests deliberately avoid system speakers.
