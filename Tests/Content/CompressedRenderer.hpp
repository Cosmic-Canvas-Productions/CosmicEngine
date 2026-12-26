#pragma once
#include "TextureFixture.hpp"
#include "../ContentFixture.hpp"
#include "../LinearCapture.hpp"
#include <Application/Application.hpp>
#include <Content/RenderAssets.hpp>
#include <Renderer/Standard.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <span>
#include <vector>

namespace content_test::compressed_renderer {
using namespace texture_fixture;

// Four 4x4 squares in an 8x8 linear image. Both cwebp -lossless -exact
// and basisu -normal_map -uastc -ktx2_no_zstandard preserve these colors.
// The non-color KTX2 has unspecified primaries and linear transfer.
inline constexpr std::array<uint8_t,76> normalWebP{
    82,73,70,70,68,0,0,0,87,69,66,80,86,80,56,76,55,0,0,0,47,7,192,1,
    0,31,32,20,64,252,121,18,200,163,157,147,64,128,24,18,33,69,164,64,129,0,225,195,
    255,148,10,9,243,31,218,83,140,1,5,109,219,48,37,89,146,37,249,54,16,17,253,15,
    249,131,31,0};
inline constexpr std::array<uint8_t,256> normalBasis{
    171,75,84,88,32,50,48,187,13,10,26,10,0,0,0,0,1,0,0,0,8,0,0,0,
    8,0,0,0,0,0,0,0,0,0,0,0,1,0,0,0,1,0,0,0,0,0,0,0,
    104,0,0,0,44,0,0,0,148,0,0,0,44,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,192,0,0,0,0,0,0,0,64,0,0,0,0,0,0,0,
    64,0,0,0,0,0,0,0,44,0,0,0,0,0,0,0,2,0,40,0,166,0,1,0,
    3,3,0,0,16,0,0,0,0,0,0,0,0,0,127,0,0,0,0,0,0,0,0,0,
    255,255,255,255,31,0,0,0,75,84,88,119,114,105,116,101,114,0,66,97,115,105,115,32,
    85,110,105,118,101,114,115,97,108,32,50,46,53,48,0,0,4,0,0,0,127,127,0,0,
    151,25,176,252,127,127,70,2,0,0,0,0,0,0,0,0,23,112,166,252,191,102,3,3,
    0,0,0,0,0,0,0,0,23,8,88,251,191,38,244,2,0,0,0,0,0,0,0,0,
    23,180,180,254,63,160,245,3,0,0,0,0,0,0,0,0};

struct Color {
    std::span<const uint8_t> bytes,reference;
    bool basis;
};
inline constexpr Color colors[]{
    {lossless,losslessPixels,false},{lossy,lossyPixels,false},
    {etc,etcPixels,true},{uastc,uastcPixels,true},{zstd,uastcPixels,true}};

inline void panels(Fixture& f) {
    // Bind each source twice, once opaque and once masked. Normal and
    // roughness/metal share linear bytes with different UV transforms.
    std::string scene,nodes,meshes,materials,textures,images;
    auto add=[](std::string& list,const std::string& entry) {
        if (!list.empty()) list+=',';
        list+=entry;
    };
    auto texture=[&](size_t i,std::span<const uint8_t> bytes,bool basis) {
        const auto uri="Image"+std::to_string(i)+(basis ? ".ktx2" : ".webp");
        write(f.root/uri,image(bytes));
        add(images,R"({"uri":")"+uri+R"("})");
        add(textures,std::string(R"({"source":7,"sampler":)")+(i<5 ? "0" : "1")+
            R"(,"extensions":{")"+(basis ? "KHR_texture_basisu" : "EXT_texture_webp")+
            R"(":{"source":)"+std::to_string(i)+"}}}");
    };
    for (size_t i=0;i<std::size(colors);++i) texture(i,colors[i].bytes,colors[i].basis);
    texture(5,normalWebP,false);
    texture(6,normalBasis,true);
    add(images,R"({"uri":"AbsentFallback.png"})");
    for (size_t i=0;i<2*std::size(colors);++i) {
        const auto n=std::to_string(i);
        const auto color=std::to_string(i%std::size(colors));
        const auto linear=i%2 ? "6" : "5";
        add(scene,n);
        add(nodes,R"({"mesh":)"+n+R"(,"translation":[)"+std::to_string(i*3)+",0,0]}");
        add(meshes,R"({"name":"Card)"+n+R"(","primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},)"
                   R"("indices":2,"material":)"+n+"}]}");
        add(materials,R"({"name":"Paint)"+n+R"(","alphaMode":")"+(i<5 ? "OPAQUE" : "MASK")+
            R"(","normalTexture":{"index":)"+linear+R"(,"scale":0.75,"extensions":{"KHR_texture_transform":{"offset":[0.5,0]}}},)"
            R"("pbrMetallicRoughness":{"metallicRoughnessTexture":{"index":)"+linear+
            R"(,"extensions":{"KHR_texture_transform":{"offset":[0,0.5]}}},"baseColorTexture":{"index":)"+color+
            R"(,"extensions":{"KHR_texture_transform":{"scale":[12,24]}}}}})");
    }
    auto doc=change(model(),R"("bufferView":1,"count":3)",R"("bufferView":1,"count":6)");
    const auto start=doc.find(R"("scenes":)");
    doc.replace(start,doc.find(R"("buffers":)")-start,
        R"("extensionsUsed":["KHR_texture_basisu","EXT_texture_webp","KHR_texture_transform"],)"
        R"("extensionsRequired":["KHR_texture_transform"],"scenes":[{"nodes":[)"+scene+
        R"(]}],"nodes":[)"+nodes+R"(],"meshes":[)"+meshes+R"(],"materials":[)"+materials+
        R"(],"samplers":[{"magFilter":9728,"minFilter":9984},{"magFilter":9728,"minFilter":9728}],)"
        R"("textures":[)"+textures+R"(],"images":[)"+images+"],");
    write(f.original,doc);
    f.options.chartDensity=0;
    auto lib=f.create();
    check(lib->warnings().empty(),"Unexpected compressed image fallback");
    lib->saveNew(f.pack);
}

