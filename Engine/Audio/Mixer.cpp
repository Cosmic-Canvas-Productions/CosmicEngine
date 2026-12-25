#include "Mixer.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace cosmic::audio {
namespace {
constexpr uint32_t maxVoices=1024;
constexpr size_t buses=3;
constexpr size_t block=128;
constexpr uint32_t stealFade=64;
using Lanes=std::array<std::array<Stereo,block>,buses>;

bool valid(Bus bus) noexcept { return size_t(bus)<buses; }
bool valid(float gain) noexcept { return gain>=0 && gain<=4; }
bool valid(Level level) noexcept { return valid(level.gain) && std::abs(level.pan)<=1; }
float clean(float value) noexcept { return std::abs(value)<1e-12f ? 0.f : value; }

struct Ramp {
    float current{},goal{};
    double step{};
    uint32_t left{};

    void set(float value,uint32_t frames=0) noexcept {
        value=clean(value);
        goal=value;
        left=current==value ? 0 : frames;
        if (!left) { current=value; step=0; }
        else step=(double(goal)-current)/left;
    }

    float next() noexcept {
        if (left) {
            --left;
            current=left ? float(goal-step*left) : goal;
        }
        return current;
    }
};

struct Voice {
    const Clip* clip{};
    SoundId sound{};
    VoiceKey id{};
    uint64_t serial{};
    uint32_t cursor{};
    Bus bus{};
    uint8_t priority{};
    bool loop{},held{},heard{},stopping{},legacy{};
    Ramp left,right;

    void level(Level value,uint32_t frames) noexcept {
        const auto [v,p]=value;
        if (clip->channels()==1) {
            left.set(v*std::sqrt(.5f*(1-p)),frames);
            right.set(v*std::sqrt(.5f*(1+p)),frames);
        } else {
            left.set(v*std::min(1.f,1-p),frames);
            right.set(v*std::min(1.f,1+p),frames);
        }
    }

    bool audible() const noexcept {
        return clip && heard && !held && (left.current!=0 || right.current!=0);
    }

    void release(uint32_t count) noexcept {
        if (!count || !audible()) {
            *this={};
            return;
        }
        id={};
        stopping=true;
        left.set(0,count);
        right.set(0,count);
    }

    template<unsigned Channels,bool Fading>
    void sum(Stereo* dst,const float* input,size_t n) noexcept {
        for (size_t i=0;i<n;++i) {
            dst[i].left+=input[Channels*i]*(Fading ? left.next() : left.current);
            dst[i].right+=input[Channels*i+Channels-1]*(Fading ? right.next() : right.current);
        }
    }

    void mix(Lanes& lanes,uint32_t frames) noexcept {
        if (!clip || held) return;
        auto* output=lanes[size_t(bus)].data();
        const auto channels=clip->channels();
        const auto length=clip->frames();
        const auto* data=clip->samples().data();
        while (frames) {
            auto n=std::min(frames,length-cursor);
            const auto changing=std::max(left.left,right.left);
            if (changing) n=std::min(n,changing);
            const auto* input=data+size_t(cursor)*channels;
            if (changing) {
                if (channels==1) sum<1,true>(output,input,n);
                else sum<2,true>(output,input,n);
            } else if (left.current!=0 || right.current!=0) {
                if (channels==1) sum<1,false>(output,input,n);
                else sum<2,false>(output,input,n);
            }
            cursor+=n;
            output+=n;
            frames-=n;
            heard=true;
            if ((stopping && !left.left && !right.left) || (cursor==length && !loop)) {
                *this={};
                return;
            }
            if (cursor==length) cursor=0;
        }
    }
};

struct Slot {
    Voice main,tail;

