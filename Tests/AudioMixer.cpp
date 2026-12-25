#include <Audio/Mixer.hpp>
#include "AudioFixture.hpp"
#include "AllocationProbe.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <limits>
#include <memory>
#include <span>
#include <vector>

namespace {
using namespace cosmic::audio;
using namespace audioTest;
using Clock=std::chrono::steady_clock;

std::vector<Sound> samples() {
    std::vector<Sound> set;
    set.push_back({2,Clip::samples(2,{1,-1,.5f,-.5f,.25f,-.25f,0,0})});
    set.push_back({1,Clip::samples(1,{.25f,-.5f,.5f,-.25f})});
    set.push_back({3,Clip::samples(1,{1.f})});
    set.push_back({UINT64_MAX,Clip::samples(2,{.25f,.5f})});
    std::vector<float> noise(10007);
    uint32_t step=7;
    for (auto& sample:noise) {
        step=1664525u*step+1013904223u;
        sample=float(int32_t(step>>16)-32768)/65536.f;
    }
    set.push_back({4,Clip::samples(1,std::move(noise))});
    return set;
}

auto bank() { return std::make_shared<const Bank>(samples()); }

void validate() {
    const auto source=bank();
    check(source->sounds().front().id==1 && source->find(2)->frames()==4 &&
        source->find(UINT64_MAX)->channels()==2 && !source->find(7),"Sound ID lookup");
    check(Bank(samples(),source->bytes()).bytes()==40088,"Bank reduced storage");
    reject([&]{(void)Bank(samples(),source->bytes()-1);});
    reject([]{auto bad=samples(); bad.back().id=1; (void)Bank(std::move(bad));});
    reject([]{auto bad=samples(); bad.back().id=0; (void)Bank(std::move(bad));});
    reject([&]{(void)Mixer(source,0);});
    reject([&]{(void)Mixer(source,1025);});
    reject([]{(void)Mixer(nullptr);});
    Mixer m(source);
    check(m.capacity()==64 && m.play({7})==StartResult::Missing && m.play({3,0,{},Bus::Music,1,true})==StartResult::Invalid,
          "Accepted anonymous loop or missing sound");
    const auto nan=std::numeric_limits<float>::quiet_NaN();
    for (const Level bad:{Level{nan,0},Level{0,nan},Level{4.001f,0},Level{1,-1.01f},Level{-.1f,0}})
        check(m.play({1,1,bad})==StartResult::Invalid && !m.adjust(1,bad),"Accepted invalid gain or pan");
    check(!m.volume(Bus(3),1) && !m.volume(nan) && !m.volume(4.5f) &&
        m.play({3,1,{},Bus(3)})==StartResult::Invalid &&
        m.play({1,1,{},Bus::Interface,128,false,4})==StartResult::Invalid &&
        !m.adjust(0,{1,0}) && !m.pause(1,true) && !m.stop(0) && !m.activity().started,"Invalid controls");
    check(m.play({1})==StartResult::Started && !m.stop(0),"Anonymous one-shot");
    check(!m.render({}).frames && m.activity().active==1,"Empty slice consumed samples");
    std::array<Stereo,5> out{};
    auto peak=m.render(out);
    check(std::abs(out[0].left-.25f*std::sqrt(.5f))<.000001f && out[0].right==out[0].left &&
        out[4]==Stereo{} && !m.activity().active && peak.frames==5 && !peak.clipped,"Centered mono");
}

void controls() {
    Mixer m(bank());
    std::array<Stereo,4> out;
    Position cursor{};
    check(m.play({2,1,{1,0},Bus::Music,32,true,2})==StartResult::Started &&
        m.volume(Bus::Music,.5f) && m.volume(.5f),"Stereo setup");
    m.render(out);
    check(out==std::array<Stereo,4>{{{.0625f,-.0625f},{},{.25f,-.25f},{.125f,-.125f}}},"Stereo loop seam");
    check(m.pause(1,true) && m.adjust(1,{.5f,-1}) && !m.adjust(1,{1,2}),"Pause or invalid pan");
    m.render(out);
    check(m.position(1,cursor) && cursor.frame==2 && cursor.paused && cursor.loop && cursor.sound==2 &&
          out==std::array<Stereo,4>{},"Paused source advanced");
    check(m.pause(1,false),"Resume");
    m.render(out);
    check(out[0]==Stereo{.03125f,0} && out[2]==Stereo{.125f,0},"Stereo balance");
    m.reset();
    check(m.play({3,99,{1,-1},Bus::Effects,128,true,0,4})==StartResult::Started,"Fade in");
    m.render(out);
    check(out==std::array<Stereo,4>{{{.25f,0},{.5f,0},{.75f,0},{1,0}}},"Wrong attack");
    check(m.adjust(99,{1,1},4),"Pan ramp");
    m.render(out);
    check(out==std::array<Stereo,4>{{{.75f,.25f},{.5f,.5f},{.25f,.75f},{0,1}}},"Pan ramp timing");
    check(m.stop(99,4) && !m.position(99,cursor) && !m.stop(99) && m.activity().releasing==1,"Release still controllable");
    m.render(out);
    check(out==std::array<Stereo,4>{{{0,.75f},{0,.5f},{0,.25f},{}}} && !m.activity().releasing,
          "Release of a short loop was truncated");
    check(m.play({3,1,{1,-1},Bus::Interface,80,true})==StartResult::Started &&
          m.play({3,2,{1,1},Bus::Music,80,true})==StartResult::Started &&
          m.volume(Bus::Interface,0,4) && m.volume(.5f,4),"Bus ramp");
    m.render(out);
    check(out[0]==Stereo{.65625f,.875f} && out[3]==Stereo{0,.5f},"Bus ramp alignment");
    m.silence();
    check(!m.position(1,cursor) && !m.activity().active && !m.activity().releasing,"Silence");
    check(m.play({3,1,{4,1},Bus::Music,80,true})==StartResult::Started,"Peak start");
    auto peak=m.render(out);
    check(peak.peak==2 && peak.clipped==4 && out[0]==Stereo{0,1},"Peak clamp");
    m.reset();
    check(!m.activity().started && !m.render(out).peak && out==std::array<Stereo,4>{},"Session reset");
}

void capacity() {
    Mixer m(bank(),2);
    auto play=[&](uint64_t id,uint8_t priority=128){
        return m.play({3,id,{.25f,-1},Bus::Effects,priority,true});
    };
    std::array<Stereo,64> out{};
    Position p{};
    check(play(10)==StartResult::Started && play(20)==StartResult::Started && play(30,8)==StartResult::Full,
          "Low-priority voice displaced an active voice");
    m.render(out);
    check(play(30)==StartResult::Stolen && !m.position(10,p) && m.position(30,p) && m.position(20,p),
          "Wrong tie break");
    m.render(std::span(out).first(1));
    check(out[0].left==.5f+.25f*63/64 && !out[0].right && m.activity().releasing==1,"Stolen tail discontinuity");
    check(play(30)==StartResult::Full && play(20,192)==StartResult::Restarted,"Replaced a pending tail");
    m.render(std::span(out).first(1));
    check(play(40,255)==StartResult::Full && m.activity().releasing==2,"Exceeded the release capacity");
    m.render(out);
    check(!m.activity().releasing && play(50,130)==StartResult::Stolen && !m.position(30,p) && m.position(20,p),
          "Priority order or release lifetime");
    check(m.stop(20,200) && play(80,1)==StartResult::Stolen,"A release held a high-priority slot");
    auto a=m.activity();
    check(a.active==2 && a.refused==3 && a.stolen==3 && a.started==6 && a.restarts==1,"Voice totals");
}

std::vector<Stereo> score(Mixer& m,uint32_t partition) {
    std::vector<Stereo> result(48000);
    size_t cursor=0;
    auto run=[&](size_t end) {
        while (cursor<end) {
            size_t count=std::min<size_t>(end-cursor,partition);
            check(!m.render(std::span(result).subspan(cursor,count)).clipped,"Unexpected clipping");
            cursor+=count;
        }
    };
    check(m.play({4,93,{.375f,-.7f},Bus::Music,128,true,2389,12000})==StartResult::Started,"Music");
    run(4111);
    check(m.play({2,71,{.3f,.6f},Bus::Effects,200,true})==StartResult::Started,"Loop");
    run(8032);
    check(m.adjust(93,{.7f,.9f},16001) && m.volume(Bus::Effects,0,16321),"Automation");
    run(9053);
    check(m.pause(93,true),"Hold");
    run(12242);
    check(m.pause(93,false) && m.stop(71,1421),"Continue");
    run(20511);
    check(m.play({1,93,{.125f,.1f},Bus::Music,10,true,0,64})==StartResult::Restarted,"Crossfade");
    run(43118);
    check(m.stop(93,2001),"Finish");
    run(result.size());
    check(!m.activity().active && !m.activity().releasing && result.back()==Stereo{},"Unfinished score");
    return result;
}

void stability() {
    Mixer m(bank());
    const auto reference=score(m,48000);
    for (uint32_t frames:{1,7,32,63,127,128,129,257,400,511,1024,3839}) {
        m.reset();
        check(score(m,frames)==reference,"Changing render granularity changed the signal");
    }
    std::cout<<"48000 stereo frames matched across 13 partitions with gain, pause, loops and release\n";
}

std::vector<std::byte> snapshot(const Mixer& mixer) {
    std::vector<std::byte> buffer(mixer.snapshotBytes());
    mixer.capture(buffer);
    return buffer;
}

void state() {
    const auto source=bank();
    Mixer m(source,6);
    check(snapshot(m).size()==144,"Unexpected empty snapshot");
    check(m.play({4,19,{.4f,1},Bus::Music,20,true,19,128})==StartResult::Started &&
          m.play({2,20,{.2f,0},Bus::Effects,20,true,0,13})==StartResult::Started &&
          m.play({3,55,{.2f,-1},Bus::Interface,128,true})==StartResult::Started &&
          m.volume(.75f,400) && m.volume(Bus::Music,.5f,180),"Initial score");
    std::array<Stereo,400> lead{};
    m.render(std::span(lead).first(7));
    check(m.adjust(19,{.5f,-.2f},140) && m.pause(20,true) &&
          m.play({1,55,{.2f,0},Bus::Interface,128,true,0,16})==StartResult::Restarted,"Voice setup");
    m.render(std::span(lead).first(3));
    auto saved=snapshot(m);
    check(saved.size()==144+76*4 && m.activity().releasing==1,"Missing active release");
    for (uint32_t boundary=0;boundary<=400;++boundary) {
        Mixer a(source,6),b(source,6);
        a.restore(saved);
        std::array<Stereo,400> left{},right{};
        a.render(std::span(left).first(boundary));
        const auto mark=snapshot(a);
        b.restore(mark);
        check(snapshot(b)==mark,"Non-canonical audio checkpoint");
        check(a.pause(20,false) && b.pause(20,false),"Held channel lost");
        a.render(std::span(left).subspan(boundary));
        for (size_t i=boundary;i<right.size();++i) b.render(std::span(right).subspan(i,1));
        check(std::equal(left.begin()+boundary,left.end(),right.begin()+boundary) && snapshot(a)==snapshot(b),
              "Continuation changed audio samples or final state");
    }

    auto damaged=saved;
    for (size_t n=0;n<saved.size();++n) {
        damaged[n]^=std::byte{1};
        reject([&]{m.restore(damaged);});
        damaged[n]^=std::byte{1};
        reject([&]{m.restore(std::span(saved).first(n));});
    }
    auto put=[](auto& data,size_t n,uint64_t value,unsigned width=8) {
        for (unsigned i=0;i<width;++i) data.at(n+i)=std::byte((value>>(8*i))&255);
    };
    auto invalid=[&](size_t n,uint64_t value,unsigned width=8) {
        auto other=saved;
        put(other,n,value,width);
        uint64_t hash=14695981039346656037ull;
        for (auto v:std::span(other).first(other.size()-8)) hash=(hash^uint8_t(v))*1099511628211ull;
        put(other,other.size()-8,hash);
        reject([&]{m.restore(other);});
    };
    invalid(0,0);
    invalid(8,0);
    invalid(16,7,4);
    invalid(20,65535,4);
    invalid(24,1);
    invalid(40,44);
    invalid(56,0x7fc00000,4);
    invalid(64,0x7ff0000000000000ull);
    invalid(72,0,4);
    constexpr size_t first=136;
    invalid(first,1,4);
    invalid(first+4,0);
    invalid(first+12,0);
    invalid(first+20,0);
    invalid(first+28,UINT32_MAX,4);
    invalid(first+32,128,4);
    invalid(first+36,0x3f800000,4);
    invalid(first+76,0,4);
    invalid(first+76+12,19);
    invalid(first+76+20,1);
    invalid(first+76*3+12,99);
    check(snapshot(m)==saved,"Rejected snapshot changed the active mix");
    Mixer smaller(source,4);
    reject([&]{smaller.restore(saved);});
    auto changed=samples();
    changed[0].clip=Clip::samples(2,{1,-1,.5f,-.5f,.25f,-.25f,0,.1f});
    Mixer different(std::make_shared<const Bank>(std::move(changed)),6);
    reject([&]{different.restore(saved);});
    reject([&]{m.capture(std::span(damaged).first(damaged.size()-1));});
    std::reverse(damaged.begin(),damaged.end());
    m.capture(damaged);
    check(damaged==saved,"Capture wrote noncanonical bytes");
#if !defined(_ITERATOR_DEBUG_LEVEL) || _ITERATOR_DEBUG_LEVEL==0
    auto before=allocations.load();
    watching=true;
    for (int i=0;i<8192;++i) m.capture(damaged);
    watching=false;
    check(allocations.load()==before,"Audio save capture allocated");
    int failures=0;
    for (size_t allocation=0;allocation<32;++allocation) {
        failAfter=allocation;
        try {
            m.restore(saved);
            failAfter=SIZE_MAX;
            break;
        } catch (const std::bad_alloc&) {
            failAfter=SIZE_MAX;
            ++failures;
            check(snapshot(m)==saved,"An allocation failure damaged the mixer");
        }
    }
    check(failures>=4 && failures<32,"Missing restore fault injection");
#endif
    std::cout<<"401 audio continuations and "<<saved.size()<<" corruptions, every truncation, invalid fields, "
        "changed clips and allocation failures passed\n";
}

void channels() {
    const auto source=bank();
    Mixer original(source,12),next(source,12);
    constexpr VoiceKey a{UINT64_MAX,UINT64_MAX,0},b{UINT64_MAX,2,0},c{UINT64_MAX,2,UINT64_MAX};
    constexpr VoiceKey pooled{7,2,0};
    Position cursor{};
    check(original.play({1,{0,9,1}})==StartResult::Invalid &&
          original.play({1,{8,0,9}})==StartResult::Invalid,"Invalid local channel");
    for (auto key:{a,b,c,pooled})
        check(original.play({1,key,{1,0},Bus::Music,128,true})==StartResult::Started,"Independent local channels");
    for (uint64_t bus=0;bus<3;++bus)
        check(original.play({2,VoiceKey::persistent(bus+1),{1,0},Bus(bus),128,true})==StartResult::Started,
            "Independent game channels");
    std::array<Stereo,3> frame{};
    check(original.pause(b,true),"Pause only one attachment");
    original.render(frame);
    check(original.position(a,cursor) && cursor.frame==3 && !cursor.paused &&
          original.position(b,cursor) && cursor.frame==0 && cursor.paused &&
          original.position(c,cursor) && cursor.frame==3 && !cursor.paused,"Local address collision");
    const auto captured=snapshot(original);
    check(captured.size()==144+7*92,"Addressed record size");
    next.restore(captured);
    check(snapshot(next)==captured,"Addressed record round trip");
    std::array<uint64_t,3> retiring{7,3,7};
    next.retire(retiring);
    check(!next.position(pooled,cursor) && next.position(a,cursor),"Pooled channel survived reuse");
    check(next.enterLevel(original) && !next.position(a,cursor) && !next.position(b,cursor) &&
          !next.position(c,cursor) && !next.position(pooled,cursor) && original.position(b,cursor),
          "Travel inherited an object voice or changed the source world");
    for (uint64_t bus=0;bus<3;++bus) {
        const auto key=VoiceKey::persistent(bus+1);
        check(next.position(key,cursor) && cursor.frame==3 && cursor.loop && next.stop(key,0) &&
              !next.position(key,cursor),"Game channel lost or orphaned across levels");
    }
    original.reset();
    check(original.play({1,UINT64_MAX,{1,0},Bus::Music,128,true})==StartResult::Started,"Legacy setup");
    const auto old=snapshot(original);
    check(old.size()==144+76,"Legacy record size");
    next.restore(old,true);
    check(next.position(a,cursor) && !next.position(c,cursor) && next.pause(a,true) &&
          !next.position(b,cursor) && next.position(a,cursor) && cursor.paused,"Legacy owner migration");
    next.restore(old,true);
    check(original.enterLevel(next) && !original.position(b,cursor),"Legacy music leaked to another level");
}

void benchmark() {
    Mixer mixer(bank(),64);
    for (uint32_t i=0;i<mixer.capacity();++i)
        check(mixer.play({4,i+1,{.01f,float(int(i%21)-10)*.1f},Bus::Effects,128,true,i*87,64})==StartResult::Started,
              "Load case initialization");
    std::array<Stereo,400> signal{};
#if defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL
    constexpr size_t count=240;
#else
    constexpr size_t count=4096;
#endif
    std::array<double,count> times{};
    auto tick=[&](size_t i) {
        const auto start=Clock::now();
        if (i%2==0) check(mixer.adjust((i%64)+1,{.01f,i%4==0 ? .8f : -.8f},801),"Control");
        if (i%13==0) check(mixer.play({4,i%64+1,{.01f,0},Bus::Effects,128,true,0,64})==StartResult::Restarted,
                           "Steady restart");
        const auto result=mixer.render(signal);
        check(!result.clipped && result.peak>0 && result.frames==400,"Silent or clipped block");
        return std::chrono::duration<double,std::micro>(Clock::now()-start).count();
    };
    for (size_t i=0;i<64;++i) tick(i);
    const auto before=allocations.load();
    watching=true;
    for (size_t i=0;i<count;++i) times[i]=tick(i);
    watching=false;
    const auto calls=allocations.load()-before;
    std::ranges::sort(times);
    std::cout<<"64 active mono sources, "<<count<<" x 400 samples, C++ allocations="<<calls
             <<" p50us="<<times[count/2]<<" p99us="<<times[count*99/100]<<" worstUs="<<times.back()<<'\n';
#if !defined(_ITERATOR_DEBUG_LEVEL) || _ITERATOR_DEBUG_LEVEL==0
    check(!calls,"Allocated during mixing or control");
#endif
}

} // namespace

int main() {
    try {
        validate();
        controls();
        capacity();
        stability();
        state();
        channels();
        benchmark();
        return 0;
    } catch (const std::exception& e) {
        watching=false;
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
