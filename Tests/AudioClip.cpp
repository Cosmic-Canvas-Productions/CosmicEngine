#include "AudioFixture.hpp"
#include "AllocationProbe.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <numbers>
#include <string>

namespace {
using namespace audioTest;
using namespace cosmic::audio;

void formats() {
    for (bool extended:{false,true}) for (auto bits:{8u,16u,24u,32u}) {
        for (uint32_t channels:{1u,2u}) {
            Wave w(rate,channels,bits,false,extended,true);
            uint32_t top=1u<<(bits-1),bias=bits==8 ? top : 0;
            for (float v:{-1.f,-.5f,0.f,.5f,.75f})
                for (uint32_t i=0;i<channels;++i) w.push(uint32_t(int64_t(double(v)*top))+bias+i);
            auto input=w.finish();
            auto info=Clip::inspect(input);
            check(info.frames==5 && info.sourceFrames==5 && info.channels==channels && info.bits==bits &&
                  info.sourceRate==rate && !info.floating,"PCM metadata");
            auto clip=Clip::wave(input,{input.size(),info.bytes()});
            check(clip.frames()==5 && clip.channels()==channels && clip.bytes()==info.bytes(),"Clip storage");
            auto pcm=clip.samples();
            for (float v:{-1.f,-.5f,0.f,.5f,.75f}) {
                check(pcm.front()==v && (channels==1 || pcm[1]==v+1.f/float(top)),"Signed PCM decode");
                pcm=pcm.subspan(channels);
            }
            reject([&]{(void)Clip::wave(input,{input.size()-1,info.bytes()});});
            reject([&]{(void)Clip::wave(input,{input.size(),info.bytes()-1});});
        }
    }
    for (bool extended:{false,true}) {
        Wave w(rate,2,32,true,extended);
        for (auto value:{-.125f,1.25f,0.f,-.875f}) w.pushFloat(value);
        auto clip=Clip::wave(w.finish());
        check(clip.samples()[1]==1.25f && clip.samples()[3]==-.875f,"Float PCM channel order");
    }
    auto clip=Clip::samples(2,{1,2,3,4});
    check(clip.frames()==2 && clip.channels()==2 && clip.bytes()==16,"Memory clip");
    reject([]{(void)Clip::samples(0,{});});
    reject([]{(void)Clip::samples(2,{1,2,3});});
    reject([]{(void)Clip::samples(1,{std::numeric_limits<float>::quiet_NaN()});});
    std::cout<<"PCM8/16/24/32 and float32 mono/stereo, padded chunks, extensible format and limits passed\n";
}

void malformed() {
    Wave w(44100,1,16,false,true,true);
    w.push(0x7fff);
    w.push(0x8000);
    const auto input=w.finish();
    for (size_t i=0;i<input.size();++i) {
        auto truncated=w;
        truncated.file.resize(i);
        if (i>=8) truncated.put(4,uint32_t(i-8));
        reject([&]{(void)Clip::wave(truncated.file);});
    }
    // Mutate one invariant at a time, keeping the rest of the container
    // and its declared length intact.
    auto bad=[&](size_t index,uint32_t value,unsigned length=4) {
        auto other=w;
        other.put(index,value,length);
        reject([&]{(void)Clip::wave(other.file);});
    };
    bad(0,0);
    bad(4,UINT32_MAX);
    bad(8,0);
    bad(12,0);
    for (auto n:{0u,15u,16u,18u,39u,UINT32_MAX}) bad(16,n);
    bad(20,0xfffd,2);
    for (auto n:{0u,3u,65535u}) bad(22,n,2);
    bad(24,0);
    bad(28,UINT32_MAX);
    bad(32,3,2);
    bad(34,12,2);
    bad(36,21,2);
    bad(38,17,2);
    bad(40,3);
    bad(44,0);
    for (size_t n=48;n<60;++n) bad(n,std::to_integer<uint32_t>(w.file[n])^1,1);
    bad(64,UINT32_MAX);
    bad(w.body-4,0);
    bad(w.body-4,3);
    bad(w.body-4,UINT32_MAX);
    auto duplicate=w;
    duplicate.tag("data"); duplicate.word(2); duplicate.word(0,2);
    duplicate.put(4,uint32_t(duplicate.file.size()-8));
    reject([&]{(void)Clip::wave(duplicate.file);});
    for (auto hz:{7999u,192001u}) {
        Wave rateTest(hz,1,16);
        rateTest.push(0);
        reject([&]{(void)Clip::wave(rateTest.finish());});
    }
    for (auto raw:{0x7f800000u,0xff800000u,0x7fc00000u,0xff7fffffu,0x41100000u}) {
        Wave invalid(192000,1,32,true);
        for (int i=0;i<900;++i) invalid.push(i==899 ? raw : 0);
        reject([&]{(void)Clip::wave(invalid.finish());});
    }
    auto many=w;
    for (unsigned i=0;i<65536;++i) { many.tag("LIST"); many.word(0); }
    many.put(4,uint32_t(many.file.size()-8));
    reject([&]{(void)Clip::inspect(many.file);});
    std::stop_source stop;
    stop.request_stop();
    bool cancelled=false;
    try { (void)Clip::wave(input,{},stop.get_token()); }
    catch (const std::runtime_error&) { cancelled=true; }
    check(cancelled,"Stopped decode was accepted");
    auto full=Clip::wave(input);
    check(full.frames()==2,"A rejected import affected subsequent loading");
    std::cout<<"Rejected every prefix, damaged fields, duplicate data, invalid float tails, excess chunks and cancellation\n";
}

double convert(uint32_t hz,uint32_t tone,bool quiet=false) {
    constexpr double rad=2*std::numbers::pi_v<double>;
    Wave w(hz,2,32,true);
    for (uint32_t i=0;i<hz/4;++i) {
        w.pushFloat(float(.75*std::sin(double(i)*tone*rad/hz)));
        w.pushFloat(.25f);
    }
    auto input=w.finish();
    const auto info=Clip::inspect(input);
    check(info.frames==uint32_t((uint64_t(hz/4)*rate+hz/2)/hz) && info.sourceRate==hz &&
          info.sourceFrames==hz/4 && info.floating,"Sample count drift");
    auto result=Clip::wave(input);
    auto frames=result.samples();
    WaveDecoder decoder(input);
    std::vector<float> pieces(frames.size());
    for (uint32_t start=0;start<info.frames;) {
        const auto count=std::min(info.frames-start,137u);
        decoder.read(start,std::span(pieces).subspan(2*start,2*count));
        start+=count;
    }
    check(std::ranges::equal(pieces,frames),"A conversion block boundary changed PCM");
    reject([&]{decoder.read(info.frames,std::span(pieces).first(2));});
    reject([&]{decoder.read(0,std::span(pieces).first(3));});
    std::vector<float> errors;
    errors.reserve(info.frames);
    for (uint32_t i=0;i<info.frames;++i) {
        check(std::abs(frames[i*2+1]-.25f)<2e-6f,"Right channel or DC normalization");
        if (i<256 || i+256>=info.frames) continue;
        double target=quiet ? 0 : .75*std::sin(double(i)*tone*rad/rate);
        errors.push_back(float(frames[i*2]-target));
    }
    auto value=rms(errors);
    check(value<.00015,"Pass-band error or folded high-frequency signal");
    return value;
}

void rates() {
    double worst=0,stop=0;
    for (uint32_t hz:{8000u,11025u,16000u,22050u,24000u,32000u,44100u,44101u,47999u,
                       48000u,48001u,88200u,96000u,176400u,192000u}) {
        worst=std::max(worst,convert(hz,997));
        if (hz>=88200) stop=std::max(stop,convert(hz,31000,true));
        Wave shortWave(hz,1,24);
        shortWave.push(0x400000);
        auto input=shortWave.finish();
        auto clip=Clip::wave(input);
        check(clip.frames()>=1 && std::ranges::all_of(clip.samples(),[](float v){return std::abs(v-.5f)<2e-6f;}),
              "Single sample edge extension");
        reject([&]{(void)Clip::wave(input,{input.size(),clip.bytes()-1});});
    }
    std::cout<<"15 source rates from 8 to 192 kHz, worst 997 Hz RMS error="<<worst
             <<" worst 31 kHz stop-band RMS="<<stop<<'\n';
}

} // namespace

int main() {
    try {
        formats();
        malformed();
        rates();
        return 0;
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
