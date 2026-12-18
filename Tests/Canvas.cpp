#include <UI/Canvas.hpp>
#include <UI/Flow.hpp>
#include "AllocationProbe.hpp"
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace cosmic::ui;
void check(bool pass,const char* why) { if (!pass) throw std::runtime_error(why); }
template<class F> void reject(F&& operation) {
    try { operation(); }
    catch (const std::invalid_argument&) { return; }
    catch (const std::length_error&) { return; }
    throw std::runtime_error("Expected a rejected canvas");
}
struct FakeText final : TextEngine {
    bool corrupt{};
    unsigned calls{};
    Coverage paint(std::u16string_view text,TextStyle) override {
        ++calls;
        if (text==u" ") return {};
        return {3,5,corrupt ? 0xffffffffu : 7u,2,std::vector<uint8_t>(16,uint8_t(text.front()))};
    }
};
Command label(uint32_t first=0,uint32_t count=1) {
    Command c{{4,8,194,41},Kind::Label};
    c.first=first;
    c.count=count;
    c.value=28;
    return c;
}
void layout() {
    Layout normal(1280,720,{1280,720,20});
    check(normal.scale()==1 && normal.area()==Rect{20,20,1240,680},"Normal safe area");
    Layout wide(2560,1080,{1280,720,24});
    check(wide.scale()==1.5f && wide.area()==Rect{36,36,2488,1008},"Ultrawide safe area");
    check(wide.place({-8,20,100,50},Anchor::TopRight)==Rect{2362,66,150,75},"Right anchor");
    check(wide.place({0,0,200,40},Anchor::Center)==Rect{1130,510,300,60},"Center anchor");
    for (auto extent:std::array<std::pair<uint32_t,uint32_t>,7>{{{1,1},{320,180},{640,480},{1920,1080},
         {3440,1440},{720,1600},{7680,4320}}}) {
        Layout fit(extent.first,extent.second,{1280,720,10});
        Rect safe=fit.area();
        for (unsigned a=0;a<9;++a) {
            auto r=fit.place({0,0,200,64},Anchor(a));
            check(r.x>=safe.x && r.y>=safe.y && r.x+r.width<=safe.x+safe.width+.001f &&
                  r.y+r.height<=safe.y+safe.height+.001f && r.contains(r.x,r.y) &&
                  !r.contains(r.x+r.width,r.y) && !r.contains(r.x,r.y+r.height),"Anchor edge");
        }
    }
    reject([]{ Layout l(0,200); });
    reject([]{ Layout l(720,480,{1280,720,360}); });
    reject([]{ Layout l(720,480,{NAN,720,20}); });
    reject([&]{ wide.place({},Anchor(52)); });
    std::cout<<"Nine anchors, safe margins and half-open hit tests at seven output sizes passed\n";
}
void lifecycle() {
    auto provider=std::make_unique<FakeText>();
    auto& font=*provider;
    Canvas frame(std::move(provider),{64,64,2,128,32});
    Command clip{{0,0,90,90},Kind::Clip}, inner{{5,6,97,46},Kind::Clip},end{{},Kind::EndClip};
    Command bar{{0,0,50,24},Kind::Panel};
    bar.radius=19;
    auto b=label(); b.top=0x1042aaff;
    std::array set{clip,inner,label(),b,bar,end,end,label(1)};
    auto prepare=[&](auto& commands,std::u16string_view text=u"abc") -> const DrawList& {
        return frame.prepare(1280,720,{},commands,text);
    };
    auto& before=prepare(set);
    auto q=before.quads();
    check(q.size()==4 && before.masks().size()==2 && before.maskBytes()==32 && font.calls==2,"Cache miss count");
    check(q[0].clip==Rect{5,6,85,46} && q[0].bounds==Rect{7,13,7,2} && q[0].stride==8 &&
          q[0].offset==0 && q[1].offset==0 && q[1].top==b.top && q[2].radius==12 && q[3].offset==16 &&
          q[3].clip==Rect{0,0,1280,720},"Clip stack, rounding, reuse and painter order");
    auto prior=before.masks().front().token;
    auto stillValid=[&] {
        check(frame.current().quads().data()==q.data() && frame.current().masks().front().token==prior &&
              frame.current().masks()[1].bytes.back()=='b',"Failed update changed the published frame");
    };
    std::array over{label(),label(1),label(2)};
    reject([&]{ prepare(over); });
    stillValid();
    check(frame.stats().evictions==1,"Expected an evicted first mask");
    frame.clearCache();
    stillValid();
    font.corrupt=true;
    reject([&]{ prepare(set); });
    font.corrupt=false;
    stillValid();
    auto& next=prepare(set);
    check(next.masks().front().token!=prior && frame.stats().draws==4,"Cache reuse after clear");
    std::array whitespace{label()};
    check(prepare(whitespace,u" ").quads().empty(),"Unexpected whitespace draw");
    std::array emptyClip{clip,bar,end};
    emptyClip[0].area.width=0;
    check(prepare(emptyClip).quads().empty(),"Empty clip did not hide content");
    std::array<Command,32> nested{};
    for (size_t i=0;i<16;++i) { nested[i]=clip; nested[i+16]=end; }
    check(prepare(nested).quads().empty(),"Clip boundary");
    nested[16]=clip;
    reject([&]{ prepare(nested); });
    std::array single{end};
    reject([&]{ prepare(single); });
    single[0]=clip;
    reject([&]{ prepare(single); });
    single[0]=label(0,2);
    check(prepare(single,u"\U0001f331").quads().size()==1,"Supplementary plane text");
    single[0].count=1;
    reject([&]{ prepare(single,u"\U0001f331"); });
    single[0].first=1;
    reject([&]{ prepare(single,u"\U0001f331"); });
    reject([&]{ prepare(single,std::u16string_view(u"a\0",2)); });
    for (int i=0;i<18;++i) {
        auto c=label();
        switch(i) {
        case 0:c.area.width=INFINITY; break;
        case 1:c.area.x=NAN; break;
        case 2:c.kind=Kind(6); break;
        case 3:c.anchor=Anchor(9); break;
        case 4:c.align=Align(3); break;
        case 5:c.flags=16; break;
        case 6:c.value=0; break;
        case 7:c.first=UINT32_MAX; break;
        case 8:c.count=UINT32_MAX; break;
        case 9:c.value=NAN; break;
        case 10:c.area.width=10000; break;
        case 11:c.area={0,0,8192,8192}; break;
        case 12:c.kind=Kind::Panel; break;
        case 13:c=bar; c.radius=-1; break;
        case 14:c=bar; c.stroke=INFINITY; break;
        case 15:c=bar; c.kind=Kind::Arc; break;
        case 16:c=bar; c.kind=Kind::Arc; c.stroke=4; c.value=1.1f; break;
        case 17:c=bar; c.kind=Kind::Arc; c.stroke=4; c.value=-.1f; break;
        }
        single[0]=c;
        reject([&]{ prepare(single); });
    }
    Canvas shapes(nullptr);
    std::array arc{Command{{0,0,30,30},Kind::Arc}};
    arc[0].stroke=3;
    check(shapes.prepare(640,360,{},arc).quads().empty(),"Zero arc");
    arc[0].value=.37f;
    check(shapes.prepare(640,360,{},arc).quads().front().stroke==1.5f,"Arc scale");
    reject([&]{ shapes.prepare(640,360,{},set,u"abc"); });
    std::cout<<"Clips, Unicode, cache eviction, upload limits, token reuse and failure recovery passed\n";
}
void counters() {
    auto provider=std::make_unique<FakeText>();
    auto* fake=provider.get();
    Canvas frame(std::move(provider));
    std::array set{label(0,4)};
    auto& line=set.front();
    line.kind=Kind::Counter;
    line.flags=uint32_t(Face::Mono);
    auto run=[&](std::u16string_view text)->const DrawList& {
        line.count=uint32_t(text.size());
        return frame.prepare(1280,720,{},set,text);
    };
    const auto& original=run(u"34 5");
    auto id=original.masks().front().token;
    check(original.quads().size()==3 && fake->calls==counterSymbols.size(),"Counter strip creation");
    check(original.quads()[0].bounds==Rect{4,10,18,38} && original.quads()[2].bounds.x==58 &&
          original.quads()[0].clip==Rect{4,8,194,41},"Counter layout");
    for (auto ch:counterSymbols) {
        char16_t sequence[]{ch,ch};
        auto& next=run({sequence,2});
        check(next.masks().size()==1 && next.masks().front().token==id &&
              next.quads().size()==2,"Duplicated counter symbols");
        const auto& q=next.quads()[0];
        check(q.kind==Kind::Label && q.offset==next.quads()[1].offset &&
              next.masks()[0].bytes[q.offset+5*q.stride+3]==uint32_t(ch),"Wrong symbol offset");
    }
    line.align=Align::Center;
    check(run(u"1234").quads()[0].bounds.x==65,"Center alignment");
    line.align=Align::Right;
    check(run(u"1234").quads()[0].bounds.x==126,"Right alignment");
    line.area.width=19;
    const auto& clipped=run(u"1234");
    check(clipped.quads().size()==2 && clipped.quads()[0].clip.width==19 &&
          clipped.quads()[0].bounds.x==-13 && clipped.quads()[1].bounds.x==5,"Counter clipping");
    check(run(u"   ").masks().empty() && fake->calls==counterSymbols.size(),"Whitespace used a new strip");
    line.area.width=194;
    check(run(u"5").masks().front().token==id,"Unexpected counter cache loss");
    reject([&]{ run(u""); });
    reject([&]{ run(u"3e2"); });
    reject([&]{ run(u"1\n2"); });
    reject([&]{ run(std::u16string(65,u'0')); });
    line.flags=uint32_t(Face::Bold);
    reject([&]{ run(u"1"); });
    line.flags=uint32_t(Face::Mono)|wrapText;
    reject([&]{ run(u"1"); });
    line.flags=uint32_t(Face::Mono);
    line.count=4;
    Canvas tight(std::make_unique<FakeText>(),{.commands=4});
    check(tight.prepare(1280,720,{},set,u"1234").quads().size()==4,"Counter at the draw limit");
    line.count=5;
    reject([&]{ tight.prepare(1280,720,{},set,u"12345"); });
    Canvas tiny(std::make_unique<FakeText>(),{.frameBytes=1});
    reject([&]{ tiny.prepare(1280,720,{},set,u"12345"); });
    line.value=35;
    fake->corrupt=true;
    reject([&]{ run(u"01"); });
    check(frame.current().masks().size()==1 && frame.current().masks().front().token==id,
          "Counter error lost committed coverage");
    fake->corrupt=false;
    check(run(u"01").masks().front().token!=id,"Missing size-specific atlas");
    std::cout<<"Counters passed all symbols, alignment, clipping, limits and recovery\n";
}