inline glm::vec3 expectedBase(size_t panel,unsigned level,unsigned x,unsigned y) {
    // The projected panel spans 96 / 2^level pixels. Twelve repeats
    // horizontally and 24 vertically give a one-texel footprint at each
    // requested level. The final 1x1 level has a single row.
    constexpr unsigned offsets[]{0,128,160,168};
    const auto reference=colors[panel%std::size(colors)].reference;
    const auto w=8u>>level,h=std::max(1u,4u>>level);
    const auto at=offsets[level]+4*(x%w+(y%h)*w);
    if (panel>=std::size(colors) && reference[at+3]<128) return glm::vec3(0);
    auto linear=[](uint8_t code) {
        const auto value=code/255.f;
        return value<=.04045f ? value/12.92f : std::pow((value+.055f)/1.055f,2.4f);
    };
    return {linear(reference[at]),linear(reference[at+1]),linear(reference[at+2])};
}

inline glm::vec3 expectedData(cosmic::DebugView mode,unsigned x,unsigned y) {
    constexpr glm::vec3 quadrants[]{{204,128,229},{128,51,229},{64,192,218},{160,165,245}};
    unsigned i=(x>=48 ? 1u : 0u)+(y>=48 ? 2u : 0u);
    if (mode==cosmic::DebugView::Surface) {
        auto value=quadrants[i^2u]/255.f;
        return {value.g,value.b,0};
    }
    // +U lies along world X, +V points down. Apply glTF scale to XY
    // before renormalizing the authored three-channel normal.
    const auto tangent=quadrants[i^1u]/127.5f-1.f;
    return .5f+.5f*glm::normalize(tangent*glm::vec3(.75f,-.75f,1));
}

inline cosmic::RendererOptions settings(cosmic::RenderPath path,cosmic::DebugView mode) {
    cosmic::RendererOptions options;
    options.validate=true;
    options.path=path;
    options.debug=mode;
    options.rays=cosmic::RayMode::Off;
    options.ambient=cosmic::AmbientMode::Off;
    options.antialiasing=cosmic::AntiAliasing::Off;
    options.optics=options.multisample=false;
    return options;
}

