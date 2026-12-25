#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <cstdio>
#include <limits>
#include "RayDomainChecks.hpp"

int main() {
    // Execute Slang's CPU translation of the actual traversal helpers.
    using V = Vector<float,4>;
    V rows[2]{};
    GlobalParams_0 buffers{{rows,2}};
    ComputeThreadVaryingInput cell{};
    unsigned tests = 0, errors = 0;
    auto run = [&](V a, V b) {
        rows[0] = a;
        rows[1] = b;
        checkCS_Thread(&cell,nullptr,&buffers);
        ++tests;
        return rows[0];
    };
    auto segment = [&](V a,V b,bool expected) {
        if (run(a,b).w != (expected ? 1.f : 0.f)) {
            std::fprintf(stderr,"Unexpected ray validity in case %u\n",tests);
            ++errors;
        }
    };
    const float inf=std::numeric_limits<float>::infinity(), nan=std::numeric_limits<float>::quiet_NaN();
    segment({0,0,0,0},{1,0,0,inf},true);
    segment({1,1,1,-0.f},{1,0,0,0},true);
    segment({1,2,3,2},{0,1,0,2},true);
    segment({1,2,3,2},{0,1,0,1},false);
    segment({1,2,3,-1},{0,1,0,2},false);
    segment({1,2,3,1},{0,1,0,-2},false);
    segment({1,2,3,0},{0,-0.f,0,1},false);
    for (float v : {nan,inf,-inf}) {
        for (int axis=0;axis<3;++axis) {
            V invalid{1,1,1,0};
            invalid[axis]=v;
            segment(invalid,{1,0,0,1},false);
            invalid.w=1;
            segment({0,0,0,0},invalid,false);
        }
    }
    segment({0,0,0,nan},{1,1,1,1},false);
    segment({0,0,0,0},{1,1,1,nan},false);
    // Extreme unit conversions should preserve the plane direction even
    // when the unscaled squared area underflows or overflows.
    for (int i=-100;i<=100;i+=10) for (int j=-100;j<=100;j+=10) {
        float a=std::ldexp(1.f,i), b=std::ldexp(1.f,j);
        V normal=run({a,2*a,0,0},{0,b,2*b,1});
        double scale=1/std::sqrt(21.);
        if (!(std::abs(normal.x-4*scale)<1e-5 && std::abs(normal.y+2*scale)<1e-5 &&
              std::abs(normal.z-scale)<1e-5 && normal.w==1)) {
            std::fprintf(stderr,"Normal failed at exponents %d and %d\n",i,j);
            ++errors;
        }
        V collapsed=run({a,2*a,0,0},{b,2*b,0,1});
        if (collapsed.x!=0 || collapsed.y!=0 || collapsed.z!=0) ++errors;
    }
    // The cone gradients form the dual of the two edges. Independently
    // scale them to test both aspect ratio and world units. Compare to
    // the analytic solution for edges (1,2,0) and (0,1,2).
    cell.groupID.y=3;
    for (int i=-100;i<=100;i+=10) for (int j=-100;j<=100;j+=10) {
        float a=std::ldexp(1.f,i), b=std::ldexp(1.f,j);
        V gu=run({a,2*a,0,0},{0,b,2*b,1}), gv=rows[1];
        if (!(std::abs(gu.x*a-5./21)<1e-5 && std::abs(gu.y*a-8./21)<1e-5 &&
              std::abs(gu.z*a+4./21)<1e-5 && std::abs(gv.x*b+2./21)<1e-5 &&
              std::abs(gv.y*b-1./21)<1e-5 && std::abs(gv.z*b-10./21)<1e-5)) {
            std::fprintf(stderr,"Ray gradients failed at exponents %d and %d\n",i,j);
            ++errors;
        }
    }

    // A skinned triangle can close to an edge. Reject a relative collapse
    // at every scale but retain ordinary faces even beyond FP32 area range.
    cell.groupID.y=4;
    for (int i=-100;i<=100;i+=2) {
        float a=std::ldexp(1.f,i);
        if (run({a,0,0,0},{0,a,0,1}).z!=1 ||
            run({a,0,0,0},{a,a*1e-8f,0,1}).z!=0 ||
            run({a,0,0,0},{a,0,0,1}).z!=0) ++errors;
    }
    // Address both neighboring texels before either nearest or linear
    // filtering. An index past the edge can alias another packed image.
    cell.groupID.y=1;
    for (float width : {1.f,3.f,1024.f,8192.f,16384.f}) {
        const auto axis=[&](float uv,float edge,float first,float second,float fraction) {
            V got=run({uv,edge,width,0},{});
            if (got.x!=first || got.y!=second || got.z!=fraction) {
                std::fprintf(stderr,"UV addressing failed at %g, edge %g, width %g\n",uv,edge,width);
                ++errors;
            }
        };
        for (float uv : {0.f,inf,-inf,nan}) {
            const float clamp=uv==inf ? width-1 : 0;
            axis(uv,0,width-1,0,.5f);
            axis(uv,1,clamp,clamp,.5f);
            axis(uv,2,0,0,.5f);
        }
        axis(-7,0,width-1,0,.5f);
        axis(-7,1,0,0,.5f);
        axis(-7,2,width-1,width-1,.5f);
        axis(std::numeric_limits<float>::max(),0,width-1,0,.5f);
        axis(std::numeric_limits<float>::max(),1,width-1,width-1,.5f);
    }

    // Mirroring leaves |u| unchanged in the first interval. One FP32
    // step on either side of an 8K boundary must select distinct texels.
    for (float sign:{-1.f,1.f}) for (int i=1;i<8192;++i) {
        const float boundary=float(i)/8192;
        for (float uv:{std::nextafter(boundary,0.f),boundary,std::nextafter(boundary,1.f)}) {
            V got=run({sign*uv,2,8192,0},{});
            if (got.w!=std::floor(uv*8192) || rows[1].x*8192!=got.w+.5f ||
                rows[1].y!=std::clamp(uv,.5f/8192,1-.5f/8192)) {
                if (!errors) std::fprintf(stderr,"Mirrored nearest sample failed at %.9g\n",sign*uv);
                ++errors;
            }
        }
    }

    // Repeat across two signed periods. Check the nearest texel separately
    // from the two linear taps. At the seam, one tap must wrap to zero.
    for (int i=-16384;i<=16384;++i) {
        const float boundary=float(i)/8192;
        const float below=i ? std::nextafter(boundary,-3.f) : -1e-14f;
        const float above=i ? std::nextafter(boundary,3.f) : 1e-14f;
        for (float uv:{below,boundary,above}) {
            V got=run({uv,0,8192,0},{});
            double at=double(uv)*8192;
            int nearest=(int(std::floor(at))%8192+8192)%8192;
            double error=std::remainder(double(got.x)+got.z+.5-at,8192.);
            if (!(got.w==float(nearest) && rows[1].x*8192==got.w+.5f &&
                  rows[1].y==uv-std::trunc(uv) && got.x>=0 && got.x<8192 &&
                  got.y==float((int(got.x)+1)%8192) && got.z>=0 && got.z<1 &&
                  std::abs(error)<=1./2048)) {
                if (!errors) std::fprintf(stderr,"Repeat sampling failed at %.9g\n",uv);
                ++errors;
            }
        }
    }

    // At non-power-of-two extents, a single-precision multiply can
    // round both sides of a boundary onto the same integer. Compute
    // the containing texel independently in double precision.
    for (int w:{3,11,53,1920,8191}) for (int i=1;i<w;++i) {
        const float u=float(i)/float(w);
        for (float sample:{std::nextafter(u,0.f),u,std::nextafter(u,1.f)}) {
            for (float sign:{-1.f,1.f}) for (int mode:{0,1,2}) {
                const float uv=sign*sample;
                const double coordinate=mode==0 ? uv : mode==1 ? std::max(0.f,uv) : std::abs(uv);
                const int nearest=(int(std::floor(coordinate*w))+w)%w;
                const auto got=run({uv,float(mode),float(w),0},{});
                if (got.w!=float(nearest) || rows[1].x!=(float(nearest)+.5f)/float(w)) {
                    if (!errors) std::fprintf(stderr,"Nearest sample failed at %.9g, width %d, edge %d\n",uv,w,mode);
                    ++errors;
                }
            }
        }
    }

    // Match native sampler min/mag choices on a non-square 8K image.
    // The full 14-level chain ends at one texel. At a footprint too
    // large to square, even maximum anisotropy reaches that final level.
    cell.groupID.y=2;
    constexpr float u=1.f/8192, v=1.f/4096;
    const auto sample=[&](V derivatives,unsigned bits,float lod,float taps,float levels,bool point,
                          float stepX=0,float stepY=0) {
        V got=run(derivatives,{8192,4096,14,float(bits)});
        if (!(std::abs(got.x-lod)<1.e-5f && got.y==taps && got.z==levels &&
              got.w==float(point) && rows[1].x==stepX && rows[1].y==stepY)) {
            std::fprintf(stderr,"Native filter failed in case %u (bits %u)\n",tests,bits);
            ++errors;
        }
    };
    sample({8*u,0,0,v},0,0,8,1,false,u,0);
    sample({u,0,0,16*v},0,1,8,1,false,0,2*v);
    sample({6*u,0,0,2*v},0,1,3,1,false,2*u,0);
    for (unsigned filter=0;filter<6;++filter) {
        const bool point=(filter&1)!=0, base=filter==1 || filter==2;
        const bool nearestMip=filter==3 || filter==4;
        const unsigned bits=filter<<5;
        sample({u/2,0,0,v/2},bits|16u,0,1,1,true);
        sample({u/2,0,0,v/2},bits,0,1,1,false);
        sample({3*u,0,0,v},bits|1u,base ? 0.f : nearestMip ? 2.f : std::log2(3.f),
               1,base || nearestMip ? 1.f : 2.f,point);
        for (float huge : {0x1p60f,std::numeric_limits<float>::max(),inf,-inf,nan}) {
            for (int axis=0;axis<4;++axis) {
                V derivatives{u,0,0,v};
                derivatives[axis]=huge;
                sample(derivatives,bits,base ? 0.f : 13.f,1,1,point);
            }
            sample({huge,huge,-huge,huge},bits,base ? 0.f : 13.f,1,1,point);
        }
    }
    std::printf("%u ray and texture domain cases, %u errors\n",tests,errors);
    return errors ? 1 : 0;
}