void allocationFailure() {
    unsigned failures=0;
    for (unsigned allocation=0;allocation<40;++allocation) {
        Canvas frame(std::make_unique<FakeText>());
        std::array first{label()};
        std::array more{label(),label(1),label(2)};
        uint64_t id=frame.prepare(1280,720,{},first,u"a").masks().front().token;
        failAfter=allocation;
        try {
            frame.prepare(1280,720,{},more,u"bcd");
            failAfter=SIZE_MAX;
            break;
        } catch (const std::bad_alloc&) {
            failAfter=SIZE_MAX;
            ++failures;
        }
        check(frame.current().masks().size()==1 && frame.current().masks().front().token==id &&
              frame.current().masks()[0].bytes.back()=='a',"Out of memory lost previous coverage");
        check(frame.prepare(1280,720,{},more,u"bcd").quads().size()==3,"Out of memory recovery");
    }
    check(failures>0 && failures<40,"No completed allocation sweep");
    std::cout<<"Recovered after "<<failures<<" individual allocation failures\n";
}
void portableLayout() {
    // One inventory grid of 128 controls with an anchored action above it.
    constexpr int length=130;
    std::array<portable::Element,length> nodes{};
    std::array<portable::Region,length> placed{};
    for (int i=0;i<length;++i) {
        auto& item=nodes[size_t(i)];
        item.end=i+1;
        item.columns=1;
        item.maxW=item.maxH=32768;
        item.flags=portable::focus;
    }
    auto& root=nodes.front();
    root.end=length;
    root.flow=portable::grid;
    root.columns=8;
    root.flags=portable::clip;
    root.gap=2;
    root.padding=12;
    auto& button=nodes.back();
    button.width=100;
    button.height=50;
    button.flags|=portable::overlay;
    button.px=button.ax=button.py=button.ay=1;
    auto resize=[&](float width) {
        return portable::layout(nodes.data(),length,{0,0,width,1080},placed.data());
    };
    auto target=[&](int direction,int current,float x=0,float y=0) {
        return portable::target(nodes.data(),placed.data(),length,direction,current,x,y);
    };
    check(resize(1920) && target(1,-1)==1 && target(-1,-1)==129,"Unexpected portable focus order");
    check(target(0,-1,18,18)==1 && target(0,-1,1900,1050)==129,"Portable pointer order or anchor");
    check(placed[1].area.w==235.25f && placed[1].area.h==64.125f && placed[2].area.x==249.25f,
          "Grid spacing changed");
    button.x=180;
    check(resize(1920) && target(-1,-1)==128 && target(0,-1,2040,1020)==-1,"Clipped button retained focus");
    button.x=0;
    const auto prior=placed.back().area.x;
    nodes[127].width=std::numeric_limits<float>::quiet_NaN();
    check(!resize(1200) && placed.back().area.x==prior,"Invalid float changed the last layout");
    nodes[127].width=0;
    nodes[127].end=127;
    check(!resize(1200),"Accepted invalid traversal");
    nodes[127].end=128;
    check(resize(1920),"Layout recovery failed");
    constexpr int frames=8192;
    allocations=bytes=0;
    const auto start=std::chrono::steady_clock::now();
    unsigned complete=0;
    watching=true;
    for (int i=0;i<frames;++i) {
        const float width=i%2 ? 1920.f : 2560.f;
        if (resize(width) && target(0,-1,width-20,1050)==129 && target(-1,1)==129 && target(1,129)==1)
            ++complete;
    }
    watching=false;
    const double us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count()/frames;
    check(complete==frames,"Incomplete portable layout workload");
    std::cout<<frames<<" portable layouts and pointer/focus queries x "<<length<<" controls, "
             <<allocations.load()<<" allocations, "<<us<<" us per layout and queries\n";
    check(!allocations.load(),"Portable control layout or focus allocated");
}