// Make a pair of full-size source maps with independent one-texel
// transitions. The WebP is a complete 8K image encoded with cwebp -exact.
// The UASTC block is from basisu -uastc -ktx2_no_zstandard on a 4x4 checker.
inline void fineDetail() {
    constexpr unsigned side=8192,size=128;
    constexpr std::array<uint8_t,44> stripes{
        82,73,70,70,36,0,0,0,87,69,66,80,86,80,56,76,23,0,0,0,47,255,223,255,23,
        15,240,16,220,171,160,127,174,253,96,159,33,141,170,70,244,63,0,0};
    constexpr std::array<uint8_t,16> block{127,183,102,8,186,68,72,246,28,24,216,255,60,195,60,3};
    Fixture f;
    {
        constexpr uint64_t bytes=side*side;
        constexpr size_t header=192;
        std::vector<uint8_t> data(header+bytes);
        std::copy_n(normalBasis.begin(),header,data.begin());
        std::memcpy(data.data()+20,&side,4);
        std::memcpy(data.data()+24,&side,4);
        std::memcpy(data.data()+88,&bytes,8);
        std::memcpy(data.data()+96,&bytes,8);
        data[104+13]=1; // BT.709
        data[104+14]=2; // sRGB
        data[104+31]=3; // UASTC_RGBA
        for (size_t i=header;i<data.size();i+=block.size()) std::memcpy(data.data()+i,block.data(),block.size());
        write(f.root/"Checker.ktx2",{reinterpret_cast<const char*>(data.data()),data.size()});
    }
    write(f.root/"Stripes.webp",image(stripes));
    auto doc=change(model(),R"("asset":)",R"("extensionsUsed":["KHR_texture_basisu","EXT_texture_webp"],)"
        R"("extensionsRequired":["KHR_texture_basisu","EXT_texture_webp"],"asset":)");
    const auto at=doc.find(R"("materials":)");
    doc.replace(at,doc.find(R"("buffers":)")-at,R"("materials":[
        {"name":"Checks","alphaMode":"MASK","pbrMetallicRoughness":{"baseColorTexture":{"index":0}}},
        {"name":"Stripes","alphaMode":"MASK","pbrMetallicRoughness":{"baseColorTexture":{"index":1}}}],
        "samplers":[{"magFilter":9728,"minFilter":9984}],
        "textures":[{"extensions":{"KHR_texture_basisu":{"source":0}},"sampler":0},
                    {"extensions":{"EXT_texture_webp":{"source":1}},"sampler":0}],
        "images":[{"uri":"Checker.ktx2"},{"uri":"Stripes.webp"}],)");
    f.options.chartDensity=0;
    write(f.original,doc);
    f.create()->saveNew(f.pack);
    auto session=cosmic::scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    const auto geometry=assets.geometry();
    const auto& native=geometry.nativeTextures;
    check(native && native->images.size()==2,"Missing full-size compressed sources");
    for (const auto& map:native->images)
        check(map.width==side && map.height==side && map.srgb,"Compressed map shrank on upload");
    assets.publish();
    const auto options=settings(cosmic::RenderPath::Visibility,cosmic::DebugView::Base);
    cosmic::Renderer renderer(cosmic::OffscreenTarget{size,size},geometry,
                              cosmic::standard::shaders(geometry),options);
    cosmic::View view{};
    view.verticalFovRadians=1.f;
    view.cut=view.resetTransport=true;
    view.lighting.sunLux=view.lighting.skyLux=0;
    view.lighting.ev100=0;
    const auto file=f.root/"Detail.exr";
    const auto capture=cosmic::pathToUtf8(file);
    // The full-resolution alpha alternates between 96 and 255. One mip
    // lower every sample has coverage 176, above the 0.5 threshold. Shift
    // the stripes by one texel to expose an accidental mip-zero alpha test.
    const auto green=expectedBase(0,0,4,0);
    const auto mixed=(96.f*expectedBase(0,0,0,0)+255.f*green)/351.f;
    for (unsigned level:{0u,1u}) {
        view.orthographicHeight=float(2u*size<<level)/side;
        for (auto center:{glm::uvec2{6144,4096},glm::uvec2{2048,4096},glm::uvec2{2048,7168},glm::uvec2{6144,1024}}) {
            const bool checker=center.x+center.y>side;
            if (!checker) center.x+=level;
            view.eye={2.f*center.x/side-.875f,1.f-2.f*center.y/side,3};
            view.target={view.eye.x,view.eye.y,0};
            check(renderer.render(view,assets.target(),capture.c_str()),"Missing full-size compressed capture");
            LinearCapture frame(file,size,size);
            float worst{};
            for (unsigned y=0;y<size;++y) for (unsigned x=0;x<size;++x) {
                const bool solid=((x^(checker ? y : 0u))&1u)!=0;
                const auto target=level ? mixed : solid ? green : glm::vec3(0);
                const auto delta=glm::abs(target-frame.rgb[y*size+x]);
                worst=std::max({worst,delta.r,delta.g,delta.b});
            }
            std::cout<<"8K "<<(checker ? "UASTC" : "WebP")<<" center="<<center.x<<','<<center.y
                     <<" mip="<<level<<" pixels="<<size*size<<" maxLinearError="<<worst<<'\n';
            // Allow one sRGB quantization of the generated mip, followed
            // by the G-buffer's 8-bit linear rounding.
            check(worst<(level ? .007f : .004f),"Compressed map lost native one-texel detail or alpha");
            for (unsigned x:{size/2,size/2+1}) {
                const glm::vec2 uv{(float(x)+.5f)/size,.5f+.5f/size};
                auto pick=renderer.pickDisplay({uv,x},assets.target());
                check(pick.hit.has_value()==(level!=0 || (x&1u)!=0),
                      "Picking disagrees with displayed cutout coverage");
            }
        }
    }
}

