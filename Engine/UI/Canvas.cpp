#include "Canvas.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <list>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace cosmic::ui {
namespace {
constexpr float range=32768;
constexpr uint32_t maxTexture=4u<<20;
constexpr uint32_t counterAtlas=16;
constexpr uint32_t symbolCount=uint32_t(counterSymbols.size());

[[noreturn]] void invalid(const char* reason) { throw std::invalid_argument(reason); }
[[noreturn]] void limit(const char* reason) { throw std::length_error(reason); }

bool between(float value,float low,float high) { return value>=low && value<=high; }
void checkBox(Rect r,Anchor anchor) {
    if (!between(r.x,-range,range) || !between(r.y,-range,range) ||
        !between(r.width,0,range) || !between(r.height,0,range) ||
        uint32_t(anchor)>uint32_t(Anchor::BottomRight))
        invalid("Invalid canvas rectangle or anchor");
}
Rect intersect(Rect a,Rect b) {
    float x=std::max(a.x,b.x),y=std::max(a.y,b.y);
    return {x,y,std::max(0.f,std::min(a.x+a.width,b.x+b.width)-x),
                std::max(0.f,std::min(a.y+a.height,b.y+b.height)-y)};
}
bool empty(Rect r) { return r.width<=0 || r.height<=0; }

void checkUnicode(std::u16string_view value) {
    for (size_t i=0;i<value.size();++i) {
        char16_t c=value[i];
        if (c>=0xd800 && c<=0xdbff) {
            if (++i==value.size() || value[i]<0xdc00 || value[i]>0xdfff)
                invalid("Truncated canvas surrogate pair");
        } else if ((c>=0xdc00 && c<=0xdfff) || (c<32 && c!=9 && c!=10 && c!=13) ||
                   (c>=127 && c<160)) invalid("Invalid canvas text");
    }
}
TextStyle style(const Command& c,Rect box,float factor) {
    float w=std::round(box.width),h=std::round(box.height),size=c.value*factor;
    return {uint32_t(w),uint32_t(h),std::max(1.f,std::round(size*64)/64),c.flags,c.align};
}
TextClip visible(TextStyle metrics,Rect box,Rect clip) {
    const float x=std::round(box.x),y=std::round(box.y);
    auto coordinate=[](float v,uint32_t end){return uint32_t(std::clamp(v,0.f,float(end)));};
    return {coordinate(std::floor(clip.x-x),metrics.width),coordinate(std::floor(clip.y-y),metrics.height),
            coordinate(std::ceil(clip.x+clip.width-x),metrics.width),
            coordinate(std::ceil(clip.y+clip.height-y),metrics.height)};
}

void validate(const Layout& layout,std::span<const Command> commands,std::u16string_view text,Limits limits) {
    if (commands.size()>limits.commands || text.size()>limits.codeUnits)
        limit("Canvas exceeds the frame command or text limit");
    size_t units=0,depth=0,cost=commands.size();
    for (const auto& c:commands) {
        auto box=layout.place(c.area,c.anchor);
        if (!between(c.stroke,0,range) || !between(c.radius,0,range) || !std::isfinite(c.value))
            invalid("Invalid canvas style");
        if (c.kind!=Kind::Label && c.kind!=Kind::Counter && (c.first || c.count || c.flags || c.align!=Align::Left))
            invalid("Text properties on a canvas shape");
        switch(c.kind) {
        case Kind::Panel:
            if (c.value!=0) invalid("Invalid panel value");
            break;
        case Kind::Arc:
            if (c.stroke==0 || !between(c.value,0,1)) invalid("Invalid arc fraction or thickness");
            break;
        case Kind::Counter:
        case Kind::Label:
            if (c.flags>15 || uint32_t(c.align)>uint32_t(Align::Right) || !between(c.value,1,512) ||
                c.count>4096 || c.first>text.size() || c.count>text.size()-c.first)
                invalid("Invalid canvas label");
            units+=c.count;
            if (units>limits.codeUnits) limit("Total canvas text exceeds the frame limit");
            if (c.kind==Kind::Counter) {
                if (c.flags!=uint32_t(Face::Mono) || !c.count || c.count>64)
                    invalid("Invalid counter style or length");
                cost+=c.count-1;
                if (cost>limits.commands) limit("Expanded counters exceed the canvas command limit");
                for (auto ch:text.substr(c.first,c.count))
                    if (ch!=u' ' && counterSymbols.find(ch)==std::u16string_view::npos)
                        invalid("Unsupported counter character");
            } else checkUnicode(text.substr(c.first,c.count));
            (void)style(c,box,layout.scale());
            break;
        case Kind::Clip:
            if (++depth>16) limit("Canvas clip nesting exceeds sixteen");
            break;
        case Kind::EndClip:
            if (!depth) invalid("No canvas clip to end");
            --depth;
            break;
        default: invalid("Unknown canvas command");
        }
    }
    if (depth) invalid("Unclosed canvas clip");
}

uint64_t token() {
    static std::atomic_uint64_t next{1};
    auto current=next.load(std::memory_order_relaxed);
    do {
        if (!current) limit("Canvas texture identity exhausted");
    } while (!next.compare_exchange_weak(current,current+1,std::memory_order_relaxed));
    return current;
}

struct Key {
    std::u16string_view text;
    TextStyle style;
    TextClip clip{};
    bool operator==(const Key&) const = default;
};
struct Hash {
    size_t operator()(const Key& k) const noexcept {
        size_t h=std::hash<std::u16string_view>{}(k.text);
        auto mix=[&](uint32_t word) { h=(h^word)*size_t(16777619u); };
        mix(k.style.width);
        mix(k.style.height);
        mix(std::bit_cast<uint32_t>(k.style.size));
        mix(k.style.flags);
        mix(uint32_t(k.style.align));
        mix(k.clip.left);
        mix(k.clip.top);
        mix(k.clip.right);
        mix(k.clip.bottom);
        return h;
    }
};
struct Entry {
    std::u16string text;
    TextStyle style;
    TextClip clip;
    std::shared_ptr<const Coverage> image;
    uint64_t id{},used{};
    uint32_t offset{},bytes{};
    Key key() const noexcept { return {text,style,clip}; }
};
} // namespace