    bool available() const noexcept {
        return !main.audible() || !tail.clip;
    }
    void replace() noexcept {
        // At most one short release per slot. Never drop an already
        // audible release to honor an unbounded burst of new commands.
        if (main.audible()) {
            tail=main;
            tail.release(stealFade);
        }
        main={};
    }
};

constexpr uint64_t seed=14695981039346656037ull;
constexpr uint64_t mixWord(uint64_t state,uint64_t word) noexcept {
    return (state^word)*1099511628211ull;
}

constexpr uint64_t stateMagic=0x0130524558494d43ull; // CMIXER0, version 1.
constexpr uint64_t addressedMagic=0x0230524558494d43ull; // Complete voice keys.
constexpr size_t headerBytes=8+8+4+4+32+20*(buses+1);
constexpr size_t voiceBytes=4+3*8+4+4+2*20;
constexpr size_t addressedBytes=voiceBytes+2*8;
constexpr size_t checkBytes=8;

uint64_t checksum(std::span<const std::byte> bytes) noexcept {
    uint64_t hash=seed;
    for (auto v:bytes) hash=mixWord(hash,uint8_t(v));
    return hash;
}

void expect(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid or incompatible mixer snapshot");
}

struct Encoder {
    std::span<std::byte> output;
    void u32(uint32_t value) {
        expect(output.size()>=4);
        for (unsigned i=0;i<4;++i) output[i]=std::byte((value>>(8*i))&255);
        output=output.subspan(4);
    }
    void u64(uint64_t value) { u32(uint32_t(value)); u32(uint32_t(value>>32)); }
    void ramp(const Ramp& r) {
        u32(std::bit_cast<uint32_t>(r.current));
        u32(std::bit_cast<uint32_t>(r.goal));
        u64(std::bit_cast<uint64_t>(r.left ? r.step : 0.0));
        u32(r.left);
    }
};

struct Decoder {
    std::span<const std::byte> input;
    uint32_t u32() {
        expect(input.size()>=4);
        uint32_t value=0;
        for (unsigned i=0;i<4;++i) value|=uint32_t(input[i])<<(8*i);
        input=input.subspan(4);
        return value;
    }
    uint64_t u64() {
        const auto low=u32();
        return uint64_t(low)|(uint64_t(u32())<<32);
    }
    Ramp ramp() {
        Ramp r;
        r.current=std::bit_cast<float>(u32());
        r.goal=std::bit_cast<float>(u32());
        r.step=std::bit_cast<double>(u64());
        r.left=u32();
        expect(valid(r.current) && valid(r.goal) && std::abs(r.step)<=4);
        if (!r.left) expect(r.step==0 && r.current==r.goal);
        else expect(r.step!=0 && std::abs((r.goal-r.step*r.left)-r.current)<=.000001);
        return r;
    }
};
} // namespace

void BankDigest::begin(SoundId id,uint32_t channels,uint32_t frames) noexcept {
    value=mixWord(mixWord(mixWord(value,id),channels),frames);
}

void BankDigest::append(std::span<const float> samples) noexcept {
    for (auto sample:samples) value=mixWord(value,std::bit_cast<uint32_t>(sample));
}

Bank::Bank(std::vector<Sound> sounds,uint64_t limit):entries(std::move(sounds)) {
    BankDigest digest;
    if (entries.size()>65535) throw std::length_error("Too many sounds");
    std::ranges::sort(entries,{},&Sound::id);
    SoundId previous=0;
    for (const auto& entry:entries) {
        if (previous==entry.id || !entry.clip.frames())
            throw std::invalid_argument("Expected unique nonzero sound IDs and nonempty clips");
        if (entry.clip.bytes()>limit-storage) throw std::length_error("Audio bank exceeds its decoded limit");
        storage+=entry.clip.bytes();
        digest.begin(entry.id,entry.clip.channels(),entry.clip.frames());
        digest.append(entry.clip.samples());
        previous=entry.id;
    }
    identity=digest.value;
}

const Clip* Bank::find(SoundId id) const noexcept {
    const auto at=std::ranges::lower_bound(entries,id,{},&Sound::id);
    return at==entries.end() || at->id!=id ? nullptr : &at->clip;
}

struct Mixer::State {
    std::vector<Slot> slots;
    std::array<Ramp,buses> gains{};
    Ramp master;
    Activity totals{};

    explicit State(uint32_t voices):slots(voices) { reset(); }
    void reset() noexcept {
        totals={};
        master.set(1);
        for (auto& ramp:gains) ramp.set(1);
    }

