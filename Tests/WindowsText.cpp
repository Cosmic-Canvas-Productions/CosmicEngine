#include <UI/Canvas.hpp>
#include "AllocationProbe.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace cosmic::ui;
void check(bool pass,const char* why) { if (!pass) throw std::runtime_error(why); }
void letters() {
    auto engine=systemText();
    check(bool(engine),"Missing native text engine");
    TextStyle style{416,110,32,0,Align::Left};
    unsigned samples=0;
    for (auto line:{u"Aster Station",u"Νυχτερινή βάρδια",u"cosmique e\u0301",u"أهلا بالعالم",
                    u"אור ירח",u"Stars  \U0001F311",u"東京の夜",u"42 / 100",u"fi fl ffi"}) {
        std::u16string_view text(line);
        style.flags=text.front()>0x590 && text.front()<0x700 ? rightToLeft : 0;
        for (auto face:{Face::Regular,Face::Medium,Face::Bold,Face::Mono}) {
            style.flags=(style.flags&rightToLeft)|uint32_t(face);
            style.align=Align::Left;
            auto left=engine->paint(text,style);
            style.align=Align::Right;
            auto right=engine->paint(text,style);
            style.align=Align::Center;
            auto center=engine->paint(text,style);
            check(left.x<center.x && center.x<right.x && right.x+right.width<=style.width &&
                  left.width>4 && left.height>4 && right.width>4 && right.height>4,"Text alignment or blank ink");
            check(std::any_of(center.alpha.begin(),center.alpha.end(),[](auto n){return n>0 && n<255;}),
                  "No antialiasing");
            auto again=engine->paint(text,style);
            check(center.x==again.x && center.y==again.y && center.width==again.width &&
                  center.height==again.height && center.alpha==again.alpha,"Different coverage on repeat");
            ++samples;
        }
    }
    style={104,256,22,0,Align::Left};
    auto first=engine->paint(u"Quiet night above the clouds",style);
    style.flags=wrapText;
    auto multi=engine->paint(u"Quiet night above the clouds",style);
    check(first.height>0 && multi.height>first.height*2,"Word wrapping");
    check(engine->paint(u"  ",style).alpha.empty(),"Whitespace coverage");
    std::cout<<samples<<" multilingual text and face combinations, three alignments, antialiasing and wrapping passed\n";
}

void largeLayouts() {
    Canvas canvas;
    Command label{{0,0,1280,720},Kind::Label};
    label.value=36;
    label.count=5;
    label.align=Align::Center;
    for (auto [w,h]:{std::pair{1280u,720u},std::pair{3840u,2160u},std::pair{5120u,2160u},
                     std::pair{7680u,4320u},std::pair{1280u,720u}}) {
        auto& frame=canvas.prepare(w,h,{},std::span(&label,1),u"Hello");
        check(frame.quads().size()==1 && frame.maskBytes()>0 && frame.maskBytes()<512*1024,
              "Large label charged layout pixels instead of ink");
    }
    label.area={-5000,0,11280,720};
    label.flags=wrapText|rightToLeft;
    Command clip{{625,330,30,60},Kind::Clip},end{{},Kind::EndClip};
    std::array commands{clip,label,end};
    auto& clipped=canvas.prepare(3840,2160,{},commands,u"مرحبا");
    check(clipped.quads().size()==1 && clipped.quads()[0].bounds.width<=90 &&
          clipped.quads()[0].bounds.height<=180,"Clipped ink exceeded visible region");
    auto token=clipped.masks()[0].token;
    commands[0].area.x+=4;
    check(canvas.prepare(3840,2160,{},commands,u"مرحبا").masks()[0].token!=token,"Stale clipped glyphs");
    label.flags=0;
    label.value=400;
    for (float size:{100.f,500.f,900.f,1024.f,1025.f,1200.f,1400.f,1600.f,2200.f}) {
        auto checkText=systemText();
        auto glyph=checkText->paint(u"M",{3840,2160,size,0,Align::Center});
        check(glyph.width>0 && glyph.height>0,"A valid size produced no ink");
    }
    label.count=1;
    auto& huge=canvas.prepare(3840,2160,{},std::span(&label,1),u"M");
    check(huge.quads().size()==1 && huge.maskBytes()>0,"Large em size");
    label.kind=Kind::Counter;
    label.flags=uint32_t(Face::Mono);
    auto& digit=canvas.prepare(3840,2160,{},std::span(&label,1),u"3");
    check(digit.quads().size()==1 && digit.maskBytes()>0,"Large single counter glyph");
    auto engine=systemText();
    try {
        (void)engine->paintVisible(u"Hello",{3840,2160,140,0,Align::Center},{0,0,3840,2160},256);
        throw std::runtime_error("Visible ink budget ignored");
    } catch (const std::length_error&) {}
}

