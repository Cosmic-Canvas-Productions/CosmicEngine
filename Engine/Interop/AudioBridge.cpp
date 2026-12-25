#include "AudioBridge.h"
#include "SoundMapping.hpp"
#include <Audio/Mixer.hpp>
#ifdef COSMIC_SOUND_OUTPUT
#include <Audio/Output.hpp>
#endif

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace au=cosmic::audio;
static_assert(sizeof(CosmicSoundCommand)==40 && sizeof(CosmicSoundInfo)==24 &&
              sizeof(CosmicSoundMeter)==64 && sizeof(CosmicSoundDelivery)==72);
static_assert(au::rate==120*COSMIC_SOUND_FRAMES);
static_assert(sizeof(CosmicVoiceCommand)==56 && sizeof(CosmicSoundPosition)==16);

constexpr uint64_t mappedLimit=16ull<<30;
constexpr uint64_t waveLimit=uint64_t(UINT32_MAX)+8;

struct CosmicWaveDecoder {
    uint64_t id;
    au::WaveDecoder decoder;
    uint32_t cursor{};
    CosmicWaveDecoder(uint64_t key,std::span<const std::byte> file):id(key),decoder(file,{waveLimit,mappedLimit}) {}
};

struct CosmicSoundBank {
    std::shared_ptr<au::SoundMapping> mapping;
    uint64_t mappedEnd{},mappedBytes{};
    std::shared_ptr<const au::Bank> ready;
    std::vector<au::Sound> draft;
    std::vector<float> pending;
    uint64_t pendingId{};
    uint32_t pendingChannels{};
    uint64_t remaining{};
    bool sealed{};
};

struct CosmicSoundMix {
    CosmicSoundMix(std::shared_ptr<const au::Bank> bank,uint32_t voices):mixer(std::move(bank),voices) {}
    au::Mixer mixer;
    std::array<au::Stereo,COSMIC_SOUND_FRAMES> last{};
    bool mixed{};
};

struct CosmicSoundOutput {
#ifdef COSMIC_SOUND_OUTPUT
    au::Output device;
#endif
};