    Voice* find(VoiceKey id) noexcept {
        if (!id) return nullptr;
        Voice* legacy=nullptr;
        for (auto& slot:slots) {
            if (slot.main.id==id) return &slot.main;
            if (slot.main.legacy && id.script && !id.channel && slot.main.id==VoiceKey(id.owner)) legacy=&slot.main;
        }
        // A pre-channel checkpoint has no attachment identifier. The first
        // attachment to control its old default voice adopts that voice.
        return legacy;
    }

    bool addressed() const noexcept {
        return std::ranges::any_of(slots,[](const Slot& s) { return s.main.id.script || s.main.id.channel; });
    }

    void mix(std::span<Stereo> part,Meter& result) noexcept {
        Lanes lanes{};
        for (auto& slot:slots) {
            slot.main.mix(lanes,uint32_t(part.size()));
            slot.tail.mix(lanes,uint32_t(part.size()));
        }
        for (size_t i=0;i<part.size();++i) {
            float l=0,r=0;
            for (size_t bus=0;bus<buses;++bus) {
                const auto gain=gains[bus].next();
                l+=lanes[bus][i].left*gain;
                r+=lanes[bus][i].right*gain;
            }
            const auto volume=master.next();
            l*=volume;
            r*=volume;
            const auto peak=std::max(std::abs(l),std::abs(r));
            result.peak=std::max(result.peak,peak);
            result.clipped+=peak>1;
            part[i]={std::clamp(l,-1.f,1.f),std::clamp(r,-1.f,1.f)};
        }
    }
};

Mixer::Mixer(std::shared_ptr<const Bank> bank,uint32_t voices):source(std::move(bank)) {
    if (!source || !voices || voices>maxVoices) throw std::invalid_argument("Expected an audio bank and 1 to 1024 voices");
    state=std::make_unique<State>(voices);
}

Mixer::~Mixer()=default;

StartResult Mixer::play(const Play& request) noexcept {
    auto& storage=*state;
    const auto* clip=source->find(request.sound);
    if (!clip) return StartResult::Missing;
    if (!request.voice.valid() || !valid(request.bus) || !valid(request.level) || request.firstFrame>=clip->frames() ||
        (!request.voice && request.loop)) return StartResult::Invalid;

    Slot* idle=nullptr;
    Slot* victim=nullptr;
    Slot* same=nullptr;
    for (auto& slot:storage.slots) {
        auto& current=slot.main;
        if (request.voice && current.id==request.voice) {
            same=&slot;
            break;
        }
        if (current.legacy && request.voice.script && !request.voice.channel && current.id==VoiceKey(request.voice.owner))
            same=&slot;
        if (!current.clip) {
            if (!idle) idle=&slot;
        } else if (!idle && slot.available() && (current.stopping || current.priority<=request.priority)) {
            if (!victim || (current.stopping!=victim->main.stopping ? current.stopping :
                current.priority!=victim->main.priority ? current.priority<victim->main.priority :
                current.serial<victim->main.serial)) victim=&slot;
        }
        if (idle && !request.voice) break;
    }
    Slot* target=same ? same : idle ? idle : victim;
    if (!target || !target->available()) {
        ++storage.totals.refused;
        return StartResult::Full;
    }
    const auto result=same ? StartResult::Restarted : idle ? StartResult::Started : StartResult::Stolen;
    target->replace();
    auto& next=target->main;
    next.clip=clip;
    next.sound=request.sound;
    next.id=request.voice;
    next.serial=++storage.totals.started;
    next.bus=request.bus;
    next.cursor=request.firstFrame;
    next.priority=request.priority;
    next.loop=request.loop;
    next.level(request.level,request.fadeFrames);
    storage.totals.restarts+=result==StartResult::Restarted;
    storage.totals.stolen+=result==StartResult::Stolen;
    return result;
}

bool Mixer::adjust(VoiceKey id,Level level,uint32_t frames) noexcept {
    if (!valid(level)) return false;
    auto* voice=state->find(id);
    if (!voice) return false;
    voice->id=id;
    voice->legacy=false;
    voice->level(level,frames);
    return true;
}