inline void charts() {
    Fixture f;
    panels(f);
    auto session=cosmic::scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    const auto geometry=assets.geometry();
    const auto& native=geometry.nativeTextures;
    check(native && native->layers.size()==2*std::size(colors),"Missing compressed material");
    for (const auto& map:native->images)
        check(!map.wide && map.width==8 && map.height==(map.srgb ? 4u : 8u),"Wrong native dimensions or color space");
    assets.publish();
    constexpr unsigned size=96;
    const auto file=f.root/"Compressed.exr";
    const auto capture=cosmic::pathToUtf8(file);
    for (auto path:{cosmic::RenderPath::Visibility,cosmic::RenderPath::GBuffer})
    for (auto mode:{cosmic::DebugView::Base,cosmic::DebugView::Normal,cosmic::DebugView::Surface}) {
        const auto options=settings(path,mode);
        cosmic::Renderer renderer(cosmic::OffscreenTarget{size,size},geometry,
                                  cosmic::standard::shaders(geometry),options);
        cosmic::View view{};
        view.verticalFovRadians=1.f;
        view.cut=view.resetTransport=true;
        view.lighting.sunLux=view.lighting.skyLux=0;
        view.lighting.ev100=0;
        const bool base=mode==cosmic::DebugView::Base;
        float worst{};
        unsigned samples{};
        for (size_t panel=0;panel<(base ? 2*std::size(colors) : 2u);++panel) {
            view.eye={float(panel*3),0,3};
            view.target={view.eye.x,0,0};
            const auto levels=base && colors[panel%std::size(colors)].basis ? 4u : 1u;
            for (unsigned level=0;level<levels;++level) {
                view.orthographicHeight=float(2u<<level);
                check(renderer.render(view,assets.target(),capture.c_str()),"Missing compressed image capture");
                LinearCapture frame(file,size,size);
                const unsigned inset=(size-(size>>level))/2+2;
                for (unsigned y=inset;y<size-inset;++y) for (unsigned x=inset;x<size-inset;++x) {
                    const auto expected=base ? expectedBase(panel,level,x,y) : expectedData(mode,x,y);
                    const auto actual=frame.rgb[y*size+x];
                    const auto difference=glm::abs(expected-actual);
                    const auto error=std::max({difference.r,difference.g,
                        mode==cosmic::DebugView::Surface ? 0.f : difference.b});
                    if (!(error<.004f)) {
                        std::cerr<<"path="<<unsigned(path)<<" view="<<unsigned(mode)<<" panel="<<panel
                            <<" mip="<<level<<" xy="<<x<<','<<y<<" expected="<<expected.x<<','<<expected.y<<','<<expected.z
                            <<" got="<<actual.x<<','<<actual.y<<','<<actual.z<<'\n';
                        throw std::runtime_error("Compressed texture sampling changed");
                    }
                    worst=std::max(worst,error);
                    ++samples;
                }
            }
        }
        std::cout<<"Compressed path="<<unsigned(path)<<" view="<<unsigned(mode)
                 <<" pixels="<<samples<<" maxLinearError="<<worst<<'\n';
    }
}