namespace {

thread_local char failure[512]{};

int32_t fail(int32_t code,const char* why) noexcept {
    std::snprintf(failure,sizeof failure,"%s",why);
    return code;
}

template<class F> int32_t guard(F&& action) noexcept {
    try {
        action();
        return COSMIC_SOUND_OK;
    } catch (const std::bad_alloc&) {
        return fail(COSMIC_SOUND_MEMORY,"Cannot allocate audio storage");
    } catch (const std::length_error& e) {
        return fail(COSMIC_SOUND_LIMIT,e.what());
    } catch (const std::invalid_argument& e) {
        return fail(COSMIC_SOUND_INVALID,e.what());
    } catch (const std::runtime_error& e) {
        return fail(COSMIC_SOUND_DEVICE,e.what());
    } catch (...) {
        return fail(COSMIC_SOUND_INTERNAL,"Unexpected audio failure");
    }
}

void require(bool ok,const char* why) {
    if (!ok) throw std::invalid_argument(why);
}

void next(const CosmicSoundBank* bank,uint64_t id) {
    require(bank && !bank->sealed && !bank->pendingId && id && (bank->draft.empty() || id>bank->draft.back().id),
            "Expected increasing sound IDs in an open bank");
    if (bank->draft.size()>=65535) throw std::length_error("Too many sounds");
}

void append(CosmicSoundBank& bank,uint64_t id,au::Clip clip) {
    const auto charge=clip.bytes();
    if (charge>bank.remaining) throw std::length_error("Decoded bank audio exceeds the configured limit");
    bank.draft.push_back({id,std::move(clip)});
    bank.remaining-=charge;
}

bool valid(const au::Bank& bank,const CosmicSoundCommand& cmd,au::VoiceKey voice) noexcept {
    const bool volume=cmd.gain>=0 && cmd.gain<=4;
    const bool panning=std::abs(cmd.pan)<=1;
    const bool bus=(cmd.flags&3u)<3;
    if (cmd.op==COSMIC_SOUND_PLAY) {
        const auto* clip=bank.find(cmd.id);
        return clip && volume && panning && bus && !(cmd.flags&~0xff07u) &&
               (voice || !(cmd.flags&COSMIC_SOUND_LOOP)) && cmd.first<clip->frames();
    }
    if (cmd.id || cmd.first) return false;
    switch (cmd.op) {
    case COSMIC_SOUND_ADJUST: return voice && !cmd.flags && volume && panning;
    case COSMIC_SOUND_PAUSE:
    case COSMIC_SOUND_RESUME: return voice && !cmd.flags && !cmd.fade && !cmd.gain && !cmd.pan;
    case COSMIC_SOUND_STOP: return voice && !cmd.flags && !cmd.gain && !cmd.pan;
    case COSMIC_SOUND_BUS: return !voice && cmd.flags<3 && volume && !cmd.pan;
    case COSMIC_SOUND_MASTER: return !voice && !cmd.flags && volume && !cmd.pan;
    default: return false;
    }
}

bool apply(au::Mixer& mixer,const CosmicSoundCommand& cmd,au::VoiceKey voice) noexcept {
    const auto bus=au::Bus(cmd.flags&3u);
    switch (cmd.op) {
    case COSMIC_SOUND_PLAY: {
        const auto result=mixer.play({cmd.id,voice,{cmd.gain,cmd.pan},bus,uint8_t(cmd.flags>>8),
            (cmd.flags&COSMIC_SOUND_LOOP)!=0,cmd.first,cmd.fade});
        return result==au::StartResult::Started || result==au::StartResult::Restarted ||
               result==au::StartResult::Stolen;
    }
    case COSMIC_SOUND_ADJUST: return mixer.adjust(voice,{cmd.gain,cmd.pan},cmd.fade);
    case COSMIC_SOUND_PAUSE: return mixer.pause(voice,true);
    case COSMIC_SOUND_RESUME: return mixer.pause(voice,false);
    case COSMIC_SOUND_STOP: return mixer.stop(voice,cmd.fade);
    case COSMIC_SOUND_BUS: return mixer.volume(bus,cmd.gain,cmd.fade);
    case COSMIC_SOUND_MASTER: return mixer.volume(cmd.gain,cmd.fade);
    default: return false;
    }
}

uint64_t blockHash(std::span<const au::Stereo> samples) noexcept {
    uint64_t value=14695981039346656037ull;
    for (auto v:samples) {
        value=(value^std::bit_cast<uint32_t>(v.left))*1099511628211ull;
        value=(value^std::bit_cast<uint32_t>(v.right))*1099511628211ull;
    }
    return value;
}

const CosmicSoundCommand& action(const CosmicSoundCommand& cmd) noexcept { return cmd; }
const CosmicSoundCommand& action(const CosmicVoiceCommand& cmd) noexcept { return cmd.action; }

au::VoiceKey address(const CosmicSoundCommand& cmd) noexcept { return cmd.voice; }
au::VoiceKey address(const CosmicVoiceCommand& cmd) noexcept {
    return {cmd.action.voice,cmd.script,cmd.channel};
}

template<class Command>
int32_t step(CosmicSoundMix* mix,const Command* commands,uint32_t count,uint32_t frames,
             CosmicSoundOutput* output,CosmicSoundMeter* meter,std::span<uint64_t> retired) {
    if (!mix || !meter || (count && !commands) || count>COSMIC_SOUND_COMMANDS ||
        (frames && frames!=COSMIC_SOUND_FRAMES) || (!frames && output))
        return fail(COSMIC_SOUND_INVALID,"Invalid audio tick");
#ifndef COSMIC_SOUND_OUTPUT
    if (output) return fail(COSMIC_SOUND_DEVICE,"This host supports offline mixing only");
#endif
    const auto batch=std::span(commands,count);
    for (const auto& cmd:batch)
        if (!address(cmd).valid() || !valid(mix->mixer.bank(),action(cmd),address(cmd)))
            return fail(COSMIC_SOUND_INVALID,"Invalid audio command or sound ID");

    uint32_t ignored=0,submitted=0;
    for (const auto& cmd:batch) ignored+=!apply(mix->mixer,action(cmd),address(cmd));
    mix->mixer.retire(retired);
    au::Meter level{};
    uint64_t digest=0;
    if (frames) {
        level=mix->mixer.render(mix->last);
        digest=blockHash(mix->last);
        mix->mixed=true;
#ifdef COSMIC_SOUND_OUTPUT
        if (output) submitted=output->device.submit(mix->last) ? frames : 0;
#endif
    }
    const auto a=mix->mixer.activity();
    *meter={a.started,a.restarts,a.stolen,a.refused,digest,a.active,a.releasing,
            ignored,uint32_t(level.clipped),level.peak,submitted};
    return COSMIC_SOUND_OK;
}

} // namespace