void workload() {
    Canvas frame(std::make_unique<FakeText>());
    std::array<Command,128> set{};
    for (unsigned i=0;i<set.size();++i) {
        auto& item=set[i];
        item=i%2 ? label(i%8) : Command{{1,2,270,24}};
        item.area.x=float((i%5)*220);
        item.area.y=float((i%16)*36);
    }
    auto prepare=[&]() { return frame.prepare(1920,1080,{},set,u"abcdefgh").quads().size(); };
    check(prepare()==128 && prepare()==128,"Incomplete frame");
    auto misses=frame.stats().misses;
    constexpr int frames=8192;
    allocations=bytes=0;
    auto start=std::chrono::steady_clock::now();
    watching=true;
    size_t count=0;
    for (int i=0;i<frames;++i) {
        set[0].area.width=1.f+float(i%400);
        set[1].top=uint32_t(i);
        count+=prepare();
    }
    watching=false;
    double us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count()/frames;
    check(count==frames*128u && frame.stats().misses==misses,"Unexpected cache miss");
    std::cout<<frames<<" frames x 128 controls, "<<allocations.load()<<" allocations, "<<us<<" us per frame\n";
#if !defined(_ITERATOR_DEBUG_LEVEL) || !_ITERATOR_DEBUG_LEVEL
    check(!allocations.load(),"Canvas layout allocated after warmup");
#endif
}
} // namespace

int main() {
    try {
        layout();
        lifecycle();
        counters();
        allocationFailure();
        portableLayout();
        workload();
        return 0;
    } catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
