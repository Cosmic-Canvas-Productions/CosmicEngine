#include "Clip.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <numbers>
#include <optional>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace cosmic::audio {
namespace {

using Bytes=std::span<const std::byte>;

void require(bool ok,const char* why) {
    if (!ok) throw std::invalid_argument(why);
}

void checkStop(const std::stop_token& token) {
    if (token.stop_requested()) throw std::runtime_error("Cancelled audio import");
}

// Callers below validate complete headers and chunks before reading fields.
// Little-endian byte loads also work on unaligned data immediately after a pad.
uint32_t u16(const std::byte* p) {
    return uint32_t(p[0])|(uint32_t(p[1])<<8);
}

uint32_t u32(const std::byte* p) {
    return u16(p)|(u16(p+2)<<16);
}

constexpr uint32_t tag(const char (&value)[5]) {
    return uint32_t(value[0])|(uint32_t(value[1])<<8)|(uint32_t(value[2])<<16)|(uint32_t(value[3])<<24);
}

struct Source {
    WaveInfo info;
    Bytes pcm;
};

Source parse(Bytes file,ClipLimits limits) {
    if (file.size()>limits.sourceBytes) throw std::length_error("Audio source exceeds the import limit");
    require(file.size()>=12 && u32(file.data())==tag("RIFF") &&
            u32(file.data()+4)==file.size()-8 && u32(file.data()+8)==tag("WAVE"),"Expected a RIFF WAVE file");
    Bytes format,pcm;
    auto chunks=file.subspan(12);
    uint32_t count=0;
    while (!chunks.empty()) {
        require(++count<=65536 && chunks.size()>=8,"Too many or incomplete WAVE chunks");
        const auto kind=u32(chunks.data()),size=u32(chunks.data()+4);
        chunks=chunks.subspan(8);
        const uint64_t step=uint64_t(size)+(size&1u);
        require(step<=chunks.size(),"Truncated WAVE chunk");
        if (kind==tag("fmt ")) {
            require(format.empty() && size>=16,"Missing or duplicate WAVE format");
            format=chunks.first(size);
        } else if (kind==tag("data")) {
            require(pcm.empty() && size && !format.empty(),"Invalid WAVE data chunk");
            pcm=chunks.first(size);
        }
        chunks=chunks.subspan(size_t(step));
    }
    require(!format.empty() && !pcm.empty(),"Missing WAVE format or sample data");
    const auto* fmt=format.data();
    auto encoding=u16(fmt);
    const auto channels=u16(fmt+2), hz=u32(fmt+4), align=u16(fmt+12), bits=u16(fmt+14);
    require(channels==1 || channels==2,"Only mono and stereo clips are supported");
    require(hz>=8000 && hz<=192000,"Expected a sample rate between 8 and 192 kHz");
    require(bits==8 || bits==16 || bits==24 || bits==32,"Unsupported WAVE sample width");
    require(align==channels*(bits/8) && u32(fmt+8)==hz*align && pcm.size()%align==0,
            "WAVE rate, stride or data length mismatch");
    if (encoding==0xfffe) {
        require(format.size()==40 && u16(fmt+16)==22,"Invalid WAVEFORMATEXTENSIBLE header");
        const auto layout=u32(fmt+20);
        require(!layout || (channels==1 ? layout==1 || layout==4 : layout==3),"Unsupported WAVE channel mask");
        require(u16(fmt+18)==bits,"Unsupported WAVE precision");
        // KSDATAFORMAT_SUBTYPE_PCM or IEEE_FLOAT, with the complete GUID tail.
        require(u32(fmt+28)==0x00100000 && u32(fmt+32)==0xaa000080 && u32(fmt+36)==0x719b3800,
                "Invalid WAVE subtype");
        encoding=u32(fmt+24);
    } else {
        require(format.size()==16 || (format.size()==18 && u16(fmt+16)==0),"Unexpected WAVE format extension");
    }
    require(encoding==1 || (encoding==3 && bits==32),"Expected integer PCM or 32-bit floating-point WAVE");
    const auto sourceFrames=uint32_t(pcm.size()/align);
    const uint64_t frames=std::max<uint64_t>(1,(uint64_t(sourceFrames)*rate+hz/2)/hz);
    if (frames>UINT32_MAX || frames*channels*sizeof(float)>limits.decodedBytes)
        throw std::length_error("Decoded audio exceeds the clip limit");
    return {{channels,hz,sourceFrames,bits,uint32_t(frames),encoding==3},pcm};
}

bool valid(float v) noexcept { return std::abs(v)<=8.f; }

float sample(const std::byte* p,const WaveInfo& info) {
    if (info.floating) {
        const float value=std::bit_cast<float>(u32(p));
        require(valid(value),"Non-finite or excessive WAVE sample");
        return value;
    }
    switch (info.bits) {
    case 8: return float(int(p[0])-128)*(1.f/128.f);
    case 16: return float(int(u16(p)^0x8000)-0x8000)*(1.f/32768.f);
    case 24: return float(int(u16(p)|((uint32_t(p[2])^128)<<16))-0x800000)*(1.f/8388608.f);
    default: return float(std::bit_cast<int32_t>(u32(p)))*(1.f/2147483648.f);
    }
}

// Offline windowed-sinc conversion. Narrow the passband before decimation.
// Integer phase arithmetic prevents drift. Common rates use exact phase
// tables. For unusual coprime rates interpolate adjacent banks, capping
// coefficient storage independently of clip duration.
class Filter {
public:
    explicit Filter(uint32_t hz)
        : half((32*std::max(hz,rate)+rate-1)/rate), width(2*half),
          phases(std::min(1024u,rate/std::gcd(hz,rate))), taps(size_t(width)*(phases+1)) {
        if (width>256) throw std::logic_error("Audio filter exceeds the conversion window");
        const auto cutoff=.94*std::min(1.0,double(rate)/hz);
        constexpr auto pi=std::numbers::pi_v<double>;
        for (uint32_t k=0;k<=phases;++k) {
            double sum=0;
            auto* weights=taps.data()+size_t(k)*width;
            for (uint32_t i=0;i<width;++i) {
                const auto x=double(i)+1-half-double(k)/phases;
                const auto t=pi*x/half;
                const auto window=.42+.5*std::cos(t)+.08*std::cos(2*t);
                const auto v=(x==0 ? cutoff : std::sin(pi*x*cutoff)/(pi*x))*window;
                weights[i]=float(v);
                sum+=v;
            }
            for (uint32_t i=0;i<width;++i) weights[i]=float(weights[i]/sum);
        }
    }