extern "C" {

uint32_t cosmic_sound_version(void) { return COSMIC_SOUND_API; }
const char* cosmic_sound_error(void) { return failure; }

int32_t cosmic_sound_create(uint64_t limit,CosmicSoundBank** output) {
    if (output) *output=nullptr;
    return guard([&]{
        require(output && limit && limit<=1ull<<30,"Expected a positive audio budget up to one GiB");
        auto bank=std::make_unique<CosmicSoundBank>();
        bank->remaining=limit;
        *output=bank.release();
    });
}

uint64_t cosmic_sound_digest(void) { return au::BankDigest{}.value; }

int32_t cosmic_sound_wave_open(uint64_t id,const uint8_t* file,uint64_t bytes,
                               CosmicWaveDecoder** decoder,uint32_t* frames,uint32_t* channels) {
    if (decoder) *decoder=nullptr;
    return guard([&]{
        require(id && file && bytes && bytes<=waveLimit && bytes<=SIZE_MAX && decoder && frames && channels,
                "Invalid WAVE decoder request");
        auto reader=std::make_unique<CosmicWaveDecoder>(id,std::as_bytes(std::span(file,size_t(bytes))));
        *frames=reader->decoder.info().frames;
        *channels=reader->decoder.info().channels;
        *decoder=reader.release();
    });
}

int32_t cosmic_sound_wave_read(CosmicWaveDecoder* reader,float* samples,uint32_t frames,uint64_t* digest) {
    return guard([&]{
        require(reader && samples && frames && digest,"Missing WAVE block");
        const auto info=reader->decoder.info();
        require(frames<=info.frames-reader->cursor && uint64_t(frames)*info.channels<=SIZE_MAX/sizeof(float),
                "WAVE block exceeds decoded clip");
        auto output=std::span(samples,size_t(frames)*info.channels);
        reader->decoder.read(reader->cursor,output);
        au::BankDigest nextDigest{*digest};
        if (!reader->cursor) nextDigest.begin(reader->id,info.channels,info.frames);
        nextDigest.append(output);
        reader->cursor+=frames;
        *digest=nextDigest.value;
    });
}

void cosmic_sound_wave_close(CosmicWaveDecoder* decoder) { delete decoder; }

int32_t cosmic_sound_map(CosmicSoundBank* bank,intptr_t file,uint64_t bytes,const uint8_t** verification) {
    if (verification) *verification=nullptr;
    return guard([&]{
        require(bank && !bank->mapping && !bank->sealed && !bank->pendingId && bank->draft.empty() && verification &&
                bytes<=mappedLimit+(1ull<<30)+(32ull<<20),"Invalid sound bank mapping");
        bank->mapping=std::make_shared<au::SoundMapping>(file,bytes);
        *verification=reinterpret_cast<const uint8_t*>(bank->mapping->view().data());
    });
}

int32_t cosmic_sound_mapped(CosmicSoundBank* bank,uint64_t id,uint64_t offset,uint32_t frames,uint32_t channels) {
    return guard([&]{
        next(bank,id);
        require(bank->mapping && offset>=bank->mappedEnd && offset%sizeof(float)==0 && frames &&
                (channels==1 || channels==2),"Invalid mapped sound description");
        const auto bytes=uint64_t(frames)*channels*sizeof(float);
        const auto length=bank->mapping->view().size_bytes();
        require(offset<=length && bytes<=length-offset && bytes<=mappedLimit-bank->mappedBytes,
                "Mapped audio exceeds its file or budget");
        bank->draft.push_back({id,au::Clip::mapped(channels,bank->mapping,size_t(offset/sizeof(float)),
                                                  size_t(bytes/sizeof(float)))});
        bank->mappedEnd=offset+bytes;
        bank->mappedBytes+=bytes;
    });
}

int32_t cosmic_sound_wave(CosmicSoundBank* bank,uint64_t id,const uint8_t* file,uint32_t bytes) {
    return guard([&]{
        next(bank,id);
        require(file && bytes,"Missing audio source");
        au::ClipLimits limits;
        limits.decodedBytes=bank->remaining;
        append(*bank,id,au::Clip::wave(std::as_bytes(std::span(file,bytes)),limits));
    });
}

int32_t cosmic_sound_pcm(CosmicSoundBank* bank,uint64_t id,const float* samples,uint32_t frames,uint32_t channels) {
    return guard([&]{
        next(bank,id);
        require(samples && frames && (channels==1 || channels==2),"Invalid PCM stream");
        const auto count=uint64_t(frames)*channels;
        if (count*sizeof(float)>bank->remaining) throw std::length_error("PCM stream exceeds the bank limit");
        append(*bank,id,au::Clip::samples(channels,std::vector<float>(samples,samples+count)));
    });
}

int32_t cosmic_sound_buffer(CosmicSoundBank* bank,uint64_t id,uint32_t frames,uint32_t channels,float** samples) {
    if (samples) *samples=nullptr;
    return guard([&]{
        next(bank,id);
        require(samples && frames && (channels==1 || channels==2),"Invalid PCM reservation");
        const auto count=uint64_t(frames)*channels;
        if (count*sizeof(float)>bank->remaining) throw std::length_error("PCM stream exceeds the bank limit");
        bank->pending.resize(size_t(count));
        bank->pendingId=id;
        bank->pendingChannels=channels;
        *samples=bank->pending.data();
    });
}

int32_t cosmic_sound_commit(CosmicSoundBank* bank) {
    return guard([&]{
        require(bank && bank->pendingId,"No open PCM reservation");
        const auto id=std::exchange(bank->pendingId,0);
        append(*bank,id,au::Clip::samples(bank->pendingChannels,std::move(bank->pending)));
    });
}

int32_t cosmic_sound_finish(CosmicSoundBank* bank,uint64_t* identity) {
    return guard([&]{
        require(bank && !bank->pendingId && !bank->sealed && identity && !bank->draft.empty(),"Missing or closed audio bank");
        bank->sealed=true;
        auto ready=std::make_shared<const au::Bank>(std::move(bank->draft),(1ull<<30)+bank->mappedBytes);
        if (bank->mappedBytes) bank->mapping->publish();
        bank->mapping.reset();
        bank->ready=std::move(ready);
        *identity=bank->ready->fingerprint();
    });
}

int32_t cosmic_sound_info(const CosmicSoundBank* bank,uint32_t index,CosmicSoundInfo* result) {
    return guard([&]{
        require(bank && bank->ready && result && index<bank->ready->sounds().size(),"Invalid audio clip index");
        const auto& sound=bank->ready->sounds()[index];
        *result={sound.id,sound.clip.samples().data(),sound.clip.frames(),sound.clip.channels()};
    });
}

void cosmic_sound_release(CosmicSoundBank* bank) { delete bank; }

int32_t cosmic_sound_open(const CosmicSoundBank* bank,uint32_t voices,CosmicSoundMix** result) {
    if (result) *result=nullptr;
    return guard([&]{
        require(bank && bank->ready && result,"Expected a sealed audio bank");
        *result=new CosmicSoundMix(bank->ready,voices);
    });
}

void cosmic_sound_close(CosmicSoundMix* mix) { delete mix; }

int32_t cosmic_sound_enter(CosmicSoundMix* destination,const CosmicSoundMix* previous) {
    if (!destination || !previous || !destination->mixer.enterLevel(previous->mixer))
        return fail(COSMIC_SOUND_INVALID,"Incompatible mixers for level entry");
    destination->last=previous->last;
    destination->mixed=previous->mixed;
    return COSMIC_SOUND_OK;
}

int32_t cosmic_sound_step(CosmicSoundMix* mix,const CosmicSoundCommand* commands,uint32_t count,
                          uint32_t frames,CosmicSoundOutput* output,CosmicSoundMeter* meter) {
    return step(mix,commands,count,frames,output,meter,{});
}

int32_t cosmic_sound_step_v2(CosmicSoundMix* mix,const CosmicVoiceCommand* commands,uint32_t count,
                             uint32_t frames,CosmicSoundOutput* output,CosmicSoundMeter* meter,
                             uint64_t* retired,uint32_t retiredCount) {
    if ((retiredCount && !retired) || retiredCount>262144 || count>COSMIC_SOUND_COMMANDS || (count && !commands))
        return fail(COSMIC_SOUND_INVALID,"Invalid sound owner or command list");
    for (const auto& cmd:std::span(commands,count))
        if (bool(cmd.action.voice)!=bool(cmd.script))
            return fail(COSMIC_SOUND_INVALID,"Incomplete local sound owner");
    return step(mix,commands,count,frames,output,meter,std::span(retired,retiredCount));
}

int32_t cosmic_sound_position(const CosmicSoundMix* mix,uint64_t owner,uint64_t script,
                              uint64_t channel,CosmicSoundPosition* result) {
    const au::VoiceKey key{owner,script,channel};
    if (!mix || !result || !key || !key.valid()) return fail(COSMIC_SOUND_INVALID,"Invalid sound address");
    au::Position position{};
    if (!mix->mixer.position(key,position)) { *result={}; return COSMIC_SOUND_OK; }
    *result={position.sound,position.frame,uint32_t(position.paused)|(uint32_t(position.loop)<<1)};
    return COSMIC_SOUND_OK;
}

int32_t cosmic_sound_read(const CosmicSoundMix* mix,float* samples,uint32_t frames) {
    if (!mix || !mix->mixed || !samples || frames!=COSMIC_SOUND_FRAMES)
        return fail(COSMIC_SOUND_INVALID,"Missing audio block or incorrect length");
    std::memcpy(samples,mix->last.data(),sizeof(au::Stereo)*frames);
    return COSMIC_SOUND_OK;
}

uint32_t cosmic_sound_size(const CosmicSoundMix* mix) {
    return mix ? uint32_t(mix->mixer.snapshotBytes()) : 0;
}

int32_t cosmic_sound_capture(const CosmicSoundMix* mix,uint8_t* destination,uint32_t bytes) {
    return guard([&]{
        require(mix && destination && bytes==mix->mixer.snapshotBytes(),"Incorrect audio save storage");
        mix->mixer.capture(std::as_writable_bytes(std::span(destination,bytes)));
    });
}

int32_t cosmic_sound_restore(CosmicSoundMix* mix,const uint8_t* source,uint32_t bytes) {
    return guard([&]{
        require(mix && source,"Missing audio record");
        mix->mixer.restore(std::as_bytes(std::span(source,bytes)));
        mix->mixed=false;
    });
}

int32_t cosmic_sound_restore_v2(CosmicSoundMix* mix,const uint8_t* source,uint32_t bytes) {
    return guard([&]{
        require(mix && source,"Missing audio record");
        mix->mixer.restore(std::as_bytes(std::span(source,bytes)),true);
        mix->mixed=false;
    });
}

int32_t cosmic_sound_device(CosmicSoundOutput** output) {
    if (output) *output=nullptr;
    if (!output) return fail(COSMIC_SOUND_INVALID,"Missing sound device destination");
#ifdef COSMIC_SOUND_OUTPUT
    return guard([&]{ *output=new CosmicSoundOutput; });
#else
    return fail(COSMIC_SOUND_DEVICE,"This host supports offline mixing only");
#endif
}

int32_t cosmic_sound_format(const CosmicSoundOutput* output,const char** driver,
                            uint32_t* rate,uint32_t* channels,uint32_t* frames) {
    if (!output || !driver || !rate || !channels || !frames)
        return fail(COSMIC_SOUND_INVALID,"Missing sound format destination");
#ifdef COSMIC_SOUND_OUTPUT
    const auto& info=output->device.opened();
    *driver=info.driver.c_str();
    *rate=info.rate;
    *channels=info.channels;
    *frames=info.frames;
    return COSMIC_SOUND_OK;
#else
    return fail(COSMIC_SOUND_DEVICE,"This host supports offline mixing only");
#endif
}

int32_t cosmic_sound_running(CosmicSoundOutput* output,uint32_t run) {
    if (!output || run>1) return fail(COSMIC_SOUND_INVALID,"Invalid playback request");
#ifdef COSMIC_SOUND_OUTPUT
    return guard([&]{
        if (run) output->device.resume();
        else output->device.pause();
    });
#else
    return fail(COSMIC_SOUND_DEVICE,"This host supports offline mixing only");
#endif
}

int32_t cosmic_sound_reset(CosmicSoundOutput* output) {
    if (!output) return fail(COSMIC_SOUND_INVALID,"Missing audio device");
#ifdef COSMIC_SOUND_OUTPUT
    return guard([&]{ output->device.reset(); });
#else
    return fail(COSMIC_SOUND_DEVICE,"This host supports offline mixing only");
#endif
}

int32_t cosmic_sound_delivery(const CosmicSoundOutput* output,CosmicSoundDelivery* report) {
    if (!output || !report) return fail(COSMIC_SOUND_INVALID,"Missing device statistics");
#ifdef COSMIC_SOUND_OUTPUT
    const auto status=output->device.status();
    const auto& t=status.transport;
    *report={t.accepted,t.rejected,t.played,t.skipped,t.missing,t.underruns,
            status.callbacks,status.failures,t.queued,0};
    return COSMIC_SOUND_OK;
#else
    return fail(COSMIC_SOUND_DEVICE,"This host supports offline mixing only");
#endif
}

void cosmic_sound_shutdown(CosmicSoundOutput* output) { delete output; }

} // extern "C"
