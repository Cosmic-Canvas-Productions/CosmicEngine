#pragma once

#include "Runtime.h"

/* Standalone C17 audio bridge. Every handle has one owner thread.
   Finish the bank before borrowing its samples or starting a mix.
   The mixer keeps its own reference to the immutable bank. */
enum {
    COSMIC_SOUND_API=1, COSMIC_SOUND_OK=0, COSMIC_SOUND_INVALID=1, COSMIC_SOUND_LIMIT=2,
    COSMIC_SOUND_MEMORY=3, COSMIC_SOUND_DEVICE=4, COSMIC_SOUND_INTERNAL=5,
    COSMIC_SOUND_FRAMES=400, COSMIC_SOUND_COMMANDS=1024
};

typedef struct CosmicSoundBank CosmicSoundBank;
typedef struct CosmicWaveDecoder CosmicWaveDecoder;
typedef struct CosmicSoundMix CosmicSoundMix;
typedef struct CosmicSoundOutput CosmicSoundOutput;

typedef struct CosmicSoundInfo {
    uint64_t id;
    const float* samples;
    uint32_t frames, channels;
} CosmicSoundInfo;

enum {
    COSMIC_SOUND_PLAY=1, COSMIC_SOUND_ADJUST=2, COSMIC_SOUND_PAUSE=3,
    COSMIC_SOUND_RESUME=4, COSMIC_SOUND_STOP=5, COSMIC_SOUND_BUS=6,
    COSMIC_SOUND_MASTER=7, COSMIC_SOUND_LOOP=4
};

typedef struct CosmicSoundCommand {
    uint64_t id, voice;
    /* Play flags encode bus 0..2 in bits 0..1, loop in bit 2 and
       priority in bits 8..15. Bus changes use only bits 0..1. */
    uint32_t op, flags;
    float gain, pan;
    uint32_t fade, first;
} CosmicSoundCommand;

/* A managed voice is identified by the full object, script and channel
   tuple. Both IDs are nonzero for local channels, zero for game channels.
   A zero tuple identifies an anonymous one-shot. */
typedef struct CosmicVoiceCommand {
    CosmicSoundCommand action;
    uint64_t script, channel;
} CosmicVoiceCommand;

typedef struct CosmicSoundPosition {
    uint64_t sound; /* zero means absent */
    uint32_t frame, flags; /* bit 0 paused, bit 1 loop */
} CosmicSoundPosition;

typedef struct CosmicSoundMeter {
    uint64_t started, restarted, stolen, refused, blockHash;
    uint32_t active, releasing, ignored, clipped;
    float peak;
    uint32_t submitted;
} CosmicSoundMeter;

typedef struct CosmicSoundDelivery {
    uint64_t accepted, rejected, played, skipped, missing, underruns, callbacks, failures;
    uint32_t queued, reserved;
} CosmicSoundDelivery;