bool Mixer::pause(VoiceKey id,bool held) noexcept {
    auto* voice=state->find(id);
    if (!voice) return false;
    voice->id=id;
    voice->legacy=false;
    voice->held=held;
    return true;
}

bool Mixer::stop(VoiceKey id,uint32_t fadeFrames) noexcept {
    auto* voice=state->find(id);
    if (!voice) return false;
    voice->release(fadeFrames);
    return true;
}

bool Mixer::position(VoiceKey id,Position& output) const noexcept {
    const auto* voice=state->find(id);
    if (!voice) return false;
    output={voice->sound,voice->cursor,voice->held,voice->loop};
    return true;
}

bool Mixer::volume(Bus bus,float value,uint32_t frames) noexcept {
    if (!valid(bus) || !valid(value)) return false;
    state->gains[size_t(bus)].set(value,frames);
    return true;
}

bool Mixer::volume(float value,uint32_t frames) noexcept {
    if (!valid(value)) return false;
    state->master.set(value,frames);
    return true;
}

void Mixer::silence() noexcept {
    for (auto& slot:state->slots) slot={};
}

void Mixer::reset() noexcept {
    silence();
    state->reset();
}

void Mixer::retire(std::span<uint64_t> owners,uint32_t fadeFrames) noexcept {
    if (owners.empty()) return;
    std::ranges::sort(owners);
    for (auto& slot:state->slots) {
        auto& current=slot.main;
        if (current.id.owner && std::ranges::binary_search(owners,current.id.owner)) current.release(fadeFrames);
    }
}

bool Mixer::enterLevel(const Mixer& previous,uint32_t fadeFrames) noexcept {
    if (&previous==this || previous.source!=source || previous.capacity()!=capacity()) return false;
    state->gains=previous.state->gains;
    state->master=previous.state->master;
    state->totals=previous.state->totals;
    std::ranges::copy(previous.state->slots,state->slots.begin());
    for (auto& slot:state->slots) {
        auto& current=slot.main;
        if (current.id.owner && (current.legacy || current.id.script || current.bus!=Bus::Music)) current.release(fadeFrames);
    }
    return true;
}

Meter Mixer::render(std::span<Stereo> output) noexcept {
    Meter result{};
    result.frames=output.size();
    while (!output.empty()) {
        const auto size=std::min(output.size(),block);
        state->mix(output.first(size),result);
        output=output.subspan(size);
    }
    return result;
}

Activity Mixer::activity() const noexcept {
    auto result=state->totals;
    for (const auto& slot:state->slots) {
        result.active+=slot.main.clip && !slot.main.stopping;
        result.releasing+=slot.main.stopping;
        result.releasing+=slot.tail.clip!=nullptr;
    }
    return result;
}

uint32_t Mixer::capacity() const noexcept { return uint32_t(state->slots.size()); }

size_t Mixer::snapshotBytes() const noexcept {
    const auto a=activity();
    const auto width=state->addressed() ? addressedBytes : voiceBytes;
    return headerBytes+width*(a.active+a.releasing)+checkBytes;
}

void Mixer::capture(std::span<std::byte> output) const {
    // All values are explicit little-endian fields. Never persist pointers,
    // C++ bool layouts, structure padding, queued PCM or device diagnostics.
    expect(output.size()==snapshotBytes());
    Encoder save{output};
    const bool keyed=state->addressed();
    const auto width=keyed ? addressedBytes : voiceBytes;
    save.u64(keyed ? addressedMagic : stateMagic);
    save.u64(source->fingerprint());
    save.u32(capacity());
    save.u32(uint32_t((output.size()-headerBytes-checkBytes)/width));
    const auto& a=state->totals;
    save.u64(a.started);
    save.u64(a.restarts);
    save.u64(a.stolen);
    save.u64(a.refused);
    save.ramp(state->master);
    for (const auto& gain:state->gains) save.ramp(gain);
    for (uint32_t i=0;i<capacity()*2;++i) {
        const auto& slot=state->slots[i/2];
        const auto& v=i%2 ? slot.tail : slot.main;
        if (!v.clip) continue;
        save.u32(i);
        save.u64(v.sound);
        save.u64(v.id.owner);
        if (keyed) {
            save.u64(v.id.script);
            save.u64(v.id.channel);
        }
        save.u64(v.serial);
        save.u32(v.cursor);
        save.u32(uint32_t(v.bus)|(uint32_t(v.loop)<<2)|(uint32_t(v.held)<<3)|
                 (uint32_t(v.heard)<<4)|(uint32_t(v.stopping)<<5)|(uint32_t(v.priority)<<8));
        save.ramp(v.left);
        save.ramp(v.right);
    }
    expect(save.output.size()==checkBytes);
    save.u64(checksum(output.first(output.size()-checkBytes)));
}