    void convert(const Source& input,uint32_t first,std::span<float> out,const std::stop_token& token) const {
        const auto& info=input.info;
        // The circular window holds decoded source frames twice to keep
        // reads contiguous. No full-size intermediate copy is necessary.
        std::array<float,512> left{},right{};
        const auto step=info.bits/8;
        int64_t cursor=int64_t(uint64_t(first)*info.sourceRate/rate)+1-int64_t(half);
        uint32_t write=0;
        const auto frames=out.size()/info.channels;
        for (uint32_t n=0;n<frames;++n) {
            if (!(n&4095)) checkStop(token);
            const uint64_t source=(uint64_t(first)+n)*info.sourceRate;
            const auto center=int64_t(source/rate);
            const auto clock=uint32_t(source%rate)*phases;
            const auto phase=clock/rate;
            const auto mix=float(clock%rate)/float(rate);
            const auto* a=taps.data()+size_t(phase)*width;
            while (cursor<=center+half) {
                const auto index=std::clamp<int64_t>(cursor,0,info.sourceFrames-1);
                const auto* src=input.pcm.data()+size_t(index)*info.channels*step;
                left[write+width]=left[write]=sample(src,info);
                if (info.channels==2) right[write+width]=right[write]=sample(src+step,info);
                ++cursor;
                if (++write==width) write=0;
            }
            float l=0,r=0;
            for (uint32_t i=0;i<width;++i) {
                const auto w=a[i]+(a[i+width]-a[i])*mix;
                l+=w*left[write+i];
                if (info.channels==2) r+=w*right[write+i];
            }
            require(valid(l) && valid(r),"Excessive resampled WAVE amplitude");
            out[size_t(n)*info.channels]=l;
            if (info.channels==2) out[size_t(n)*2+1]=r;
        }
    }

private:
    uint32_t half,width,phases;
    std::vector<float> taps;
};

} // namespace

struct WaveDecoder::State {
    Source input;
    std::optional<Filter> filter;
    State(Bytes bytes,ClipLimits limits):input(parse(bytes,limits)) {
        if (input.info.sourceRate!=rate) filter.emplace(input.info.sourceRate);
    }
};

WaveDecoder::WaveDecoder(Bytes bytes,ClipLimits limits):state(std::make_unique<State>(bytes,limits)) {}
WaveDecoder::~WaveDecoder()=default;
WaveInfo WaveDecoder::info() const noexcept { return state->input.info; }

void WaveDecoder::read(uint32_t first,std::span<float> output,std::stop_token cancel) const {
    checkStop(cancel);
    const auto& input=state->input;
    const auto& format=input.info;
    require(first<=format.frames && output.size()%format.channels==0 &&
            output.size()/format.channels<=format.frames-first,"WAVE read exceeds the decoded clip");
    if (state->filter) state->filter->convert(input,first,output,cancel);
    else {
        const auto stride=format.bits/8;
        const auto origin=size_t(first)*format.channels;
        for (size_t i=0;i<output.size();++i) {
            if (!(i&65535)) checkStop(cancel);
            output[i]=sample(input.pcm.data()+(origin+i)*stride,format);
        }
    }
    checkStop(cancel);
}

Clip::Clip(uint32_t channels,std::vector<float>&& pcm):width(channels),data(std::move(pcm)),count(data.size()) {}

Clip Clip::mapped(uint32_t channels,std::shared_ptr<const SampleStorage> storage,size_t firstSample,size_t sampleCount) {
    require(storage && (channels==1 || channels==2) && sampleCount && sampleCount%channels==0 &&
            sampleCount/channels<=UINT32_MAX && firstSample<=storage->view().size() &&
            sampleCount<=storage->view().size()-firstSample,"Expected complete mapped mono or stereo frames");
    Clip clip(channels,{});
    clip.storage=std::move(storage);
    clip.start=firstSample;
    clip.count=sampleCount;
    require(std::ranges::all_of(clip.samples(),valid),"Non-finite or excessive mapped source sample");
    return clip;
}

Clip Clip::samples(uint32_t channels,std::vector<float> pcm) {
    require((channels==1 || channels==2) && !pcm.empty() && pcm.size()%channels==0 &&
            pcm.size()/channels<=UINT32_MAX,"Expected complete mono or stereo frames");
    require(std::ranges::all_of(pcm,valid),"Non-finite or excessive source sample");
    return Clip(channels,std::move(pcm));
}

WaveInfo Clip::inspect(Bytes bytes,ClipLimits limits) {
    return parse(bytes,limits).info;
}

Clip Clip::wave(Bytes bytes,ClipLimits limits,std::stop_token cancel) {
    checkStop(cancel);
    WaveDecoder decoder(bytes,limits);
    const auto info=decoder.info();
    std::vector<float> pcm(size_t(info.frames)*info.channels);
    decoder.read(0,pcm,cancel);
    return Clip(info.channels,std::move(pcm));
}

} // namespace cosmic::audio