Coverage TextEngine::paintVisible(std::u16string_view text,TextStyle style,TextClip,uint32_t) {
    if (style.width>8192 || style.height>8192 || uint64_t(style.width)*style.height>maxTexture || style.size>1024)
        limit("This canvas text provider cannot rasterize large layouts");
    return paint(text,style);
}

Layout::Layout(uint32_t width,uint32_t height,Design design) {
    if (!width || !height || width>32768 || height>32768 ||
        !between(design.width,64,range) || !between(design.height,64,range) ||
        !(design.inset>=0 && design.inset*2<std::min(design.width,design.height)))
        invalid("Invalid output size or canvas design");
    factor=std::min(float(width)/design.width,float(height)/design.height);
    float pad=design.inset*factor;
    safe={pad,pad,float(width)-pad*2,float(height)-pad*2};
}

Rect Layout::place(Rect r,Anchor anchor) const {
    checkBox(r,anchor);
    auto a=uint32_t(anchor);
    float w=r.width*factor,h=r.height*factor;
    return {safe.x+(safe.width-w)*(float(a%3)*.5f)+r.x*factor,
            safe.y+(safe.height-h)*(float(a/3)*.5f)+r.y*factor,w,h};
}

struct Canvas::Impl {
    std::unique_ptr<TextEngine> engine;
    Limits limits;
    Stats usage;
    uint64_t pass{};
    uint32_t latest{};
    DrawList lists[2];
    // Key views refer to the stable list nodes. Remove each view before
    // erasing its node. A published list holds its own coverage references.
    std::list<Entry> lru;
    std::unordered_map<Key,std::list<Entry>::iterator,Hash> table;

    Impl(std::unique_ptr<TextEngine> text,Limits preset):engine(std::move(text)),limits(preset) {
        if (!limits.commands || limits.commands>16384 || !limits.codeUnits || limits.codeUnits>262144 ||
            !limits.cacheEntries || limits.cacheEntries>16384 || !limits.cacheBytes || limits.cacheBytes>(64u<<20) ||
            !limits.frameBytes || limits.frameBytes>(32u<<20)) invalid("Invalid canvas limits");
    }