void refresh() {
    Canvas frame;
    std::array<Command,48> rows{};
    for (size_t i=0;i<rows.size();++i) {
        auto& r=rows[i];
        r.kind=Kind::Label;
        r.area={float(i%4)*312,12.f+float(i/4)*54,284,48};
        r.flags=uint32_t(i%4);
        r.count=13;
        r.value=24;
        r.align=Align(i%3);
    }
    auto build=[&](uint32_t w,uint32_t h) -> const DrawList& {
        return frame.prepare(w,h,{},rows,u"Aster Station");
    };
    for (auto width:{640u,1280u,1920u,2560u,3840u}) {
        auto& a=build(width,width*9/16);
        check(a.quads().size()==48 && a.masks().size()==12,"Unexpected DPI coverage");
        auto token=a.masks()[0].token;
        check(build(width,width*9/16).masks()[0].token==token,"Lost text across frame slots");
    }
    (void)build(1920,1080);
    uint64_t before=frame.stats().misses;
    constexpr int frames=4096;
    auto start=std::chrono::steady_clock::now();
    allocations=bytes=0;
    watching=true;
    for (int i=0;i<frames;++i) {
        rows[0].top=0x90d6f000u|uint32_t(i%256);
        rows[1].area.x=30+float(i%200);
        (void)build(1920,1080);
    }
    watching=false;
    auto elapsed=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
    check(frame.stats().misses==before,"A color or position change reshaped text");
    std::cout<<frames<<" frames x 48 labels, "<<allocations.load()<<" allocations, "<<elapsed/frames
             <<" us per frame, "<<frame.stats().frameBytes<<" mask bytes, "<<frame.stats().cachedBytes<<" cached bytes\n";
#if !defined(_ITERATOR_DEBUG_LEVEL) || !_ITERATOR_DEBUG_LEVEL
    check(!allocations.load(),"Changing text colors reallocated memory");
#endif
}

void counters(Kind kind) {
    Canvas frame;
    std::array<Command,8> rows{};
    std::array<char16_t,64> digits{};
    for (size_t i=0;i<rows.size();++i) {
        auto& row=rows[i];
        row.kind=kind;
        row.area={float(i%2)*320,16+float(i/2)*68,220,48};
        row.value=24;
        row.flags=uint32_t(Face::Mono);
        row.align=Align::Right;
        row.first=uint32_t(i)*8;
        row.count=8;
    }
    auto build=[&](uint32_t n) {
        for (size_t i=0;i<rows.size();++i) {
            uint32_t v=n+uint32_t(i+1)*9'271'157u;
            for (size_t k=0;k<8;++k,v/=10) digits[i*8+7-k]=char16_t('0'+v%10);
        }
        const auto& batch=frame.prepare(1920,1080,{},rows,{digits.data(),digits.size()});
        check(batch.quads().size()>=rows.size() && batch.maskBytes()>0,"Missing score labels");
        if (kind==Kind::Counter) check(batch.quads().size()==64 && batch.masks().size()==1,"Counter atlas duplication");
    };
    for (uint32_t i=0;i<32;++i) build(i);
    const auto initial=frame.stats();
    std::array<double,1024> costs;
    allocations=bytes=0;
    watching=true;
    for (uint32_t i=0;i<costs.size();++i) {
        auto start=std::chrono::steady_clock::now();
        build(i+32);
        costs[i]=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
    }
    watching=false;
    const auto final=frame.stats();
    if (kind==Kind::Counter) {
        check(initial.misses==1 && final.misses==initial.misses && !final.evictions,"Counter cache churn");
#if !defined(_ITERATOR_DEBUG_LEVEL) || !_ITERATOR_DEBUG_LEVEL
        check(!allocations.load(),"Changing digits allocated after warmup");
#endif
    }
    std::sort(costs.begin(),costs.end());
    std::cout<<"Counters kind="<<uint32_t(kind)<<" frames="<<costs.size()<<" perFrame="<<rows.size()
             <<" p50us="<<costs[511]<<" p99us="<<costs[1013]<<" maxus="<<costs.back()
             <<" allocations="<<allocations.load()<<" bytes="<<bytes.load()<<" misses="<<final.misses-initial.misses
             <<" evictions="<<final.evictions-initial.evictions<<" cacheBytes="<<final.cachedBytes
             <<" frameBytes="<<final.frameBytes<<'\n';
}
} // namespace

int main() {
    try {
        letters();
        largeLayouts();
        refresh();
        counters(Kind::Label);
        counters(Kind::Counter);
        return 0;
    } catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
