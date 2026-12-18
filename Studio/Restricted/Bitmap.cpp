#include "Job.hpp"
#include <algorithm>
#include <cmath>

// Worker ABI v1. Decode an uncompressed, opaque 24/32-bit BMP. Area filter
// into an RGBA8 thumbnail, including top-down and padded bottom-up rows.
int wmain(int argc,wchar_t** argv) {
    return job::invoke(argc,argv,[](auto input,auto output,job::Result& result)->DWORD {
        if (input.size()<54 || input[0]!='B' || input[1]!='M') return 2;
        auto get=[&](int pos) {
            std::uint32_t value{};
            std::memcpy(&value,input.data()+pos,4);
            return value;
        };
        const auto start=get(10),dib=get(14),width=get(18),layout=get(26),bpp=layout>>16u;
        const auto signedHeight=static_cast<std::int32_t>(get(22));
        if (dib<40 || dib>124 || start<14+dib || !width || width>8192 ||
            !signedHeight || signedHeight< -8192 || signedHeight>8192 ||
            (layout&0xffff)!=1 || (bpp!=24 && bpp!=32) || get(30)!=0) return 3;
        const unsigned int h=static_cast<unsigned int>(std::abs(signedHeight));
        const auto pixel=bpp/8;
        const auto stride=(width*pixel+3)&~3u;
        if (static_cast<std::uint64_t>(start)+stride*h>input.size()) return 4;
        const auto longest=std::max({width,h,256u});
        const auto xSize=std::max(1u,(width*256u+longest/2)/longest);
        const auto ySize=std::max(1u,(h*256u+longest/2)/longest);
        if (output.size()<xSize*ySize*4) return 5;
        for (unsigned int y=0;y<ySize;++y) for (unsigned int x=0;x<xSize;++x) {
            unsigned int colors[3]{},count=0;
            for (auto v=y*h/ySize;v<(y+1)*h/ySize;++v) {
                const auto row=start+(signedHeight>0 ? h-1-v : v)*stride;
                for (auto u=x*width/xSize;u<(x+1)*width/xSize;++u) {
                    auto offset=row+u*pixel;
                    for (int c=0;c<3;c++) colors[c]+=input[offset+2-c];
                    count++;
                }
            }
            const auto offset=(y*xSize+x)*4;
            if (!count) return 6;
            for (int c=0;c<3;++c) output[offset+c]=static_cast<std::uint8_t>((colors[c]+count/2)/count);
            output[offset+3]=255;
        }
        result.width=xSize;
        result.height=ySize;
        result.bytes=xSize*ySize*4;
        return 0;
    });
}