    void clear() noexcept {
        table.clear();
        lru.clear();
        usage.cachedBytes=usage.entries=0;
    }
    static void validateInk(const Coverage& raw,TextStyle style) {
        if (raw.width>style.width || raw.height>style.height ||
            raw.x>style.width-raw.width || raw.y>style.height-raw.height ||
            (!raw.width)!=(!raw.height) || raw.alpha.size()!=size_t(raw.stride())*raw.height)
            invalid("Text provider returned inconsistent coverage");
    }
    // One immutable vertical strip per pixel size. A change to a clock or
    // score then only changes quad offsets. The upload token stays valid.
    Coverage atlas(TextStyle dimensions) {
        Coverage result{0,0,dimensions.width,dimensions.height,{}};
        const auto size=size_t(result.stride())*result.height;
        if (size>maxTexture || size+counterSymbols.size()*2>limits.cacheBytes || size>limits.frameBytes)
            limit("Counter atlas exceeds the text budget");
        result.alpha.resize(size);
        TextStyle cell{dimensions.width,dimensions.height/symbolCount,dimensions.size,
                       uint32_t(Face::Mono),Align::Center};
        for (uint32_t i=0;i<symbolCount;++i) {
            auto glyph=engine->paint(counterSymbols.substr(i,1),cell);
            validateInk(glyph,cell);
            for (uint32_t y=0;y<glyph.height;++y) {
                auto where=result.alpha.data()+size_t(i*cell.height+y+glyph.y)*result.stride()+glyph.x;
                std::copy_n(glyph.alpha.data()+size_t(y)*glyph.stride(),glyph.width,where);
            }
        }
        return result;
    }

    Entry& get(Key key) {
        if (auto found=table.find(key);found!=table.end()) {
            ++usage.hits;
            auto at=found->second;
            if (at!=lru.begin()) lru.splice(lru.begin(),lru,at);
            return *at;
        }
        if (!engine) invalid("No text provider for canvas labels");
        ++usage.misses;
        auto raw=key.style.flags==counterAtlas ? atlas(key.style) :
            engine->paintVisible(key.text,key.style,key.clip,std::min(limits.cacheBytes,limits.frameBytes));
        validateInk(raw,key.style);
        size_t size=raw.alpha.size()+key.text.size()*sizeof(char16_t);
        if (size>limits.cacheBytes) limit("A canvas label exceeds the text cache budget");
        auto image=std::make_shared<const Coverage>(std::move(raw));
        lru.push_front({std::u16string(key.text),key.style,key.clip,std::move(image),token(),0,0,uint32_t(size)});
        auto& current=lru.front();
        try { table.emplace(current.key(),lru.begin()); }
        catch (...) { lru.pop_front(); throw; }
        usage.cachedBytes+=uint32_t(size);
        while (lru.size()>limits.cacheEntries || usage.cachedBytes>limits.cacheBytes) {
            auto& discarded=lru.back();
            usage.cachedBytes-=discarded.bytes;
            table.erase(discarded.key());
            lru.pop_back();
            ++usage.evictions;
        }
        usage.entries=uint32_t(lru.size());
        return current;
    }

    void include(DrawList& dst,Entry& entry) {
        if (entry.used==pass) return;
        const auto& ink=*entry.image;
        if (ink.alpha.size()>limits.frameBytes-dst.total)
            limit("Canvas frame exceeds the text upload budget");
        dst.owners.push_back(entry.image);
        dst.slices.push_back({entry.id,ink.alpha});
        entry.offset=dst.total;
        entry.used=pass;
        dst.total+=uint32_t(ink.alpha.size());
    }

    void counter(DrawList& dst,const Command& c,Rect box,Rect clip,float scale,std::u16string_view run) {
        auto metrics=style(c,box,scale);
        if (!metrics.width || !metrics.height) return;
        auto w=uint32_t(std::ceil(metrics.size*.625f));
        auto h=uint32_t(std::ceil(metrics.size*1.35f));
        float dx=std::round(box.x+(box.width-float(w*c.count))*(.5f*float(c.align)));
        float dy=std::round(box.y+(box.height-float(h))*.5f);
        clip=intersect(box,clip);
        const auto stripBytes=uint64_t((w+3u)&~3u)*h*symbolCount;
        const bool fit=stripBytes<=maxTexture && stripBytes+counterSymbols.size()*2<=limits.cacheBytes &&
                       stripBytes<=limits.frameBytes;
        Entry* strip=nullptr;
        for (auto ch:run) {
            Rect cell{dx,dy,float(w),float(h)};
            dx+=float(w);
            if (ch==u' ' || empty(intersect(cell,clip))) continue;
            if (!fit) {
                // Large counters pay only for visible glyphs. Do not allocate
                // a full alphabet atlas when its unused cells exceed the budget.
                TextStyle glyph{w,h,metrics.size,uint32_t(Face::Mono),Align::Center};
                auto& entry=get({{&ch,1},glyph,visible(glyph,cell,clip)});
                const auto& ink=*entry.image;
                if (!ink.width) continue;
                include(dst,entry);
                Quad q{{cell.x+float(ink.x),cell.y+float(ink.y),float(ink.width),float(ink.height)},
                       clip,c.top,c.bottom,0,Kind::Label};
                q.stride=ink.stride();
                q.offset=entry.offset;
                dst.items.push_back(q);
                continue;
            }
            if (!strip) {
                strip=&get({counterSymbols,{w,h*symbolCount,metrics.size,counterAtlas,Align::Center}});
                include(dst,*strip);
            }
            Quad q{cell,clip,c.top,c.bottom,0,Kind::Label};
            q.stride=strip->image->stride();
            q.offset=strip->offset+uint32_t(counterSymbols.find(ch))*h*q.stride;
            dst.items.push_back(q);
        }
    }