void Mixer::restore(std::span<const std::byte> input,bool adoptLegacyOwners) {
    expect(input.size()>=headerBytes+checkBytes && input.size()<=headerBytes+addressedBytes*2*capacity()+checkBytes);
    Decoder saved{input.first(input.size()-checkBytes)};
    expect(checksum(saved.input)==Decoder{input.last(checkBytes)}.u64());
    const auto magic=saved.u64();
    const bool keyed=magic==addressedMagic;
    const auto width=keyed ? addressedBytes : voiceBytes;
    expect((keyed || magic==stateMagic) && saved.u64()==source->fingerprint() && saved.u32()==capacity());
    const uint32_t count=saved.u32();
    expect(count<=capacity()*2 && input.size()==headerBytes+checkBytes+count*width);

    auto next=std::make_unique<State>(capacity());
    auto& a=next->totals;
    a.started=saved.u64();
    a.restarts=saved.u64();
    a.stolen=saved.u64();
    a.refused=saved.u64();
    expect(a.started>=count && a.restarts<=a.started && a.stolen<=a.started-a.restarts);
    next->master=saved.ramp();
    for (auto& gain:next->gains) gain=saved.ramp();
    std::vector<VoiceKey> ids;
    std::vector<uint64_t> serials;
    ids.reserve(count);
    serials.reserve(count);
    uint32_t first=0;
    for (uint32_t row=0;row<count;++row) {
        const auto i=saved.u32();
        expect(i>=first && i<capacity()*2);
        first=i+1;
        auto& slot=next->slots[i/2];
        auto& v=i%2 ? slot.tail : slot.main;
        v.sound=saved.u64();
        v.clip=source->find(v.sound);
        v.id.owner=saved.u64();
        if (keyed) {
            v.id.script=saved.u64();
            v.id.channel=saved.u64();
        }
        expect(v.id.valid());
        v.legacy=adoptLegacyOwners && v.id.owner && !v.id.script;
        v.serial=saved.u64();
        v.cursor=saved.u32();
        const auto flags=saved.u32();
        v.bus=Bus(flags&3);
        v.loop=(flags&4)!=0;
        v.held=(flags&8)!=0;
        v.heard=(flags&16)!=0;
        v.stopping=(flags&32)!=0;
        v.priority=uint8_t(flags>>8);
        expect(!(flags&~0xff3fu) && valid(v.bus) && v.clip && v.cursor<v.clip->frames() &&
               v.serial && v.serial<=a.started && (!(i%2) || v.stopping));
        v.left=saved.ramp();
        v.right=saved.ramp();
        if (v.stopping) {
            expect(!v.held && v.heard && !v.id && v.left.goal==0 && v.right.goal==0 &&
                   (v.left.left || v.right.left));
            if (i%2) expect(std::max(v.left.left,v.right.left)<=stealFade);
        } else expect(!v.loop || v.id!=0);
        if (v.id) ids.push_back(v.id);
        serials.push_back(v.serial);
    }
    auto unique=[](auto& values) {
        std::ranges::sort(values);
        expect(std::ranges::adjacent_find(values)==values.end());
    };
    unique(ids);
    unique(serials);
    expect(saved.input.empty() && next->addressed()==keyed);
    state.swap(next);
}

} // namespace cosmic::audio