#ifdef __cplusplus
extern "C" {
#endif

COSMIC_API uint32_t cosmic_sound_version(void);
COSMIC_API const char* cosmic_sound_error(void);

COSMIC_API int32_t cosmic_sound_create(uint64_t limit,CosmicSoundBank** bank);
/* A WAVE decoder borrows its immutable source through wave_close. Read
   sequential 48 kHz interleaved frames. For a bank digest start with
   cosmic_sound_digest(), then pass the same accumulator through every
   block of each sound in ascending ID order. */
COSMIC_API uint64_t cosmic_sound_digest(void);
COSMIC_API int32_t cosmic_sound_wave_open(uint64_t id,const uint8_t* file,uint64_t bytes,
    CosmicWaveDecoder** decoder,uint32_t* frames,uint32_t* channels);
COSMIC_API int32_t cosmic_sound_wave_read(CosmicWaveDecoder*,float* samples,uint32_t frames,uint64_t* digest);
COSMIC_API void cosmic_sound_wave_close(CosmicWaveDecoder*);

/* Attach one read-only OS file handle before appending any sounds.
   The verification view expires at finish or release. Offsets in mapped
   rows refer to aligned PCM in this exact file, in ascending order. */
COSMIC_API int32_t cosmic_sound_map(CosmicSoundBank*,intptr_t file,uint64_t bytes,const uint8_t** verification);
COSMIC_API int32_t cosmic_sound_mapped(CosmicSoundBank*,uint64_t id,uint64_t offset,uint32_t frames,uint32_t channels);
/* Append in ascending ID order. PCM consists of complete 48 kHz float frames. */
COSMIC_API int32_t cosmic_sound_wave(CosmicSoundBank*,uint64_t id,const uint8_t* file,uint32_t bytes);
COSMIC_API int32_t cosmic_sound_pcm(CosmicSoundBank*,uint64_t id,const float* samples,uint32_t frames,uint32_t channels);
/* Direct file input. Fill the returned span with complete PCM samples,
   then commit once. The pointer expires on commit or bank release. */
COSMIC_API int32_t cosmic_sound_buffer(CosmicSoundBank*,uint64_t id,uint32_t frames,uint32_t channels,float** samples);
COSMIC_API int32_t cosmic_sound_commit(CosmicSoundBank*);
COSMIC_API int32_t cosmic_sound_finish(CosmicSoundBank*,uint64_t* identity);
/* Samples are borrowed until the caller closes this bank handle. */
COSMIC_API int32_t cosmic_sound_info(const CosmicSoundBank*,uint32_t index,CosmicSoundInfo*);
COSMIC_API void cosmic_sound_release(CosmicSoundBank*);

COSMIC_API int32_t cosmic_sound_open(const CosmicSoundBank*,uint32_t voices,CosmicSoundMix**);
COSMIC_API void cosmic_sound_close(CosmicSoundMix*);
COSMIC_API int32_t cosmic_sound_enter(CosmicSoundMix* destination,const CosmicSoundMix* previous);
/* Validate the entire batch before changing playback. Commit zero frames
   for startup or exactly 400 frames for one simulation step at 120 Hz.
   A NULL output still mixes. Inspect submitted and delivery for drops. */
COSMIC_API int32_t cosmic_sound_step(CosmicSoundMix*,const CosmicSoundCommand*,uint32_t count,
                                    uint32_t frames,CosmicSoundOutput*,CosmicSoundMeter*);
/* Retire local commands after applying this batch, before the next
   sample. The caller owns a mutable scratch array of object IDs. */
COSMIC_API int32_t cosmic_sound_step_v2(CosmicSoundMix*,const CosmicVoiceCommand*,uint32_t count,
                                        uint32_t frames,CosmicSoundOutput*,CosmicSoundMeter*,
                                        uint64_t* retired,uint32_t retiredCount);
COSMIC_API int32_t cosmic_sound_position(const CosmicSoundMix*,uint64_t owner,uint64_t script,
                                         uint64_t channel,CosmicSoundPosition*);
COSMIC_API int32_t cosmic_sound_read(const CosmicSoundMix*,float* samples,uint32_t frames);
COSMIC_API uint32_t cosmic_sound_size(const CosmicSoundMix*);
COSMIC_API int32_t cosmic_sound_capture(const CosmicSoundMix*,uint8_t* destination,uint32_t bytes);
COSMIC_API int32_t cosmic_sound_restore(CosmicSoundMix*,const uint8_t* source,uint32_t bytes);
/* Adopt legacy per-object voices on first use and retire at level exit. */
COSMIC_API int32_t cosmic_sound_restore_v2(CosmicSoundMix*,const uint8_t* source,uint32_t bytes);

/* The headless tools expose the same functions, but never start a device.
   The application thread must stop the output before releasing SDL. */
COSMIC_API int32_t cosmic_sound_device(CosmicSoundOutput**);
/* The driver name is borrowed for the device lifetime. */
COSMIC_API int32_t cosmic_sound_format(const CosmicSoundOutput*,const char** driver,
                                       uint32_t* rate,uint32_t* channels,uint32_t* frames);
COSMIC_API int32_t cosmic_sound_running(CosmicSoundOutput*,uint32_t run);
COSMIC_API int32_t cosmic_sound_reset(CosmicSoundOutput*);
COSMIC_API int32_t cosmic_sound_delivery(const CosmicSoundOutput*,CosmicSoundDelivery*);
COSMIC_API void cosmic_sound_shutdown(CosmicSoundOutput*);

#ifdef __cplusplus
}
#endif
