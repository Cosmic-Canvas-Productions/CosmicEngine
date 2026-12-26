#include "ContentFixture.hpp"
#include "Content/TextureFixture.hpp"
#include <Content/Images.h>
#include <Content/ExpressionColor.h>
#include <Core/Diagnostics.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <future>
#include <iostream>

namespace {
using namespace content_test;
using namespace texture_fixture;
using Bytes=std::span<const uint8_t>;

void compare(Bytes bytes,Bytes expected) {
    using namespace cc::detail;
    check(textureExtent(bytes,{})==std::pair{8u,4u} && !wideImage(bytes) && hasTransparentPixels(bytes),
          "Incorrect compressed image metadata");
    std::array<uint8_t,172> chain{};
    nativeMipChain(bytes,8,4,true,true,{},chain);
    check(std::equal(expected.begin(),expected.end(),chain.begin()),"Reference texels or mip chain changed");
    cosmic::TrackingResource scratch(4*1024*1024);
    std::array<uint16_t,128> native{};
    decodeTexture16(bytes,native,8,4,true,true,scratch,{});
    for (size_t i=0;i<native.size();++i)
        check(native[i]==257*uint16_t(expected[i]),"Compressed source lost a component during expansion");
    if (expected.size()==chain.size()) {
        // Equal two-axis reduction should use the authored 4x2 mip.
        std::array<uint16_t,32> reduced{};
        decodeTexture16(bytes,reduced,4,2,true,true,scratch,{});
        for (size_t i=0;i<reduced.size();++i)
            check(reduced[i]==257*uint16_t(expected[128+i]),"Working image ignored authored mip texels");
    }
    check(!scratch.stats().bytes,"Compressed decoder retained scratch memory");
}

struct Encoding { const char* extension; const char* mime; };
constexpr Encoding ktx{"KHR_texture_basisu","image/ktx2"},webp{"EXT_texture_webp","image/webp"},
                   dds{"MSFT_texture_dds","image/vnd-ms.dds"};

std::string document(Encoding codec,bool fallback=false) {
    const std::string ext=codec.extension;
    auto header="\"extensionsUsed\":[\""+ext+"\"],";
    if (!fallback) header+="\"extensionsRequired\":[\""+ext+"\"],";
    auto doc=change(model(),"\"asset\":",header+"\"asset\":");
    auto texture="{\"extensions\":{\""+ext+"\":{\"source\":0}}";
    if (fallback) texture+=",\"source\":3";
    doc=change(doc,R"({"source":0})",texture+"}");
    if (fallback) doc=change(doc,"],\n \"buffers\":",
                              ",{\"uri\":\"Unselected.png\"}],\n \"buffers\":");
    return doc;
}

void verify(const cc::Library& lib,Bytes expected) {
    check(lib.warnings().empty(),"Unexpected compressed image fallback");
    const auto& original=lib.material(1)->data->native.maps[0];
    check(original.width==8 && original.height==4 &&
          std::ranges::equal(original.encoded,expected),"Compressed source changed on import");
}

void reopen(Fixture& f,const cc::LibraryPtr& source,Bytes expected) {
    verify(*source,expected);
    source->saveNew(f.pack);
    const auto packed=cc::Library::open(f.pack);
    verify(*packed,expected);
    const auto cold=cc::Library::open(f.recipe);
    verify(*cold,expected);
    check(cold->digest()==source->digest() && packed->digest()==source->digest(),
          "Reopened compressed texture changed the library");
}

void external(Encoding codec,bool fallback,Bytes first,Bytes second) {
    Fixture f;
    write(f.original,document(codec,fallback));
    // The dependency extension is deliberately misleading.
    write(f.root/f.texture,image(first));
    const auto lib=f.create();
    reopen(f,lib,first);
    check(!fs::exists(f.source/"Unselected.png") && read(f.root/f.texture)==image(first),
          "Import followed an unselected fallback URI or changed the source");
    write(f.source/f.texture,image(second));
    const auto next=cc::Library::open(f.recipe,lib);
    verify(*next,second);
    verify(*lib,first);
    check(next->digest()!=lib->digest(),"Compressed dependency change did not invalidate the layer");
    write(f.source/f.texture,image(first.first(first.size()-1)));
    reject([&]{ cc::Library::open(f.recipe,next); });
    verify(*next,second);
    write(f.source/f.texture,image(blue));
    reject([&]{ cc::Library::open(f.recipe,next); });
}

void embedded(Encoding codec,Bytes data) {
    Fixture f;
    auto bin=shape()+image(data);
    auto doc=change(document(codec),R"({"uri":"Tex%20%C3%A9.png"})",
                    std::string(R"({"bufferView":2,"mimeType":")")+codec.mime+"\"}");
    doc=change(doc,R"("uri":"Shape.bin","byteLength":76)",R"("byteLength":)"+std::to_string(bin.size()));
    doc=change(doc,R"("byteLength":12}])",R"("byteLength":12},{"buffer":0,"byteOffset":76,"byteLength":)"+
               std::to_string(data.size())+"}]");
    const auto source=f.root/"Shapes.glb";
    write(source,glb(doc,bin));
    reopen(f,cc::createProject(source,f.directory,f.options),data);
}

std::string base64(Bytes bytes) {
    constexpr auto table="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result;
    uint32_t bits{},available{};
    for (auto byte:bytes) {
        bits=(bits<<8)|byte;
        available+=8;
        while (available>=6) {
            available-=6;
            result+=table[(bits>>available)&63];
        }
    }
    if (available) result+=table[(bits<<(6-available))&63];
    while (result.size()%4) result+='=';
    return result;
}

void uri(Encoding codec,Bytes data) {
    Fixture f;
    write(f.original,change(document(codec),"Tex%20%C3%A9.png",
                            std::string("data:")+codec.mime+";base64,"+base64(data)));
    reopen(f,f.create(),data);
}

void identity(Encoding codec) {
    // Identical primitive definitions force the binding key to consult
    // material identity, including the selected extension's image.
    auto keys=[&](bool reverse) {
        auto doc=document(codec);
        doc=change(doc,"\"name\":\"Gold\"","\"name\":\"Tile\",\"normalTexture\":{\"index\":1}");
        doc=change(doc,"\"indices\":3","\"indices\":2");
        if (reverse) {
            doc=change(doc,"\"source\":0","\"source\":3");
            doc=change(doc,"\"source\":1","\"source\":0");
            doc=change(doc,"\"source\":3","\"source\":1");
            const auto begin=doc.find(R"({"uri":"Tex%20%C3%A9.png"})");
            auto end=doc.find('}',begin)+1;
            const auto second=doc.find('{',end),tail=doc.find('}',second)+1;
            doc.replace(begin,tail-begin,doc.substr(second,tail-second)+","+doc.substr(begin,end-begin));
        }
        std::array<char,64> meshes{};
        std::array<char,128> materials{};
        cc::inspectBindings({reinterpret_cast<const uint8_t*>(doc.data()),doc.size()},meshes,materials);
        return materials;
    };
    check(keys(false)==keys(true),"Equivalent compressed image order changed material identity");
}

void channels() {
    // Change only the DFD semantics. The source blocks have independent
    // values in G and A, so a misplaced second scalar cannot pass.
    const auto validate=[](auto data,Bytes expected,uint8_t primary,bool twoSlices,bool secondInAlpha) {
        uint32_t dfd{};
        std::memcpy(&dfd,data.data()+48,sizeof(dfd));
        data.at(dfd+14)=1; // Linear transfer for scalar channels.
        data.at(dfd+31)=primary;
        if (twoSlices) data.at(dfd+47)=4; // ETC1S_GGG.
        std::array<uint8_t,172> chain{};
        cc::detail::nativeMipChain(data,8,4,false,false,{},chain);
        for (size_t i=0;i<chain.size();i+=4)
            check(chain[i]==expected[i] && chain[i+1]==expected[i+(secondInAlpha ? 3 : 1)] && chain[i+3]==255,
                  "Two-channel Basis texture mixed up green or opacity");
        check(!cc::detail::hasTransparentPixels(data),"A separate scalar channel triggered transparency");
    };
    validate(etc,etcPixels,3,true,true);       // ETC1S_RRR + GGG
    validate(uastc,uastcPixels,6,false,false); // UASTC_RG
    validate(zstd,uastcPixels,5,false,true);   // UASTC_RRRG
}

void opacity() {
    // Both VP8L hints are valid regardless of actual transparency.
    auto noHint=lossless;
    noHint[24]&=0xef;
    compare(noHint,losslessPixels);
    constexpr std::array<uint8_t,38> opaqueHint{
        82,73,70,70,30,0,0,0,87,69,66,80,86,80,56,76,17,0,0,0,47,7,192,0,16,
        7,208,150,70,212,171,255,129,136,232,127,0,0};
    check(!cc::detail::hasTransparentPixels(opaqueHint),"A VP8L hint alone enabled blending");
    // cwebp -lossless -exact retains RGB even under completely clear
    // texels. The covered mip filter must keep those colors out of solid edges.
    constexpr std::array<uint8_t,42> hidden{
        82,73,70,70,34,0,0,0,87,69,66,80,86,80,56,76,22,0,0,0,47,7,192,0,16,
        15,112,222,238,131,196,255,165,117,255,3,15,125,136,232,127,0};
    std::array<uint8_t,172> filtered{};
    cc::detail::nativeMipChain(hidden,8,4,true,true,{},filtered);
    check(filtered[0]==17 && filtered[1]==153 && filtered[2]==220 && filtered[3]==0,
          "WebP discarded hidden color on import");
    check(filtered[168]==32 && filtered[169]==188 && filtered[170]==47 && filtered[171]==128,
          "Hidden WebP color leaked into a minified cutout");

    // Each of the last five blocks is one 4x4 UASTC block. Copy the
    // opaque block over the base, then over successively smaller mips.
    auto painted=uastc;
    auto expected=uastcPixels;
    const auto replace=[&](size_t block) {
        std::copy_n(uastc.end()-16,16,painted.end()-std::ptrdiff_t(16*block));
    };
    replace(2);
    for (size_t y=0;y<4;++y)
        std::copy_n(uastcPixels.begin()+16,16,expected.begin()+std::ptrdiff_t(y*32));
    compare(painted,expected);
    replace(3);
    replace(4);
    check(cc::detail::hasTransparentPixels(painted),"Lost authored transparency in the last mip");
    replace(5);
    check(!cc::detail::hasTransparentPixels(painted),"An opaque mip chain enabled blending");
}

void partialPyramid() {
    // Keep only the 8x4 and 4x2 levels. The second level is visibly
    // different from a box reduction of the base. Missing levels must
    // derive from that authored level, with no change to the original.
    std::array<uint8_t,256> data{};
    std::copy_n(uastc.begin(),128,data.begin());
    std::copy_n(uastc.begin()+176,80,data.begin()+128);
    std::copy_n(uastc.begin()+288,48,data.begin()+208);
    data[40]=2;
    data[48]=128;
    data[56]=172;
    data[80]=224;  data[81]=0;
    data[104]=208; data[105]=0;
    std::array<uint8_t,172> chain{};
    cc::detail::nativeMipChain(data,8,4,true,true,{},chain);
    check(std::equal(chain.begin(),chain.begin()+160,uastcPixels.begin()) &&
          std::equal(chain.begin()+160,chain.begin()+164,uastcPixels.begin()+128) &&
          std::equal(chain.begin()+164,chain.begin()+168,uastcPixels.begin()+136),
          "The generated KTX2 tail ignored the last authored level");
    uri(ktx,data);
}

// Replace the fixture's writer field with one metadata entry and a short
// unrelated key. Keep the payload and all level offsets unchanged.
auto metadata(auto data,std::string_view key,std::string_view value,bool terminated=true) {
    uint32_t at{},size{};
    std::memcpy(&at,data.data()+56,4);
    std::memcpy(&size,data.data()+60,4);
    const uint32_t count=uint32_t(key.size()+1+value.size()+terminated);
    const uint32_t next=(count+7u)&~3u;
    check(at+size<=data.size() && next+8<=size,"Incorrect KTX2 metadata fixture");
    auto* out=data.data()+at;
    std::fill_n(out,size,0);
    std::memcpy(out,&count,4);
    std::memcpy(out+4,key.data(),key.size());
    std::memcpy(out+5+key.size(),value.data(),value.size());
    const uint32_t extra=size-next-4;
    std::memcpy(out+next,&extra,4);
    out[next+4]='x';
    return data;
}

void descriptions() {
    const auto test=[](auto data,Bytes expected) {
        compare(metadata(data,"KTXorientation","rd"),expected);
        compare(metadata(data,"KTXswizzle","rgba"),expected);
        compare(metadata(data,"KTXorientation","rd",false),expected);
        const auto invalid=[](Bytes bytes) { reject([&]{ cc::detail::textureExtent(bytes,{}); }); };
        invalid(metadata(data,"KTXorientation","ru"));
        invalid(metadata(data,"KTXswizzle","bgra"));
        invalid(metadata(data,"KTXorientation",std::string_view{"rd\0",3}));
        uint32_t dfd{};
        std::memcpy(&dfd,data.data()+48,4);
        auto wrong=data;
        wrong.at(dfd+15)=1; // Premultiplied alpha.
        invalid(wrong);
        wrong=data;
        wrong.at(dfd+16)=7; // A purported 8x4 block.
        invalid(wrong);
        wrong=data;
        wrong.at(dfd+31)=9; // Unknown channel ID would lose authored opacity.
        invalid(wrong);
    };
    test(etc,etcPixels);
    test(uastc,uastcPixels);
    test(zstd,uastcPixels);
    embedded(ktx,metadata(zstd,"KTXswizzle","rgba"));
    external(ktx,true,metadata(etc,"KTXorientation","rd"),metadata(uastc,"KTXswizzle","rgba"));
}

void alternatives(bool webpRequired) {
    // When both alternatives are present, an exclusively required codec
    // wins over the default. Absent sidecars exercise dependency selection.
    auto doc=change(model(),R"("asset":)",std::string(R"("extensionsUsed":["KHR_texture_basisu","EXT_texture_webp"],)")+
                    (webpRequired ? R"("extensionsRequired":["EXT_texture_webp"],)" : "")+R"("asset":)");
    doc=change(doc,R"({"source":0})",std::string(R"({"source":3,"extensions":{"KHR_texture_basisu":{"source":)")+
               (webpRequired ? "4" : "0")+R"(},"EXT_texture_webp":{"source":)"+(webpRequired ? "0" : "4")+"}}}");
    doc=change(doc,"],\n \"buffers\":",R"(,{"uri":"Missing.png"},{"uri":"Other.image"})"
               "],\n \"buffers\":");
    Fixture f;
    const auto selected=webpRequired ? Bytes{lossless} : Bytes{zstd};
    write(f.original,doc);
    write(f.root/f.texture,image(selected));
    reopen(f,f.create(),selected);
}

namespace dds_test {
using File=std::vector<uint8_t>;
using Texel=std::array<uint8_t,4>;
void put(File& bytes,size_t offset,uint32_t value) {
    check(offset+4<=bytes.size(),"Invalid DDS fixture offset");
    std::memcpy(bytes.data()+offset,&value,4);
}

constexpr uint32_t tag(const char (&value)[5]) {
    return uint32_t(value[0])|(uint32_t(value[1])<<8)|(uint32_t(value[2])<<16)|(uint32_t(value[3])<<24);
}

File header(uint32_t w,uint32_t h,uint32_t levels,uint32_t format,uint32_t pitch=0) {
    const bool extended=format>0 && format<128;
    File bytes(extended ? 148 : 128);
    put(bytes,0,tag("DDS "));
    put(bytes,4,124);
    put(bytes,8,0x1007|(levels>1 ? 0x20000u : 0u)|(pitch ? 8u : 0u));
    put(bytes,12,h);
    put(bytes,16,w);
    put(bytes,20,pitch);
    put(bytes,28,levels);
    put(bytes,76,32);
    put(bytes,80,format ? 4 : 0x41);
    put(bytes,84,extended ? tag("DX10") : format);
    put(bytes,108,levels>1 ? 0x401008 : 0x1000);
    if (extended) {
        put(bytes,128,format);
        put(bytes,132,3);
        put(bytes,140,1);
    } else if (!format) {
        put(bytes,88,32);
        put(bytes,92,0xff0000);
        put(bytes,96,0xff00);
        put(bytes,100,0xff);
        put(bytes,104,0xff000000);
    }
    return bytes;
}

// Hand-painted non-square levels. The final pixel does not equal the
// average of the base. Both BGRA swizzle and tail regeneration are visible.
File pyramid(bool compressed,File& expected) {
    auto bytes=header(8,4,4,compressed ? 78u : 0u,compressed ? 0 : 32);
    constexpr Texel paint[]={{255,0,0,255},{0,255,0,73},{0,0,255,7},{255,255,255,178}};
    constexpr uint16_t rgb[]={0xf800,0x7e0,0x1f,0xffff};
    expected.clear();
    for (unsigned mip=0;mip<4;++mip) {
        auto [r,g,b,a]=paint[mip];
        const auto count=(8u>>mip)*std::max(1u,4u>>mip);
        for (unsigned i=0;i<count;++i) {
            expected.insert(expected.end(),{r,g,b,a});
            if (!compressed) bytes.insert(bytes.end(),{b,g,r,a});
        }
        if (compressed) for (unsigned block=0;block<(mip ? 1u : 2u);++block)
            bytes.insert(bytes.end(),{a,0,0,0,0,0,0,0,uint8_t(rgb[mip]),uint8_t(rgb[mip]>>8),0,0,0,0,0,0});
    }
    return bytes;
}

void blocks() {
    using namespace cc::detail;
    const auto pixel=[](uint32_t code,std::initializer_list<uint8_t> raw,Texel expected) {
        auto bytes=header(1,1,1,code);
        bytes.insert(bytes.end(),raw.begin(),raw.end());
        Texel actual{};
        decodeTexture(bytes,actual,1,true,true,*std::pmr::new_delete_resource(),{});
        check(actual==expected,"DDS block changed RGB, data channels or alpha");
    };
    pixel(tag("DXT1"),{0,0,255,255,3,0,0,0},{0,0,0,0});
    pixel(tag("DXT3"),{7,0,0,0,0,0,0,0,0,0,255,255,3,0,0,0},{170,170,170,119});
    pixel(tag("DXT5"),{78,255,0,0,0,0,0,0,31,0,0,0,0,0,0,0},{0,0,255,78});
    pixel(tag("ATI1"),{197,0,0,0,0,0,0,0},{197,0,0,255});
    pixel(tag("ATI2"),{64,0,0,0,0,0,0,0,160,0,0,0,0,0,0,0},{64,160,0,255});
    // Two BC7 blocks, one mode-6 endpoint pair and one reserved (zero)
    // mode. Both the right and bottom edges clip to non-block dimensions.
    auto data=header(5,3,1,99);
    data.resize(148+32);
    data[148]=64;
    constexpr Texel rgba{66,120,190,228};
    unsigned cursor=7;
    for (auto channel:rgba) for (int end=0;end<2;++end)
        for (unsigned bit=1;bit<8;++bit,++cursor)
            data[148+cursor/8]|=uint8_t(((channel>>bit)&1)<<(cursor%8));
    std::array<Texel,18> decoded{};
    nativeMipChain(data,5,3,true,false,{},{reinterpret_cast<uint8_t*>(decoded.data()),sizeof(decoded)});
    for (size_t i=0;i<15;++i)
        check(decoded[i]==(i%5==4 ? Texel{} : rgba),"BC7 mode, edge or reserved block decoding changed");
}

void precision() {
    using namespace cc::detail;
    const auto decode=[](const File& data,std::array<uint16_t,4> expected) {
        check(wideImage(data),"DDS precision lost");
        std::array<uint16_t,4> actual{};
        decodeTexture16(data,actual,1,1,false,false,*std::pmr::new_delete_resource(),{});
        check(actual==expected,"DDS high-precision texel changed");
    };
    auto wide=header(1,1,1,11,8);
    wide.insert(wide.end(),{1,1,2,1,3,1,254,255});
    decode(wide,{257,258,259,65534});
    check(hasTransparentPixels(wide),"DDS alpha lost its low byte");
    auto ten=header(1,1,1,24,4);
    ten.resize(152);
    put(ten,148,1u|(2u<<10)|(1023u<<20)|(2u<<30));
    decode(ten,{64,128,65535,43690});
    auto premul=header(1,1,1,28,4);
    put(premul,144,2);
    premul.insert(premul.end(),{24,36,72,72});
    decode(premul,{21845,32768,65535,18504});
    put(premul,144,3);
    Texel opaque{};
    nativeMipChain(premul,1,1,false,false,{},opaque);
    check(!hasTransparentPixels(premul) && opaque==Texel{24,36,72,255},"Opaque DDS alpha was sampled");
    auto dxt=header(1,1,1,tag("DXT4"));
    dxt.insert(dxt.end(),{132,0,0,0,0,0,0,0,0,128,0,0,0,0,0,0});
    decode(dxt,{65535,0,0,33924});
}

void scalarComponents() {
    using namespace cc::detail;
    const auto sample=[](const File& data,ImageComponent component,Texel expected) {
        const auto info=imageLayout(data);
        check(info.single==component && !info.redGreen,"Lost scalar DDS layout");
        Texel actual{};
        decodeTexture(data,actual,1,false,false,*std::pmr::new_delete_resource(),{});
        check(actual==expected,"Scalar DDS inference changed raw channels");
    };
    // Interchange scalar selection must leave native glTF samples alone.
    auto alpha=header(1,1,1,0,1);
    put(alpha,80,2); // DDPF_ALPHA
    put(alpha,88,8);
    for (unsigned i:{92u,96u,100u}) put(alpha,i,0);
    put(alpha,104,255);
    alpha.push_back(195);
    sample(alpha,ImageComponent::Alpha,{0,0,0,195});
    auto bc4=header(1,1,1,tag("ATI1"));
    bc4.insert(bc4.end(),{195,0,0,0,0,0,0,0});
    sample(bc4,ImageComponent::Red,{195,0,0,255});
    auto gray=header(1,1,1,0,1);
    put(gray,80,0x20000); // DDPF_LUMINANCE
    put(gray,88,8);
    put(gray,92,255);
    for (unsigned i:{96u,100u,104u}) put(gray,i,0);
    gray.push_back(195);
    sample(gray,ImageComponent::Unspecified,{195,195,195,255});
}

void blockInterpolants() {
    using namespace cc::detail;
    // Both endpoint orderings, all selectors and clipped blocks. Sub-byte
    // variation must survive even at a 1x1 authored level.
    constexpr uint16_t descending[]{257,0,220,184,147,110,73,37};
    constexpr uint16_t ascending[]{0,514,103,206,308,411,0,65535};
    for (unsigned format:{80u,83u}) {
        auto data=header(5,3,3,format);
        for (unsigned block=0;block<4;++block) {
            for (unsigned channel=0;channel<(format==83 ? 2u : 1u);++channel) {
                uint64_t bits=channel ? 0x0200u : 0x0001u;
                for (unsigned i=0;i<16;++i)
                    bits|=uint64_t((i+block+channel)&7u)<<(16+3*i);
                for (unsigned i=0;i<8;++i) data.push_back(uint8_t(bits>>(8*i)));
            }
        }
        check(wideImage(data),"BC4 or BC5 interpolants reduced to bytes");
        std::array<uint16_t,18*4> result{};
        nativeMipChain(data,5,3,false,false,{},{reinterpret_cast<uint8_t*>(result.data()),sizeof(result)});
        for (unsigned i=0;i<18;++i) {
            const auto select=i<15 ? (i%5<4 ? i%5+4*(i/5) : 1+4*(i/5)) :
                                     (i<17 ? i-15+2 : 3);
            check(result[4*i]==descending[select&7u] &&
                  result[4*i+1]==(format==83 ? ascending[(select+1)&7u] : 0) &&
                  result[4*i+2]==0 && result[4*i+3]==65535,
                  "BC4 or BC5 interpolant changed");
        }
    }
}

void pairedNormals() {
    using namespace cc::detail;
    auto pair=header(8,4,2,83); // BC5_UNORM
    for (unsigned block=0;block<3;++block) {
        const auto x=uint8_t(block<2 ? 128 : 204);
        pair.insert(pair.end(),{x,0,0,0,0,0,0,0,128,0,0,0,0,0,0,0});
    }
    check(imageLayout(pair).redGreen && wideImage(pair),"Two-channel DDS layout was lost");
    std::array<uint16_t,172> raw{},normal{};
    nativeMipChain(pair,8,4,false,false,{},{reinterpret_cast<uint8_t*>(raw.data()),sizeof(raw)});
    nativeMipChain(pair,8,4,false,false,{},{reinterpret_cast<uint8_t*>(normal.data()),sizeof(normal)},true);
    check(raw[2]==0 && raw[130]==0 && normal[2]==65534 && normal[130]==58981 &&
          normal[0]==128*257 && normal[128]==204*257,"BC5 normal Z or authored normal mip changed");
    auto precise=header(1,1,1,35,4); // R16G16_UNORM
    precise.insert(precise.end(),{0,128,1,128});
    std::array<uint16_t,4> sample{};
    decodeTexture16(precise,sample,1,1,false,false,*std::pmr::new_delete_resource(),{},{},{},true);
    check(sample==std::array<uint16_t,4>{32768,32769,65535,65535},"16-bit normal components changed");
    // Sharing a DDS across color, surface and normal inputs must not
    // allow the linear-channel filter cache to mix their interpretations.
    Fixture f;
    auto doc=change(document(dds),R"("normalTexture":{"index":2})",R"("normalTexture":{"index":0})");
    doc=change(doc,R"("metallicRoughnessTexture":{"index":1})",R"("metallicRoughnessTexture":{"index":0})");
    write(f.original,doc);
    write(f.root/f.texture,image(pair));
    const auto library=f.create();
    const auto& pixels=*library->material(1)->data;
    check(pixels.surface[0]==128 && pixels.surface[1]==127 && pixels.surface[2]==64 && pixels.surface[3]==0,
          "DDS normal reconstruction interfered with scalar channels");
    check(library->stats().imagesDecoded==3,"BC5 did not use independent color, scalar and normal filters");
    reopen(f,library,pair);
    File expected;
    const auto full=pyramid(false,expected);
    write(f.source/f.texture,image(full));
    const auto next=cc::Library::open(f.recipe,library);
    check(next->stats().imagesDecoded==2,"A four-channel DDS repeated the linear filter for its normal map");
    verify(*next,full);
}

void floatingMaps() {
    using namespace cc::detail;
    using cosmic::FloatTexture;
    auto& scratch=*std::pmr::new_delete_resource();
    const auto bytes=[](auto& values) {
        return std::span<uint8_t>(reinterpret_cast<uint8_t*>(values.data()),sizeof(values));
    };
    const auto half=[](File& data,std::array<uint16_t,4> sample) {
        for (auto v:sample) data.insert(data.end(),{uint8_t(v),uint8_t(v>>8)});
    };
    // Include a subnormal, negative zero and a deliberately independent
    // 1x1 tail. The DX10 color slot still supplies linear HDR radiance.
    auto hdr=header(2,1,2,10,16);
    half(hdr,{0xc400,0x3800,0x7bff,0x3c00});
    half(hdr,{0x0001,0x8000,0x3400,0x3c00});
    half(hdr,{0x4000,0xb800,0x3400,0x3800});
    std::array<uint16_t,12> raw{};
    nativeMipChain(hdr,2,1,true,true,{},bytes(raw));
    check(std::ranges::equal(bytes(raw),Bytes(hdr).subspan(148)) &&
          imageLayout(hdr).floating==FloatTexture::Rgba16 && hasTransparentPixels(hdr),
          "RGBA16F authored levels or opacity changed");
    std::array<float,8> values{};
    decodeTextureFloat(hdr,values,2,1,true,true,scratch,{});
    check(values==std::array<float,8>{-4,.5f,65504,1,0x1p-24f,-0.f,.25f,1} && std::signbit(values[5]),
          "RGBA16F gamma, sign, denormal or range changed");
    // Cover every finite half value, including all subnormals and both zeros.
    auto gamut=header(128,128,1,10,1024);
    auto pattern=[](unsigned i) {return (i&0x7c00)==0x7c00 ? 0u : i;};
    std::vector<float> expanded(65536);
    for (unsigned i=0;i<expanded.size();++i) {
        const auto v=pattern(i);
        gamut.insert(gamut.end(),{uint8_t(v),uint8_t(v>>8)});
    }
    decodeTextureFloat(gamut,expanded,128,128,true,true,scratch,{});
    for (unsigned i=0;i<expanded.size();++i) {
        const auto v=pattern(i);
        const int e=(v>>10)&31;
        const auto magnitude=std::ldexp(float((v&1023)+(e ? 1024 : 0)),std::max(1,e)-25);
        check(std::abs(expanded[i])==magnitude && std::signbit(expanded[i])==bool(v&0x8000),
              "Finite binary16 value did not expand exactly");
    }
    std::array<float,4> low{};
    // Force isotropic mip selection on this single-row image.
    cosmic::TextureSampler mip;
    mip.bits=uint32_t(cosmic::TextureSampler::Min::NearestMipNearest)<<5;
    decodeTextureFloat(hdr,low,1,1,true,true,scratch,{},mip);
    check(low==std::array<float,4>{2,-.5f,.25f,.5f},"Authored HDR mip was regenerated or quantized");
    auto opaque=hdr;
    put(opaque,144,3);
    nativeMipChain(opaque,2,1,true,true,{},bytes(raw));
    check(raw.back()==0x3c00 && !hasTransparentPixels(opaque),"RGBA16F opaque alpha mode changed");
    put(hdr,144,2);
    std::array<float,12> straight{};
    nativeMipChain(hdr,2,1,true,true,{},bytes(straight));
    check(imageLayout(hdr).floating==FloatTexture::Rgba32 &&
          std::ranges::equal(std::span(straight).last(4),std::array<float,4>{4,-1,.5f,.5f}),
          "Premultiplied RGBA16F lost straight, extended-range color");
    // Computed graph images use float storage so a signed BC5 interpolant
    // or an operation beyond half range survives publication without rounding.
    auto generated=header(2,1,1,2,32);
    constexpr std::array<float,8> computed{65536,-64.f/127,.125f,1,0x1p-30f,32.f/127,-2,.5f};
    generated.resize(148+sizeof(computed));
    std::memcpy(generated.data()+148,computed.data(),sizeof(computed));
    decodeTextureFloat(generated,values,2,1,true,true,scratch,{});
    nativeMipChain(generated,2,1,true,false,{},bytes(straight));
    check(values==computed && std::ranges::equal(std::span(straight).first(8),computed),
          "Computed linear DDS narrowed, clipped or transformed a sample");
    auto legacy=header(2,1,1,tag("DXT1"),16);
    put(legacy,84,113); // D3DFMT_A16B16G16R16F
    half(legacy,{0x4400,0xbc00,0x3c00,0x3c00});
    half(legacy,{0x4000,0xc200,0x0000,0x3c00});
    nativeMipChain(legacy,2,1,true,false,{},bytes(raw));
    check(std::ranges::equal(std::span(raw).last(4),std::array<uint16_t,4>{0x4200,0xc000,0x3800,0x3c00}),
          "Generated HDR mip was clipped or filtered in sRGB");
    auto broken=legacy;
    put(broken,128,0x3c007c00); // Positive infinity
    reject([&]{decodeTexture(broken,{},0,false,false,scratch,{});});
    broken=hdr;
    broken.pop_back();
    reject([&]{decodeTexture(broken,{},0,false,false,scratch,{});});

    // An ascending and a descending signed block, with all eight codes.
    // Each painted level ends with a complete block despite edge clipping.
    auto signedPair=header(5,3,3,84);
    for (unsigned block=0;block<4;++block) for (unsigned c=0;c<2;++c) {
        uint64_t bits=c ? 0x7f80 : 0xc07f; // G = (-128,127), R = (127,-64)
        for (unsigned i=0;i<16;++i) bits|=uint64_t((i+block)&7u)<<(16+3*i);
        for (unsigned i=0;i<8;++i) signedPair.push_back(uint8_t(bits>>(8*i)));
    }
    constexpr float signedRed[]{1,-64.f/127,698.f/889,507.f/889,316.f/889,125.f/889,-66.f/889,-257.f/889};
    constexpr float signedGreen[]{-1,1,-.6f,-.2f,.2f,.6f,-1,1};
    std::array<float,36> rg{};
    std::array<float,72> xyz{};
    nativeMipChain(signedPair,5,3,false,false,{},bytes(rg));
    nativeMipChain(signedPair,5,3,false,false,{},bytes(xyz),true);
    const auto layout=imageLayout(signedPair);
    check(layout.redGreen && layout.storage(false)==FloatTexture::Rg32 &&
          layout.storage(true)==FloatTexture::Rgba32 && !hasTransparentPixels(signedPair),
          "Signed BC5 normal, RGB or alpha layout changed");
    for (uint32_t i=0;i<18;++i) {
        const auto k=(i<15 ? (i%5<4 ? i%5+4*(i/5) : 1+4*(i/5)) : (i<17 ? i-15+2 : 3))&7u;
        const auto x=signedRed[k],y=signedGreen[k],z=std::sqrt(std::max(0.f,1-x*x-y*y));
        check(std::abs(rg[2*i]-x)<1e-7f && std::abs(rg[2*i+1]-y)<1e-7f &&
              std::abs(xyz[4*i]-(x+1)*.5f)<1e-7f && std::abs(xyz[4*i+1]-(y+1)*.5f)<1e-7f &&
              std::abs(xyz[4*i+2]-(z+1)*.5f)<2e-7f && xyz[4*i+3]==1,
              "Signed BC5 interpolation, clipped block, normal or authored mip changed");
    }
    auto bc5s=header(2,1,1,tag("BC5S"));
    bc5s.insert(bc5s.end(),signedPair.begin()+148,signedPair.begin()+164);
    std::array<float,6> pair{};
    nativeMipChain(bc5s,2,1,false,false,{},bytes(pair));
    decodeTextureFloat(bc5s,values,2,1,true,false,scratch,{});
    check(values==std::array<float,8>{1,-1,0,1,-64.f/127,1,0,1} &&
          std::abs(pair[4]-63.f/254)<1e-7f && pair[5]==0,
          "Signed BC5 lost linear color, signed data or generated mip");
    signedPair.pop_back();
    reject([&]{decodeTexture(signedPair,{},0,false,false,scratch,{});});
    // Reopen both editable and packed forms. Exercise replacement
    // across codecs with required and optional extensions.
    auto full=header(8,4,1,10,64);
    for (unsigned i=0;i<32;++i) half(full,{0x4400,0xbc00,0x3800,0x3c00});
    {
        Fixture f;
        write(f.original,change(document(dds),"[1,0.5,1,0.75]","[0.125,0.5,1,0.75]"));
        write(f.root/f.texture,image(full));
        const auto lib=f.create();
        const auto& swatch=lib->material(1)->data->color;
        check(std::ranges::equal(std::span(swatch).first(4),std::array<uint8_t,4>{188,0,188,191}),
              "The library clipped an HDR source before applying the material tint");
    }
    auto pair8=header(8,4,1,84);
    pair8.insert(pair8.end(),signedPair.begin()+148,signedPair.begin()+180);
    external(dds,false,full,pair8);
    external(dds,true,pair8,full);
    embedded(dds,full);
    uri(dds,pair8);
}

void affineSampling() {
    // R16 ramp, four units per pixel. An affine operand is sampled on
    // the CPU when producing a preview and at native resolution in game.
    using Sampler=cosmic::TextureSampler;
    using Edge=Sampler::Edge;
    auto data=header(8192,1,1,56,16384);
    for (unsigned i=0;i<8192;++i) {
        data.push_back(uint8_t(i*4));
        data.push_back(uint8_t(i*4>>8));
    }
    const auto sample=[&](float u,Edge edge,bool nearest=true) {
        std::array<uint16_t,4> result{};
        const std::array<float,6> transform{0,0,u,0,0,.5f};
        const Sampler sampler(edge,Edge::Clamp,nearest,nearest ? Sampler::Min::Nearest : Sampler::Min::Linear);
        cc::detail::decodeTexture16(data,result,1,1,false,false,*std::pmr::new_delete_resource(),{},sampler,transform);
        return result[0];
    };
    const auto before=std::nextafter(.25f,0.f),after=std::nextafter(.25f,1.f);
    check(sample(before,Edge::Mirror)==8188 && sample(-before,Edge::Mirror)==8188 &&
          sample(.25f,Edge::Mirror)==8192 && sample(after,Edge::Mirror)==8192 &&
          sample(1,Edge::Mirror)==32764 && sample(2,Edge::Mirror)==0,
          "Mirrored preview changed the nearest texel");
    check(sample(-after,Edge::Repeat)==24572 && sample(-.25f,Edge::Repeat)==24576 &&
          sample(-before,Edge::Repeat)==24576 && sample(-1e-14f,Edge::Repeat)==32764 &&
          sample(-1,Edge::Repeat)==0 && sample(0,Edge::Repeat)==0 &&
          sample(-after,Edge::Clamp)==0 && sample(1,Edge::Clamp)==32764,
          "Signed preview lost a repeat boundary or clamp endpoint");
    check(sample(-.5f/8192,Edge::Repeat,false)==32764 && sample(-.25f/8192,Edge::Repeat,false)==24573 &&
          sample(0,Edge::Repeat,false)==16382 && sample(.5f/8192,Edge::Repeat,false)==0 &&
          sample(-.25f/8192,Edge::Mirror,false)==0,
          "Preview filtering crossed the wrong seam");
    data=header(11,1,1,56,22);
    for (uint8_t i=0;i<11;++i) data.insert(data.end(),{i,0});
    const auto boundary=5.f/11.f,below=std::nextafter(boundary,0.f);
    check(sample(below,Edge::Repeat)==4 && sample(below,Edge::Clamp)==4 &&
          sample(-below,Edge::Mirror)==4 && sample(-boundary,Edge::Repeat)==5 &&
          sample(boundary,Edge::Repeat)==5,
          "Preview rounded a non-power-of-two nearest sample across a boundary");
    // At rest a moving direct texture reads the translated vertex UV,
    // followed by the layer's affine. Dissolve must use that same texel.
    cosmic::TextureStep step;
    step.sampler=Sampler(Edge::Repeat,Edge::Clamp,true,Sampler::Min::Nearest);
    step.bindVertexStream(2);
    auto& t=step.animatedPlacement.emplace();
    t.source=2;
    t.scale={0,0};
    t.offset={below,.25f};
    check(cc::detail::layerSeed(0,1,11,4,0,&step)==15,"Dissolve ignored keyed rest UV");
    step.affine={-1,0,0,0,1,.25f};
    check(cc::detail::layerSeed(0,1,11,4,0,&step)==28,"Dissolve ignored the post-transform or negative repeat");
}

void scanlines() {
    using namespace cc::detail;
    // Many variants report the same base pitch. Poison padding so one
    // misplaced row is visible even on mips with a single painted pixel.
    for (uint32_t stride:{1u,2u,3u,4u}) for (unsigned alignment:{1u,2u,4u,8u,16u,64u,256u}) {
        const auto width=alignment==2 ? 3u : stride==2 ? 6u : 4u;
        const auto pitch=[&](uint32_t row) { return (row+alignment-1)&~(alignment-1); };
        auto data=header(width,8,4,stride==1 ? 61 : stride==2 ? 56 : 0,pitch(width*stride));
        if (stride==3) {
            put(data,80,0x40); // Legacy BGR24
            put(data,88,24);
            put(data,104,0);
        }
        File expected;
        for (unsigned level=0;level<4;++level) {
            const auto w=std::max(1u,width>>level);
            for (unsigned y=0;y<(8u>>level);++y) {
                for (unsigned x=0;x<w;++x) {
                    const auto value=uint8_t(1+level*37+y*8+x);
                    if (stride==1) {
                        data.push_back(value);
                        expected.insert(expected.end(),{value,0,0,255});
                    } else if (stride==2) {
                        data.insert(data.end(),{value,73});
                        expected.insert(expected.end(),{value,73,0,0,0,0,255,255});
                    } else {
                        data.insert(data.end(),{8,31,value});
                        if (stride==4) data.push_back(56);
                        expected.insert(expected.end(),{value,31,8,uint8_t(stride==4 ? 56 : 255)});
                    }
                }
                data.resize(data.size()+pitch(w*stride)-w*stride,233);
            }
        }
        File decoded(expected.size());
        nativeMipChain(data,width,8,false,false,{},decoded);
        check(decoded==expected,"DDS row padding leaked into an authored mip");
    }
    // Both files report the same base pitch, have the same size, and
    // end in zero. Only one has a gap between the two 1x2 samples.
    for (bool padded:{false,true}) {
        auto data=header(2,5,3,61,2);
        File expected;
        for (uint8_t sample=1;sample<=13;++sample) {
            data.push_back(sample);
            expected.insert(expected.end(),{sample,0,0,255});
            if (padded && sample>10) data.push_back(0);
        }
        if (!padded) data.insert(data.end(),3,0);
        File decoded(expected.size());
        nativeMipChain(data,2,5,false,false,{},decoded);
        check(decoded==expected,"DDS container fill confused with mip row padding");
    }
}

void malformed(const File& complete) {
    using namespace cc::detail;
    const auto validate=[](Bytes bytes) {
        decodeTexture(bytes,{},0,false,false,*std::pmr::new_delete_resource(),{});
    };
    for (size_t length:{4u,127u,128u,147u}) reject([&]{validate(Bytes{complete}.first(length));});
    for (auto [at,value]:std::initializer_list<std::pair<size_t,uint32_t>>{
             {4,0},{12,0},{16,65536},{24,2},{28,5},{76,0},{112,0x200},{128,0},{132,4},{136,4},{140,2},{144,7}}) {
        auto data=complete;
        put(data,at,value);
        reject([&]{validate(data);});
    }
    auto wide=header(3,2,1,11,24);
    wide.resize(148+3*2*8-1);
    reject([&]{validate(wide);});
    auto padded=header(4,4,3,61,4);
    padded.resize(148+16+8+4-1,233);
    reject([&]{validate(padded);}); // Not a compact chain plus unknown bytes.
    auto narrow=header(3,2,1,56,5);
    narrow.resize(148+12);
    reject([&]{validate(narrow);});
    // A selected but damaged DDS must fail even with a valid core PNG.
    const auto invalid=[](const std::string& doc,Bytes input) {
        Fixture f;
        write(f.original,doc);
        write(f.root/"Unselected.png",image(blue));
        write(f.root/f.texture,image(input));
        reject([&]{f.create();});
        check(!fs::exists(f.directory),"Failed DDS import left an incomplete project");
    };
    invalid(document(dds,true),Bytes{complete}.first(complete.size()-1));
    invalid(change(document(dds),R"("source":0)",R"("source":99)"),complete);
    invalid(change(document(dds),R"("source":0)",R"("source":-1)"),complete);
    invalid(change(document(dds),R"("uri":"Tex%20%C3%A9.png")",
                   R"("uri":"Tex%20%C3%A9.png","mimeType":"image/webp")"),complete);
}

void run() {
    File expected;
    const auto raw=pyramid(false,expected);
    compare(raw,expected);
    const auto bc=pyramid(true,expected);
    compare(bc,expected);
    external(dds,false,raw,bc);
    external(dds,true,bc,raw);
    embedded(dds,bc);
    uri(dds,raw);
    identity(dds);
    blocks();
    precision();
    scalarComponents();
    blockInterpolants();
    pairedNormals();
    floatingMaps();
    scanlines();
    affineSampling();
    malformed(bc);
}

// Opt-in because the source, complete native chain and decoder workspace
// coexist. This exercises the 14-level uncompressed RGBA16 case rather
// than assuming an 8K image has only its 512 MiB base level.
void large() {
    using namespace cc::detail;
    constexpr uint32_t side=8192,levels=14;
    size_t pixels{};
    for (unsigned i=0;i<levels;++i) pixels+=size_t(side>>i)*(side>>i);
    auto encoded=header(side,side,levels,11,side*8);
    const auto offset=encoded.size();
    encoded.resize(offset+pixels*8);
    check(encoded.size()<=maxImage && wideImage(encoded),"Full 8K DDS exceeds the image file budget");
    for (uint64_t i=0;i<pixels;++i) {
        const uint64_t pattern=(i+1)*0x9e3779b97f4a7c15ull;
        std::memcpy(encoded.data()+offset+i*8,&pattern,8);
    }
    File chain(pixels*8);
    nativeMipChain(encoded,side,side,true,true,{},chain);
    check(std::ranges::equal(chain,Bytes(encoded).subspan(offset)),"An 8K DDS mip changed");
    std::array<uint16_t,4> sample{};
    decodeTexture16(encoded,sample,1,1,true,true,*std::pmr::new_delete_resource(),{});
    check(!std::memcmp(sample.data(),encoded.data()+encoded.size()-8,8),"8K DDS preview ignored authored tail");
    std::cout<<"Matched "<<pixels<<" RGBA16 texels across "<<levels<<" authored 8K DDS levels, "
             <<encoded.size()<<" encoded bytes\n";
    put(encoded,128,10); // RGBA16F
    // Keep every finite bit pattern, mapping reserved exponents to 30.
    for (size_t i=offset+1;i<encoded.size();i+=2)
        if ((encoded[i]&0x7c)==0x7c) encoded[i]^=4;
    put(encoded,encoded.size()-8,0xc2004400);
    put(encoded,encoded.size()-4,0x3c000001);
    nativeMipChain(encoded,side,side,true,true,{},chain);
    check(std::ranges::equal(chain,Bytes(encoded).subspan(offset)),"An 8K RGBA16F mip changed");
    std::array<float,4> linear{};
    decodeTextureFloat(encoded,linear,1,1,true,true,*std::pmr::new_delete_resource(),{});
    check(linear==std::array<float,4>{4,-3,0x1p-24f,1},"8K floating preview lost a signed or HDR sample");
    std::cout<<"Matched "<<pixels<<" RGBA16F texels across "<<levels<<" authored 8K DDS levels, "
             <<encoded.size()<<" encoded bytes\n";

    // Exercise both the two-component upload and the larger normal plane.
    // Every authored mip uses a different signed pair, including the two
    // smallest levels where only a fraction of a BC5 block is visible.
    encoded=header(side,side,levels,84);
    chain=File{};
    encoded.reserve(offset+pixels+32);
    for (unsigned level=0;level<levels;++level) {
        const auto blocks=((side>>level)+3)/4;
        const auto begin=encoded.size();
        encoded.resize(begin+16*blocks*blocks);
        for (size_t block=begin;block<encoded.size();block+=16) {
            encoded[block]=uint8_t(192+level);
            encoded[block+8]=uint8_t(32+level);
        }
    }
    for (bool normal:{false,true}) {
        const auto stride=normal ? 4u : 2u;
        std::vector<float> texels(pixels*stride);
        nativeMipChain(encoded,side,side,false,false,{},
                       {reinterpret_cast<uint8_t*>(texels.data()),texels.size()*sizeof(float)},normal);
        size_t first{};
        for (unsigned level=0;level<levels;++level) {
            const auto end=first+stride*(side>>level)*(side>>level);
            const float x=float(int(level)-64)/127,y=float(level+32)/127;
            const auto z=(1+std::sqrt(1-x*x-y*y))*.5f;
            for (size_t i=first;i<end;i+=stride) {
                if (normal)
                    check(texels[i]==(1+x)*.5f && texels[i+1]==(1+y)*.5f &&
                          std::abs(texels[i+2]-z)<2e-7f && texels[i+3]==1,"An 8K signed normal mip changed");
                else check(texels[i]==x && texels[i+1]==y,"An 8K signed data mip changed");
            }
            first=end;
        }
        std::cout<<"Matched "<<pixels<<" BC5 SNORM "<<(normal ? "normal" : "data")<<" texels across "
                 <<levels<<" authored 8K DDS levels, "<<encoded.size()<<" encoded bytes\n";
    }
}
} // namespace dds_test

void damaged() {
    const auto validate=[](Bytes data) {
        cc::detail::decodeTexture(data,{},0,false,false,*std::pmr::new_delete_resource(),{});
    };
    // These are little-endian lengths in the KTX2 level index. A hostile
    // expansion request must be caught before the Zstandard allocation.
    auto wrong=zstd;
    std::fill_n(wrong.begin()+96,8,uint8_t(255));
    reject([&]{ validate(wrong); });
    wrong=zstd;
    const auto lastLevel=80+3*24;
    uint64_t offset{};
    std::memcpy(&offset,wrong.data()+lastLevel,sizeof(offset));
    wrong.at(offset)^=255;
    reject([&]{ validate(wrong); });
    auto slice=etc;
    std::memcpy(&offset,slice.data()+64,sizeof(offset));
    std::fill_n(slice.begin()+std::ptrdiff_t(offset+28),4,uint8_t(255));
    reject([&]{ validate(slice); });
    for (Bytes source:{Bytes{uastc},Bytes{etc},Bytes{lossless},Bytes{lossy}})
        reject([&]{ validate(source.first(source.size()-1)); });
    std::stop_source stop;
    stop.request_stop();
    reject([&]{ cc::detail::decodeTexture(etc,{},0,false,false,*std::pmr::new_delete_resource(),stop.get_token()); });
}
} // namespace

int main(int argc,char** argv) {
    try {
        if (argc==2 && std::string_view(argv[1])=="--dds-8k") {
            dds_test::large();
            return 0;
        }
        check(argc==1,"Expected no arguments or --dds-8k");
        std::array<std::future<void>,4> workers;
        for (auto& worker:workers) worker=std::async(std::launch::async,[] {
            compare(lossless,losslessPixels);
            compare(lossy,lossyPixels);
            compare(etc,etcPixels);
            compare(uastc,uastcPixels);
            compare(zstd,uastcPixels);
        });
        for (auto& worker:workers) worker.get();
        external(ktx,false,etc,uastc);
        external(ktx,true,zstd,etc);
        external(webp,true,lossy,lossless);
        external(webp,false,lossless,lossy);
        embedded(ktx,uastc);
        embedded(webp,lossless);
        uri(ktx,zstd);
        uri(webp,lossless);
        identity(ktx);
        channels();
        opacity();
        partialPyramid();
        descriptions();
        alternatives(true);
        alternatives(false);
        dds_test::run();
        damaged();
        std::cout<<"Verified DDS, WebP, ETC1S and UASTC sources, authored mips, reimport and cooked data\n";
        return 0;
    } catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