// Use one BC5_SNORM file as a color input and a tangent-space normal.
// A negative coordinate contributes positive energy after the authored
// channel adjustment. The other triangle scales 4.0 down to 0.5, which
// catches both clipping and an accidental sRGB transfer before shading.
inline void floatingDds() {
    Fixture f;
    auto dds=[](uint32_t format) {
        std::vector<uint8_t> file(148);
        const auto field=[&](size_t at,uint32_t v) { std::memcpy(file.data()+at,&v,4); };
        field(0,0x20534444); field(4,124); field(8,format==10 ? 0x100f : 0x81007);
        field(12,4); field(16,4); field(20,format==10 ? 32 : 16);
        field(76,32); field(80,4); field(84,0x30315844); field(108,0x1000);
        field(128,format); field(132,3); field(140,1);
        return file;
    };
    auto half=dds(10);
    for (unsigned i=0;i<16;++i) half.insert(half.end(),{0,0x44,0,0xc0,0,0x38,0,0x3c});
    auto pair=dds(84);
    pair.insert(pair.end(),{192,0,0,0,0,0,0,0,32,0,0,0,0,0,0,0});
    write(f.root/"Linear.dds",image(half));
    write(f.root/"Signed.dds",image(pair));
    auto doc=model();
    const auto at=doc.find(R"("materials":)");
    doc.replace(at,doc.find(R"("buffers":)")-at,R"(
      "extensionsUsed":["MSFT_texture_dds"],"extensionsRequired":["MSFT_texture_dds"],
      "materials":[
        {"name":"Tile","normalTexture":{"index":1},
         "pbrMetallicRoughness":{"baseColorTexture":{"index":0},"baseColorFactor":[0.125,1,1,1]}},
        {"name":"Gold","normalTexture":{"index":1},"pbrMetallicRoughness":{"baseColorTexture":{"index":1}}}],
      "textures":[{"extensions":{"MSFT_texture_dds":{"source":0}}},
                  {"extensions":{"MSFT_texture_dds":{"source":1}}}],
      "images":[{"uri":"Linear.dds"},{"uri":"Signed.dds"}],)");
    f.options.chartDensity=0;
    write(f.original,doc);
    f.create()->saveNew(f.pack);
    auto session=cosmic::scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    auto geometry=assets.geometry();
    check(geometry.nativeTextures && geometry.nativeTextures->images.size()==3,
          "Signed data and tangent normals shared the same native plane");
    auto native=std::make_shared<cosmic::NativeTextures>(*geometry.nativeTextures);
    using cosmic::FloatTexture;
    const auto layout=[&](size_t layer,size_t map) {
        return native->images.at(native->layers.at(layer).images[map]-1).floating;
    };
    check(layout(0,0)==FloatTexture::Rgba16 && layout(0,2)==FloatTexture::Rgba32 &&
          layout(1,0)==FloatTexture::Rg32 && layout(1,2)==FloatTexture::Rgba32,
          "Signed or half-float native plane encoding changed");
    native->layers[1].factors.adjust[0]={.25f,-1};
    geometry.nativeTextures=native;
    assets.publish();
    constexpr unsigned size=96;
    const auto file=f.root/"Extended.exr";
    const auto capture=cosmic::pathToUtf8(file);
    for (auto mode:{cosmic::DebugView::Base,cosmic::DebugView::Normal}) {
        auto options=settings(cosmic::RenderPath::Visibility,mode);
        cosmic::Renderer renderer(cosmic::OffscreenTarget{size,size},geometry,
                                  cosmic::standard::shaders(geometry),options);
        cosmic::View view{};
        view.eye={.125f,0,3};
        view.target={.125f,0,0};
        view.orthographicHeight=2;
        view.verticalFovRadians=1.f;
        view.cut=view.resetTransport=true;
        view.lighting.sunLux=view.lighting.skyLux=0;
        view.lighting.ev100=0;
        check(renderer.render(view,assets.target(),capture.c_str()),"Missing linear DDS capture");
        LinearCapture frame(file,size,size);
        constexpr float u=-64.f/127,v=32.f/127;
        const auto normal=.5f+.5f*glm::vec3(u,-v,std::sqrt(1-u*u-v*v));
        float worst{};
        unsigned samples{};
        for (unsigned y=3;y<size-3;++y) for (unsigned x=3;x<size-3;++x) {
            if (x+y>=size-2 && x+y<=size+2) continue;
            const auto expected=mode==cosmic::DebugView::Normal ? normal :
                x+y>size ? glm::vec3(.5f,0,.5f) : glm::vec3(.25f-u,0,.25f);
            const auto delta=glm::abs(frame.rgb[y*size+x]-expected);
            const auto error=std::max({delta.r,delta.g,delta.b});
            if (!(error<.004f)) {
                const auto actual=frame.rgb[y*size+x];
                std::cerr<<"Floating texture view="<<unsigned(mode)<<" xy="<<x<<','<<y<<" expected="
                         <<expected.r<<','<<expected.g<<','<<expected.b<<" got="
                         <<actual.r<<','<<actual.g<<','<<actual.b<<'\n';
                throw std::runtime_error("Linear HDR or signed DDS sampling changed");
            }
            worst=std::max(worst,error);
            ++samples;
        }
        std::cout<<"Floating DDS view="<<unsigned(mode)<<" pixels="<<samples<<" maxLinearError="<<worst<<'\n';
    }
}

inline void verify() {
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    floatingDds();
    charts();
    fineDetail();
}
} // namespace content_test::compressed_renderer