    void draw(DrawList& dst,const Layout& layout,std::span<const Command> commands,std::u16string_view text) {
        std::array<Rect,17> clips;
        clips[0]={0,0,float(dst.w),float(dst.h)};
        size_t depth=0;
        if (++pass==0) { clear(); ++pass; }
        for (const auto& c:commands) {
            Rect box=layout.place(c.area,c.anchor),clip=clips[depth];
            if (c.kind==Kind::Clip) { clips[++depth]=intersect(clip,box); continue; }
            if (c.kind==Kind::EndClip) { --depth; continue; }
            if (empty(clip) || empty(box) || empty(intersect(clip,box))) continue;
            if (c.kind==Kind::Counter) {
                counter(dst,c,box,clip,layout.scale(),text.substr(c.first,c.count));
                continue;
            }
            Quad q{box,clip,c.top,c.bottom,c.edge,c.kind};
            if (c.kind==Kind::Label) {
                auto metrics=style(c,box,layout.scale());
                if (!metrics.width || !metrics.height || !c.count) continue;
                auto mask=engine && engine->clipsInk() ? visible(metrics,box,clip) :
                    TextClip{0,0,metrics.width,metrics.height};
                if (mask.left>=mask.right || mask.top>=mask.bottom) continue;
                auto& entry=get({text.substr(c.first,c.count),metrics,mask});
                const auto& ink=*entry.image;
                if (!ink.width) continue;
                q.bounds={std::round(box.x)+float(ink.x),std::round(box.y)+float(ink.y),
                          float(ink.width),float(ink.height)};
                if (empty(intersect(q.bounds,clip))) continue;
                include(dst,entry);
                q.offset=entry.offset;
                q.stride=ink.stride();
            } else {
                float half=std::min(box.width,box.height)*.5f;
                q.radius=std::min(half,c.radius*layout.scale());
                q.stroke=std::min(half,c.stroke*layout.scale());
                q.value=c.value;
                if (c.kind==Kind::Arc && !q.value) continue;
            }
            dst.items.push_back(q);
        }
    }
};

Canvas::Canvas(std::unique_ptr<TextEngine> text,Limits limits)
    :owner(std::make_unique<Impl>(std::move(text),limits)) {}
Canvas::~Canvas()=default;

const DrawList& Canvas::prepare(uint32_t width,uint32_t height,Design design,
                                std::span<const Command> commands,std::u16string_view text) {
    Layout layout(width,height,design);
    validate(layout,commands,text,owner->limits);
    auto& next=owner->lists[1-owner->latest];
    next.w=width;
    next.h=height;
    next.total=0;
    auto release=[](DrawList& list) noexcept {
        list.items.clear();
        list.slices.clear();
        list.owners.clear();
    };
    try { owner->draw(next,layout,commands,text); }
    catch (...) { release(next); throw; }
    release(owner->lists[owner->latest]);
    owner->latest=1-owner->latest;
    owner->usage.frameBytes=next.total;
    owner->usage.draws=uint32_t(next.items.size());
    return next;
}
const DrawList& Canvas::current() const noexcept { return owner->lists[owner->latest]; }
Stats Canvas::stats() const noexcept { return owner->usage; }
void Canvas::clearCache() noexcept { owner->clear(); }

#ifndef _WIN32
std::unique_ptr<TextEngine> systemText() { return {}; }
#endif

} // namespace cosmic::ui
