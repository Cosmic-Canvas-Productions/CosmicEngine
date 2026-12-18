#pragma once

// Portable UI layout ABI v1. A validated preorder stream describes a retained
// tree. Layout is allocation free, including the grid and overlay paths.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace cosmic::ui::portable {
struct Box { float x, y, w, h; };
struct Element {
    int32_t end, flow, columns, flags;
    float x, y, width, height, rw, rh, ax, ay, px, py;
    float minW, minH, maxW, maxH, padding, margin, gap, grow, aspect;
};
struct Region { Box area, clip; };
static_assert(sizeof(Element) == 92 && sizeof(Region) == 32);
constexpr int overlay = 1, clip = 2, focus = 4;
constexpr int row = 1, column = 2, grid = 3;

inline float positive(float value) { return std::max(0.f, value); }
inline Box inset(Box b, float edge) {
    return {b.x+edge, b.y+edge, positive(b.w-2*edge), positive(b.h-2*edge)};
}
inline Box intersect(Box a, Box b) {
    const float x=std::max(a.x,b.x), y=std::max(a.y,b.y);
    return {x, y, positive(std::min(a.x+a.w,b.x+b.w)-x),positive(std::min(a.y+a.h,b.y+b.h)-y)};
}
inline float extent(float fixed, float ratio, float low, float high, float available) {
    return std::clamp(fixed>0 ? fixed : ratio>0 ? ratio*available : available, low, high);
}
inline void arrange(const Element* nodes, Region* out, int index, int limit) {
    const Element& parent=nodes[index];
    const Box bounds=out[index].area;
    const Box area=inset(bounds,parent.padding);
    const Box cut=(parent.flags&clip) ? intersect(out[index].clip, bounds) : out[index].clip;
    const bool horizontal=parent.flow==row;
    const bool linear=horizontal || parent.flow==column;
    int count=0;
    float fixed=0, weight=0;
    for (int i=index+1; i<limit; i=nodes[i].end) {
        const auto& child=nodes[i];
        if ((child.flags&overlay)==0) {
            ++count;
            if (linear) {
                if (child.grow>0) weight+=child.grow;
                else fixed+=horizontal
                    ? extent(child.width,child.rw,child.minW,child.maxW,positive(area.w-2*child.margin))
                    : extent(child.height,child.rh,child.minH,child.maxH,positive(area.h-2*child.margin));
                fixed+=2*child.margin;
            }
        }
    }
    const float step=weight>0 ? positive((horizontal ? area.w : area.h)-fixed-
        parent.gap*static_cast<float>(std::max(0,count-1)))/weight : 0;
    const int cols=parent.columns;
    const int rows=std::max(1,(count+cols-1)/cols);
    const float cellW=positive(area.w-parent.gap*static_cast<float>(cols-1))/static_cast<float>(cols);
    const float cellH=positive(area.h-parent.gap*static_cast<float>(rows-1))/static_cast<float>(rows);
    float cursor=0;
    int number=0;
    for (int i=index+1; i<limit; i=nodes[i].end) {
        const Element& child=nodes[i];
        Box slot=area;
        const bool inFlow=(child.flags&overlay)==0;
        if (inFlow && parent.flow==grid) {
            slot={area.x+static_cast<float>(number%cols)*(cellW+parent.gap),
                  area.y+static_cast<float>(number/cols)*(cellH+parent.gap),cellW,cellH};
            ++number;
        }
        slot=inset(slot,child.margin);
        float w=extent(child.width,child.rw,child.minW,child.maxW,slot.w);
        float h=extent(child.height,child.rh,child.minH,child.maxH,slot.h);
        if (inFlow && linear) {
            if (horizontal) {
                if (child.grow>0) w=std::clamp(step*child.grow,child.minW,child.maxW);
                slot.x+=cursor; slot.w=w;
                cursor+=w+2*child.margin+parent.gap;
            } else {
                if (child.grow>0) h=std::clamp(step*child.grow,child.minH,child.maxH);
                slot.y+=cursor; slot.h=h;
                cursor+=h+2*child.margin+parent.gap;
            }
        }
        if (child.aspect>0) {
            w=std::min(w,h*child.aspect);
            h=w/child.aspect;
        }
        out[i]={{slot.x+child.x+slot.w*child.ax-w*child.px,
                 slot.y+child.y+slot.h*child.ay-h*child.py,w,h},cut};
        if (i+1<child.end) arrange(nodes,out,i,child.end);
    }
}
inline bool contains(const Box& box,float x,float y) {
    return x>=box.x && x<box.x+box.w && y>=box.y && y<box.y+box.h;
}

// Mirror the authored v1 placement domain. A malformed native row must
// fail before the caller's previous layout is touched.
inline bool valid(const Element& n) {
    const auto size = [](float f) {return f>=0 && f<=32768;};
    const auto unit = [](float f) {return f>=0 && f<=1;};
    return size(std::abs(n.x)) && size(std::abs(n.y)) && size(n.width) && size(n.height) &&
           unit(n.rw) && unit(n.rh) && unit(n.ax) && unit(n.ay) && unit(n.px) && unit(n.py) &&
           !(n.width>0 && n.rw>0) && !(n.height>0 && n.rh>0) &&
           size(n.minW) && size(n.minH) && size(n.maxW) && size(n.maxH) &&
           n.maxW>=n.minW && n.maxH>=n.minH && size(n.padding) && size(n.margin) &&
           size(n.gap) && size(n.grow) && size(n.aspect);
}

// No memory or C++ objects are retained past the call. Validate structure
// before following an index, even for malformed callers outside .NET.
inline int layout(const Element* nodes, int length, Box area, Region* result) {
    if (!nodes || !result || length<1 || length>2048 || nodes[0].end!=length ||
        !(area.w>0 && area.h>0 && std::isfinite(area.x) && std::isfinite(area.y) &&
          std::isfinite(area.w) && std::isfinite(area.h))) return 0;
    int ends[32]{}, depth=0;
    for (int i=0; i<length; ++i) {
        while (depth>0 && i==ends[depth-1]) --depth;
        const Element& n=nodes[i];
        if (depth>=32 || n.end<=i || n.end>(depth==0 ? length : ends[depth-1]) ||
            n.columns<1 || n.columns>2048 || n.flow<0 || n.flow>grid ||
            (n.flags & ~(overlay|clip|focus))!=0 || !valid(n)) return 0;
        ends[depth++]=n.end;
    }
    result[0]={area,area};
    arrange(nodes,result,0,length);
    return 1;
}

// Pointer order is the reverse of drawing. Tab and controller use authored
// order and skip controls that are completely outside their ancestor clip.
inline int target(const Element* nodes,const Region* out,int length,
                  int direction,int current,float x,float y) {
    if (!nodes || !out || length<1 || length>2048 || current < -1 || current>=length ||
        direction < -1 || direction>1) return -1;
    int i=current<0 && direction<0 ? 0 : current;
    for (int j=0; j<length; ++j) {
        i=direction==0 ? length-1-j : (i+direction+length)%length;
        if ((nodes[i].flags&focus)==0) continue;
        const Box box=intersect(out[i].area,out[i].clip);
        if (direction==0 ? contains(box,x,y) : (box.w>0 && box.h>0)) return i;
    }
    return -1;
}

} // namespace cosmic::ui::portable
