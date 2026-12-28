#include "ContentFixture.hpp"
#include "Content/CompressedRenderer.hpp"
#include "Content/ManyMaterials.hpp"
#include "Content/PrimitiveRenderer.hpp"
#include "Content/DirectionalRenderer.hpp"
#include <Application/Application.hpp>
#include <Content/RenderAssets.hpp>
#include <Content/LevelAssets.hpp>
#include <Content/ModelUpload.hpp>
#include <Assets/TextureMips.hpp>
#include <Renderer/Standard.hpp>
#include <Renderer/Emitters.hpp>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_surface.h>

#include <algorithm>
#include <iostream>
#include <fstream>
#include <span>
#include <thread>
#include <vector>

namespace {
using namespace content_test;
using Clock = std::chrono::steady_clock;
using cc::ReloadState;

// The generated OBJ in TestSharedTexture.ps1 is a unit XY triangle with
// pixel-exact UVs and five roles bound to one original RGB10A2 bitmap.
// Read source bitfields directly so this reference uses neither decoder.
void verifySharedTexture(const fs::path& folder) {
    constexpr uint32_t side=8192, size=256;
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    std::ifstream imageFile(folder/"Frequency.bmp",std::ios::binary);
    check(imageFile && fs::file_size(folder/"Frequency.bmp")==70+uint64_t(side)*side*4,
          "Expected an 8K RGB10A2 source");
    auto session=cosmic::scene::Session::load(folder/"Project"/"Game.scene.json");
    cc::RenderAssets assets(session,session.revision(),folder/"Game.cpack",2);
    const auto geometry=assets.geometry();
    const auto& native=geometry.nativeTextures;
    check(native && native->layers.size()==1 && native->images.size()>=3 &&
          native->images.size()<=4,"Shared maps lost a required sampler or aliased the color and scalar inputs");
    for (const auto& map:native->images)
        check(map.wide && map.width==side && map.height==side,"Wrong bit depth or size for the full-detail image");
    assets.publish();
    for (auto mode:{cosmic::DebugView::Base,cosmic::DebugView::Surface}) {
        cosmic::RendererOptions options;
        options.validate=true;
        options.debug=mode;
        options.path=cosmic::RenderPath::Visibility;
        options.rays=cosmic::RayMode::Off;
        options.ambient=cosmic::AmbientMode::Off;
        options.antialiasing=cosmic::AntiAliasing::Off;
        options.optics=false;
        cosmic::Renderer renderer(cosmic::OffscreenTarget{size,size},geometry,
                                  cosmic::standard::shaders(geometry),options);
        cosmic::View view{};
        view.toneMap=cosmic::ToneMap::Neutral;
        view.verticalFovRadians=1.f;
        view.cut=view.resetTransport=true;
        view.lighting.sunLux=view.lighting.skyLux=0;
        view.lighting.ev100=10;
        view.orthographicHeight=float(size)/side;
        for (auto center:{glm::uvec2{2048,6144},glm::uvec2{512,1024},glm::uvec2{7168,7680}}) {
            view.eye={float(center.x)/side,1-float(center.y)/side,3};
            view.target={view.eye.x,view.eye.y,0};
            const auto pixels=renderer.renderMappedDisplay(view,assets.target());
            check(pixels.size()==size*size,"Missing detailed shared material view");
            const bool base=mode==cosmic::DebugView::Base;
            uint32_t worst{},error{},samples{};
            for (uint32_t y=0;y<size;++y) {
                std::array<uint32_t,size> row;
                const uint32_t at=(center.y-size/2+y)*side+center.x-size/2;
                imageFile.seekg(70+4*at);
                imageFile.read(reinterpret_cast<char*>(row.data()),sizeof(row));
                check(bool(imageFile),"Short original bitmap");
                for (uint32_t x=0;x<size;++x) {
                    const auto pixel=pixels[y*size+x];
                    for (int c=0;c<(base ? 3 : 2);++c) {
                        const int bit=10*(base ? c : c+1);
                        const float value=float((row[x]>>bit)&1023)/1023;
                        const float code=base ? value : value<=.0031308f ? 12.92f*value :
                            1.055f*std::pow(value,1.f/2.4f)-.055f;
                        const int expected=int(std::round(255*code));
                        const int actual=int((pixel>>(16-8*c))&255);
                        const auto delta=uint32_t(std::abs(actual-expected));
                        worst=std::max(worst,delta);
                        error+=delta;
                        ++samples;
                    }
                }
            }
            const auto mean=double(error)/samples;
            std::cout << (base ? "Base color" : "Roughness/metal") << " center=" << center.x << ',' << center.y
                      << " samples=" << samples << " maxCodeError=" << worst << " meanCodeError=" << mean << '\n';
            // Allow one intermediate 8-bit linear rounding, which can
            // shift the darkest sRGB code by at most seven levels.
            check(worst<=7 && mean<1,"Shared sampler, color space or full-resolution pixels changed");
        }
    }
}

// TestLargeSources.ps1 supplies four 16-bit panels. Their blue value
// toggles on every source pixel, revealing even a one-texel displacement.
// Sample rows on opposite sides of page boundaries for every material.
enum class LargeSource { Wide, Mixed, Tinted };
void verifyLargeSources(const fs::path& project,const fs::path& packed,LargeSource layout) {
    const bool mixed=layout==LargeSource::Mixed;
    const bool tinted=layout==LargeSource::Tinted;
    constexpr uint32_t side=8192, size=256;
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    auto session=cosmic::scene::Session::load(project/"Game.scene.json");
    cc::RenderAssets assets(session,session.revision(),packed,2);
    const auto geometry=assets.geometry();
    const auto& native=geometry.nativeTextures;
    const uint32_t panels=tinted ? 17 : mixed ? 13 : 4;
    const auto minimum=tinted ? 512ull<<20 : (mixed ? 4ull : 2ull)<<30;
    check(native && native->layers.size()==panels && native->images.size()==(tinted ? 1u : panels) &&
          native->sourceBytes>minimum,"The loaded scene lost a full-resolution image binding");
    size_t wide{};
    for (const auto& map:native->images) {
        wide+=map.wide;
        check(map.width==side && map.height==side,"Wrong dimensions for a large image");
    }
    check(wide==(tinted ? 1u : mixed ? 5u : 4u),"Different sampler or bit depth lost");
    assets.publish();
    cosmic::RendererOptions options;
    options.validate=true;
    options.debug=cosmic::DebugView::Base;
    options.path=cosmic::RenderPath::Visibility;
    options.rays=cosmic::RayMode::Off;
    options.ambient=cosmic::AmbientMode::Off;
    options.antialiasing=cosmic::AntiAliasing::Off;
    options.optics=false;
    cosmic::Renderer renderer(cosmic::OffscreenTarget{size,size},geometry,
                               cosmic::standard::shaders(geometry),options);
    cosmic::View view{};
    view.toneMap=cosmic::ToneMap::Neutral;
    view.verticalFovRadians=1.f;
    view.cut=view.resetTransport=true;
    view.lighting.sunLux=view.lighting.skyLux=0;
    view.lighting.ev100=10;
    view.orthographicHeight=float(size)/side;
    for (uint32_t layer=0;layer<panels;++layer) {
        for (auto center:{glm::uvec2{2048,4096},glm::uvec2{6656,1024},glm::uvec2{512,7168}}) {
            view.eye={float(layer)+float(center.x)/side,float(center.y)/side,3};
            view.target={view.eye.x,view.eye.y,0};
            const auto pixels=renderer.renderMappedDisplay(view,assets.target());
            check(pixels.size()==size*size,"Missing view in a large material library");
            uint32_t worst{},error{};
            for (uint32_t row=0;row<size;++row) for (uint32_t column=0;column<size;++column) {
                const auto x=center.x-size/2+column,y=center.y+size/2-1-row;
                const auto pixel=pixels[row*size+column];
                // The first four 16-bit panels come from TestLargeSources.
                // Panels 4..11 use the independent GraphStorageChecks rows.
                // The last opaque optical material rebinds panel 0 with clamp.
                const uint32_t tone=tinted || layer==12 ? 0 : layer;
                uint32_t source[3]{x*8+tone,y*8+tone,tone*16384+((x^y)&1)*16383};
                if (tone>=4) {
                    const uint32_t seed=layer-4;
                    source[0]=(101+(x+seed*3)%48)*257;
                    source[1]=(103+(x/5+seed)%38)*257;
                    source[2]=245*257;
                }
                for (uint32_t c=0;c<3;++c) {
                    double value=double(source[c])/65535.0;
                    if (tinted && c==0) {
                        // TestLayerBudget.ps1 binds a single native image
                        // under a different linear red factor on every panel.
                        const auto linear=value<=.04045 ? value/12.92 : std::pow((value+.055)/1.055,2.4);
                        const auto tintedRed=linear*(1-double(layer)/32);
                        value=tintedRed<=.0031308 ? 12.92*tintedRed : 1.055*std::pow(tintedRed,1/2.4)-.055;
                    }
                    const int expected=int(std::round(255.0*value));
                    const int actual=int((pixel>>(16-8*c))&255);
                    const auto delta=uint32_t(std::abs(actual-expected));
                    worst=std::max(worst,delta);
                    error+=delta;
                }
            }
            const auto mean=double(error)/(size*size*3);
            std::cout << "Panel " << layer << " center=" << center.x << ',' << center.y
                      << " samples=" << size*size*3 << " maxCodeError=" << worst << " meanCodeError=" << mean << '\n';
            check(worst<=7 && mean<1,"High-frequency panel lost detail or moved");
        }
    }
}

void nativePattern(const fs::path& path,int width,int height) {
    auto release=[](SDL_Surface* surface){SDL_DestroySurface(surface);};
    std::unique_ptr<SDL_Surface,decltype(release)> image(
        SDL_CreateSurface(width,height,SDL_PIXELFORMAT_RGBA32),release);
    check(bool(image),"Cannot allocate reference image");
    for (int y=0;y<height;++y) {
        auto* p=static_cast<uint8_t*>(image->pixels)+size_t(y)*image->pitch;
        for (int x=0;x<width;++x) {
            const bool redPixel=((x^y)&1)!=0;
            p[0]=redPixel ? 255 : 0;
            p[1]=0;
            p[2]=redPixel ? 0 : 255;
            p[3]=255;
            p+=4;
        }
    }
    check(SDL_SavePNG(image.get(),cosmic::pathToUtf8(path).c_str()),"Cannot write mip test pattern");
}

// A 512-pixel working image cannot resolve these one-texel transitions.
// Center each view on a mip-zero page seam and count displayed stripes,
// then inspect the same original after a cook and an indexed reopen.
void importedNativeDetail() {
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    Fixture f;
    f.options.textureSize=512;
    f.options.chartDensity=0;
    nativePattern(f.root/f.texture,8192,8192);
    nativePattern(f.root/"Odd.png",4095,1025);
    auto doc=change(model(),R"("asset":)",R"("extensionsRequired":["KHR_materials_unlit"],
        "extensionsUsed":["KHR_materials_unlit"],"asset":)");
    doc=change(doc,R"("name":"Tile",)",R"("name":"Tile","doubleSided":true,"extensions":{"KHR_materials_unlit":{}},)");
    doc=change(doc,R"("name":"Gold",)",R"("name":"Gold","doubleSided":true,"extensions":{"KHR_materials_unlit":{}},)");
    doc=change(doc,"[1,0.5,1,0.75]","[1,1,1,1]");
    doc=change(doc,R"("baseColorFactor":[0.85,0.62,0.07,1])",R"("baseColorTexture":{"index":3})");
    doc=change(doc,R"("textures":[{"source":0})",
        R"("samplers":[{"magFilter":9728,"minFilter":9728}],"textures":[{"source":0,"sampler":0})");
    doc=change(doc,R"({"source":2}])",R"({"source":2},{"source":3,"sampler":0}])");
    doc=change(doc,"],\n \"buffers\":[",",{\"uri\":\"Odd.png\"}],\n \"buffers\":[");
    write(f.original,doc);
    auto imported=f.create();
    check(imported->textureSize()==512 && !imported->approximate(),"Incorrect working resolution or fallback");
    const auto index=f.root/"Game.cindex";
    cc::StreamPack::saveNew(*imported,f.pack,index);
    auto stream=cc::StreamPack::open(f.pack,index,imported->stats().payloadBytes);
    auto selected=stream.prepare(cosmic::scene::Document::load(f.scene));
    for (size_t i=0;i<2;++i) {
        const auto& src=imported->materials()[i].data->native;
        check(src==selected->materials()[i].data->native &&
              image(src.maps[0].encoded)==read(f.root/(i ? fs::path("Odd.png") : f.texture)),
              "Original image or sampler factors changed during cooking");
    }
    auto session=cosmic::scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    const auto geometry=assets.geometry();
    const auto& native=geometry.nativeTextures;
    check(native && native->images.size()==2 && native->layers.size()==2 && native->sourceBytes &&
          native->images[0].width==8192 && native->images[0].height==8192 &&
          native->images[1].width==4095 && native->images[1].height==1025,
          "The upload lost a native image or changed its dimensions");
    for (const auto& map:native->images) {
        size_t bytes{};
        for (auto w=map.width,h=map.height;w||h;w>>=1,h>>=1)
            bytes+=4ull*std::max(1u,w)*std::max(1u,h);
        std::vector<uint8_t> rgba(bytes);
        map.decode(rgba);
        for (uint32_t y:{0u,127u,128u,map.height/2,map.height-1}) {
            for (uint32_t x:{0u,1023u,1024u,map.width/2,map.width-1}) {
                const auto* p=rgba.data()+4*(y*map.width+x);
                check(p[0]==255*((x^y)&1) && p[1]==0 && p[0]+p[2]==255 && p[3]==255,
                      "Native image mip zero changed during upload");
            }
        }
    }
    assets.publish();
    cosmic::RendererOptions options;
    options.validate=true;
    options.path=cosmic::RenderPath::Visibility;
    options.rays=cosmic::RayMode::Off;
    options.ambient=cosmic::AmbientMode::Off;
    options.antialiasing=cosmic::AntiAliasing::Off;
    options.optics=false;
    constexpr unsigned size=256;
    cosmic::Renderer renderer(cosmic::OffscreenTarget{size,size},geometry,
                              cosmic::standard::shaders(geometry),options);
    cosmic::View view{};
    view.verticalFovRadians=1.f;
    view.cut=view.resetTransport=true;
    view.lighting.sunLux=view.lighting.skyLux=0;
    view.lighting.ev100=10;
    for (unsigned i=0;i<2;++i) {
        view.eye={i ? -.375f : .625f,0,3};
        view.target=glm::vec3(view.eye.x,0,0);
        view.orthographicHeight=i ? 64.f/1025 : 128.f/8192;
        const auto display=renderer.renderMappedDisplay(view,assets.target());
        const auto pixel=[&](unsigned x,unsigned y) {
            const auto v=display[x+y*size];
            return int((v>>16)&255u)-int(v&255u);
        };
        unsigned horizontal{}, vertical{}, solid{};
        for (unsigned j=1;j<size;++j) {
            horizontal+=(pixel(j-1,123)>0)!=(pixel(j,123)>0);
            vertical+=(pixel(117,j-1)>0)!=(pixel(117,j)>0);
            solid+=std::abs(pixel(j,123))>48 && std::abs(pixel(117,j))>48;
        }
        const auto& map=native->images[i];
        std::cout << "Native mip zero " << map.width << " x " << map.height
                  << ", transitions X=" << horizontal << " Y=" << vertical << " solid=" << solid << '\n';
        const unsigned columns=i ? 128u : 64u, rows=i ? 32u : 64u;
        check(horizontal+2>=columns && horizontal<=columns+1 && vertical+2>=rows && vertical<=rows+1 &&
              solid>248,"Display cannot resolve native one-texel detail at the expected aspect ratio");
    }
}

// The four alpha samples have identical high bytes. A reduction to
// RGBA8 before the coverage test would show all four or none of them.
void importedNativePrecision() {
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    Fixture f;
    constexpr std::array<uint8_t,97> stripe{
        137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,4,0,0,0,1,16,6,
        0,0,0,169,172,211,142,0,0,0,40,73,68,65,84,120,156,99,96,229,252,39,160,18,86,207,
        200,202,245,79,80,37,188,254,31,43,247,63,33,149,8,32,159,231,159,176,74,100,253,63,0,155,
        181,10,101,252,237,229,41,0,0,0,0,73,69,78,68,174,66,96,130};
    write(f.root/f.texture,image(stripe));
    auto doc=change(model(),R"("asset":)",R"("extensionsRequired":["KHR_materials_unlit"],
        "extensionsUsed":["KHR_materials_unlit"],"asset":)");
    doc=change(doc,R"("name":"Tile",)",R"("name":"Tile","doubleSided":true,"extensions":{"KHR_materials_unlit":{}},)");
    doc=change(doc,R"("name":"Gold",)",R"("name":"Gold","doubleSided":true,"extensions":{"KHR_materials_unlit":{}},)");
    doc=change(doc,"[1,0.5,1,0.75]","[1,1,1,1]");
    doc=change(doc,R"("alphaCutoff":0.2)",R"("alphaCutoff":0.4985)");
    doc=change(doc,R"("baseColorFactor":[0.85,0.62,0.07,1])",R"("baseColorTexture":{"index":2})");
    doc=change(doc,R"("textures":[{"source":0})",
        R"("samplers":[{"magFilter":9728,"minFilter":9728}],"textures":[{"source":0,"sampler":0})");
    write(f.original,doc);
    auto imported=f.create();
    const auto index=f.root/"Game.cindex";
    cc::StreamPack::saveNew(*imported,f.pack,index);
    auto stream=cc::StreamPack::open(f.pack,index,imported->stats().payloadBytes);
    auto selected=stream.prepare(cosmic::scene::Document::load(f.scene));
    check(image(selected->materials()[0].data->native.maps[0].encoded)==image(stripe),
          "16-bit PNG was transcoded during cooking");
    auto session=cosmic::scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    const auto geometry=assets.geometry();
    const auto& native=geometry.nativeTextures;
    check(native && native->images.size()==2 && native->images[0].wide && !native->images[1].wide,
          "The upload lost the original channel depth");
    const auto& map=native->images[0];
    check(map.width==4 && map.height==1 && map.srgb,"Incorrect 16-bit image metadata");
    std::array<uint16_t,28> rgba{};
    map.decode({reinterpret_cast<uint8_t*>(rgba.data()),sizeof(rgba)});
    for (size_t i=0;i<4;++i)
        check(rgba[4*i]==0x0509+i && rgba[4*i+1]==0xfe10+i && rgba[4*i+2]==0x2456+i &&
              rgba[4*i+3]==(i%2 ? 0x7ffe : 0x7f01),"Lost 16-bit source precision");
    for (size_t i=4;i<7;++i)
        check(rgba[4*i+3]>=0x7f7f && rgba[4*i+3]<=0x7f80 &&
              rgba[4*i+1]>=0xfe0f && rgba[4*i+1]<=0xfe14,"Incorrect 16-bit mip filter");
    assets.publish();
    for (auto path:{cosmic::RenderPath::Forward,cosmic::RenderPath::GBuffer,cosmic::RenderPath::Visibility}) {
        cosmic::RendererOptions options;
        options.validate=true;
        options.path=path;
        options.rays=cosmic::RayMode::Off;
        options.ambient=cosmic::AmbientMode::Off;
        options.antialiasing=cosmic::AntiAliasing::Off;
        options.optics=false;
        constexpr unsigned size=256;
        cosmic::Renderer renderer(cosmic::OffscreenTarget{size,size},geometry,
                                  cosmic::standard::shaders(geometry),options);
        cosmic::View view{};
        view.verticalFovRadians=1.f;
        view.eye={.125f,0,3};
        view.target={.125f,0,0};
        view.orthographicHeight=2.5f;
        view.cut=view.resetTransport=true;
        view.lighting.sunLux=view.lighting.skyLux=0;
        view.lighting.ev100=10;
        const auto display=renderer.renderMappedDisplay(view,assets.target());
        unsigned mask{};
        for (unsigned i=0;i<4;++i) {
            const auto v=display[220*size+(i+1)*size/5];
            const unsigned r=(v>>16)&255, g=(v>>8)&255, b=v&255;
            if (g>std::max(r,b)+32) mask|=1u<<i;
        }
        std::cout << "16-bit coverage path=" << unsigned(path) << " visible bits=" << mask << '\n';
        check(mask==0b1010,"The GPU discarded the low byte of a 16-bit channel");
    }
}

// Two unlit surfaces have identical coverage and visible texels. Only
// the fully transparent texels differ. Fractional LOD blends a nearest
// mip-zero texel with the next level, so a hidden color leak is measurable.
void importedNativeCoverage() {
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    Fixture f;
    constexpr unsigned size=256;
    const auto pattern=[](const fs::path& path,bool hiddenBlue) {
        std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> image(
            SDL_CreateSurface(size,1,SDL_PIXELFORMAT_RGBA32),SDL_DestroySurface);
        check(bool(image),"Cannot allocate opacity test image");
        auto* p=static_cast<uint8_t*>(image->pixels);
        for (unsigned x=0;x<size;++x,p+=4) {
            const bool opaque=(x&1)!=0;
            p[0]=opaque || !hiddenBlue ? 255 : 0;
            p[1]=0;
            p[2]=opaque || !hiddenBlue ? 0 : 255;
            p[3]=opaque ? 255 : 0;
        }
        check(SDL_SavePNG(image.get(),cosmic::pathToUtf8(path).c_str()),"Cannot write opacity test image");
    };
    pattern(f.root/f.texture,true);
    pattern(f.root/"Clean.png",false);
    auto doc=change(model(),R"("asset":)",R"("extensionsRequired":["KHR_materials_unlit"],
        "extensionsUsed":["KHR_materials_unlit"],"asset":)");
    doc=change(doc,R"("alphaMode":"MASK","alphaCutoff":0.2,"normalTexture":{"index":2})",
        R"("alphaMode":"BLEND","doubleSided":true,"extensions":{"KHR_materials_unlit":{}})");
    doc=change(doc,"[1,0.5,1,0.75]","[1,1,1,1]");
    doc=change(doc,R"("name":"Gold",)",R"("name":"Gold","alphaMode":"BLEND","doubleSided":true,
        "extensions":{"KHR_materials_unlit":{}},)");
    doc=change(doc,R"("baseColorFactor":[0.85,0.62,0.07,1])",R"("baseColorTexture":{"index":3})");
    doc=change(doc,R"("textures":[{"source":0})",
        R"("samplers":[{"magFilter":9728,"minFilter":9986}],"textures":[{"source":0,"sampler":0})");
    doc=change(doc,R"({"source":2}])",R"({"source":2},{"source":3,"sampler":0}])");
    doc=change(doc,"],\n \"buffers\":[",",{\"uri\":\"Clean.png\"}],\n \"buffers\":[");
    write(f.original,doc);
    f.create()->saveNew(f.pack);
    auto session=cosmic::scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    const auto geometry=assets.geometry();
    assets.publish();
    cosmic::RendererOptions options;
    options.validate=true;
    options.gi=cosmic::GlobalIllumination::Environment;
    options.multisample=false;
    options.path=cosmic::RenderPath::Forward;
    options.rays=cosmic::RayMode::Off;
    options.ambient=cosmic::AmbientMode::Off;
    options.antialiasing=cosmic::AntiAliasing::Off;
    options.optics=false;
    cosmic::Renderer renderer(cosmic::OffscreenTarget{size,size},geometry,
                              cosmic::standard::shaders(geometry),options);
    cosmic::View view{};
    view.verticalFovRadians=1.f;
    view.eye={.125f,0,3};
    view.target={.125f,0,0};
    view.orthographicHeight=3.f;
    view.cut=view.resetTransport=true;
    view.lighting.sunLux=view.lighting.skyLux=0;
    view.lighting.ev100=10;
    const auto display=renderer.renderMappedDisplay(view,assets.target());
    unsigned peak{},low=255,high{};
    for (unsigned x=80;x<176;++x) {
        const auto a=display[64*size+x],b=display[191*size+x];
        for (unsigned channel=0;channel<24;channel+=8)
            peak=std::max(peak,unsigned(std::abs(int((a>>channel)&255)-int((b>>channel)&255))));
        low=std::min(low,(a>>16)&255u);
        high=std::max(high,(a>>16)&255u);
    }
    std::cout << "Coverage red " << low << ".." << high << ", hidden RGB difference " << peak << '\n';
    check(high>low+12 && low>12 && peak<4,"Transparent color leaked across mip levels");
}

// Black diffuse excludes albedo as a source of chroma. The two
// triangles have an independent red/blue map and a constant green F0.
void importedSpecular(bool rays) {
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    Fixture f;
    nativePattern(f.root/f.texture,40,40);
    auto doc=change(model(),R"("asset":)",R"(
        "extensionsRequired":["KHR_materials_pbrSpecularGlossiness"],
        "extensionsUsed":["KHR_materials_pbrSpecularGlossiness","KHR_texture_transform"],"asset":)");
    doc=change(doc,R"("name":"Tile",)",R"("name":"Tile","doubleSided":true,
        "extensions":{"KHR_materials_pbrSpecularGlossiness":{
        "diffuseTexture":{"index":1},"diffuseFactor":[0,0,0,1],"glossinessFactor":0.45,
        "specularGlossinessTexture":{"index":0,"extensions":{"KHR_texture_transform":{"offset":[0.125,0]}}}}},)");
    doc=change(doc,R"("name":"Gold",)",R"("name":"Gold","doubleSided":true,
        "extensions":{"KHR_materials_pbrSpecularGlossiness":{
        "diffuseFactor":[0,0,0,1],"glossinessFactor":0.45,"specularFactor":[0,1,0]}},)");
    doc=change(doc,R"("normalTexture":{"index":2},)","");
    doc=change(doc,R"("textures":[{"source":0})",
        R"("samplers":[{"magFilter":9728,"minFilter":9728}],"textures":[{"source":0,"sampler":0})");
    write(f.original,doc);
    auto imported=f.create();
    check(imported->material(1)->data->sampling.surface.secondary(),
          "Colored reflectance lost its independent UV transform");
    imported->saveNew(f.pack);
    auto session=cosmic::scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    const auto geometry=assets.geometry();
    assets.publish();
    for (auto path:{cosmic::RenderPath::Forward,cosmic::RenderPath::GBuffer,cosmic::RenderPath::Visibility}) {
        if (rays && path!=cosmic::RenderPath::Visibility) continue;
        cosmic::RendererOptions options;
        options.validate=true;
        options.path=path;
        options.rays=rays ? cosmic::RayMode::Automatic : cosmic::RayMode::Off;
        options.ambient=cosmic::AmbientMode::Off;
        options.antialiasing=cosmic::AntiAliasing::Off;
        options.optics=false;
        constexpr unsigned size=256;
        cosmic::Renderer renderer(cosmic::OffscreenTarget{size,size},geometry,
                                  cosmic::standard::shaders(geometry),options);
        cosmic::View view{};
        view.verticalFovRadians=1.f;
        view.eye={.125f,0,3};
        view.target={.125f,0,0};
        view.orthographicHeight=2.5f;
        view.cut=view.resetTransport=true;
        view.lighting.sunLux=12000;
        view.lighting.daylight.direction={0,.01f,1};
        view.lighting.skyLux=0;
        view.lighting.ev100=13;
        const auto measure=[&] {
            auto display=renderer.renderMappedDisplay(view,assets.target());
            unsigned reds{}, greens{}, blues{};
            for (auto v:display) {
                unsigned r=(v>>16)&255, g=(v>>8)&255, b=v&255;
                reds+=r>std::max(g,b)+32;
                blues+=b>std::max(r,g)+32;
                greens+=g>std::max(r,b)+32;
            }
            std::cout << "Specular RGB " << unsigned(path) << " red=" << reds << " blue=" << blues
                      << " green=" << greens << '\n';
            check(reds>3000 && blues>3000 && greens>6000,
                  "Specular color was discarded or reduced to a scalar");
            unsigned edges{};
            int prior=0;
            for (unsigned x=88;x<208;++x) {
                const auto p=display[192*size+x];
                const int next=int((p>>16)&255u)-int(p&255u);
                if (std::abs(next)<24) continue;
                if ((next>0 && prior<0) || (next<0 && prior>0)) ++edges;
                prior=next;
            }
            std::cout << "Specular detail transitions " << edges << '\n';
            check(edges>20,"The original specular stripe pattern lost high-frequency detail");
            // At pixel (192,192), the untransformed coordinates have
            // matching parity. Offsetting only the specular U by five
            // texels selects red.
            auto test=display[192*size+192];
            check(((test>>16)&255u)>(test&255u)+32,"Specular reflection used the diffuse UV layout");
            return edges;
        };
        const auto initialEdges=measure();
        if (!rays) {
            // Replacing the packed normal and gloss must preserve the
            // independently authored specular RGB texture. Its alternating
            // colors are finer than the 16-pixel working layer.
            const auto& layer=*assets.library().material(1);
            auto surface=layer.data->surface;
            for (size_t i=2;i<surface.size();i+=4) surface[i]=132;
            const cosmic::TexturePatch patch{layer.storage.slot,{},surface};
            renderer.replaceTextureLayers(assets.target().geometryKey(),std::array{patch});
            check(measure()==initialEdges,"A packed surface edit changed the independent specular map");
        }
        if (rays && renderer.canPathTrace()) {
            renderer.setPathTracing(true);
            measure();
        }
    }
}

void importedSurface(std::span<const cosmic::RenderPath> paths,bool rays) {
    Fixture f;
    auto doc=change(model(),R"("name":"Tile",)",R"("name":"Tile","doubleSided":true,"emissiveFactor":[1,0,0],)");
    doc=change(doc,R"("name":"Gold",)",R"("name":"Gold","emissiveFactor":[0,1,0],"normalTexture":{"index":2},
        "emissiveTexture":{"index":3,"extensions":{"KHR_texture_transform":{"offset":[1.125,1.125]}}},
        "occlusionTexture":{"index":3},)");
    doc=change(doc,R"({"source":2}])",R"({"source":2},{"source":3,"sampler":0}],
        "samplers":[{"magFilter":9728,"minFilter":9984,"wrapS":33071,"wrapT":33648}])");
    doc=change(doc,"],\n \"buffers\":[",",{\"uri\":\"Light.png\"}],\n \"buffers\":[");
    write(f.root/"Light.png",image(maskDark));
    write(f.original,doc);
    auto imported=f.create();
    imported->saveNew(f.pack);
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    auto session=cosmic::scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    const auto geometry=assets.geometry();
    const auto materials=assets.target().materials();
    check(geometry.extendedMaterials && geometry.lighting.rgba.empty() && materials.size()==2 &&
          geometry.nativeTextures && geometry.nativeTextures->layers[1].images[3] &&
          geometry.nativeTextures->layers[1].images[4] &&
          materials[1].sampling.emission.secondary() && !materials[1].sampling.occlusion.secondary() &&
          materials[0].lightingLayer==0 && materials[1].lightingLayer==0 &&
          materials[0].emission==glm::vec3(1,0,0) && materials[1].emission==glm::vec3(0,1,0) &&
          !assets.target().materialLights(),"Imported emission changed the area-light budget or layer layout");
    assets.publish();
    for (auto path:paths) {
        cosmic::RendererOptions options;
        options.validate=true;
        options.path=path;
        options.rays=rays ? cosmic::RayMode::Automatic : cosmic::RayMode::Off;
        options.ambient=cosmic::AmbientMode::Off;
        options.antialiasing=cosmic::AntiAliasing::Off;
        options.optics=false;
        constexpr unsigned width=256, height=192;
        cosmic::Renderer renderer(cosmic::OffscreenTarget{width,height},geometry,
                                  cosmic::standard::shaders(geometry),options);
        cosmic::View view{};
        view.verticalFovRadians=1.f;
        view.eye={.125f,0,3};
        view.target={.125f,0,0};
        view.cut=view.resetTransport=true;
        view.lighting.sunLux=0;
        view.lighting.skyLux=0;
        view.lighting.ev100=0;
        const auto lit=renderer.renderMappedDisplay(view,assets.target());
        unsigned redCount{}, greenCount{}, bands{}, longest{};
        bool prior{};
        for (unsigned y=0;y<height;++y) {
            unsigned runs{}, span{};
            for (unsigned x=0;x<width;++x) {
                const auto pixel=lit[y*width+x];
                const auto r=(pixel>>16)&255u, g=(pixel>>8)&255u;
                redCount+=r>g+32;
                const bool green=g>r+32;
                greenCount+=green;
                // Skip subpixel fragments along the triangle's outer
                // border and shared diagonal, particularly under MSAA.
                span=green ? span+1 : 0;
                runs+=span==12;
            }
            longest=std::max(longest,runs);
            bands+=runs && !prior;
            prior=runs!=0;
        }
        std::cout << "Surface " << unsigned(path) << " red=" << redCount << " green=" << greenCount
                  << " bands=" << bands << " runs=" << longest << '\n';
        check(redCount>300 && greenCount>300,"Missing constant or texture-modulated emission");
        // Offsets exceed one in both directions. Clamp selects one column
        // of the checker and mirror retains alternating horizontal bands.
        check(longest==1 && bands>=5,"Independent sampler edges or transformed UVs were lost");
        view.lighting.emissionScale=0;
        const auto dark=renderer.renderMappedDisplay(view,assets.target());
        for (auto pixel:dark) {
            const auto r=(pixel>>16)&255u, g=(pixel>>8)&255u;
            check(r<=g+32 && g<=r+32,"Emission survived zero scene emission scale");
        }
        view.lighting.emissionScale=1;
        const auto countRed=[](auto pixels) {
            return unsigned(std::ranges::count_if(pixels,[](uint32_t pixel) {
                return ((pixel>>16)&255u)>((pixel>>8)&255u)+32;
            }));
        };
        view.eye.z=-3;
        const auto behind=countRed(renderer.renderMappedDisplay(view,assets.target()));
        check(behind>redCount*9/10 && behind<redCount*11/10,
              "Back-face shading lost the double-sided normal-mapped surface");
        if (rays && renderer.canPathTrace()) {
            renderer.setPathTracing(true);
            view.eye.z=3;
            const auto traced=renderer.renderMappedDisplay(view,assets.target());
            check(countRed(traced)>redCount*9/10 && std::ranges::count_if(traced,[](uint32_t pixel) {
                return ((pixel>>8)&255u)>((pixel>>16)&255u)+32;
            })>greenCount*8/10,"Traced surfaces lost constant or texture-modulated emission");
        }
        // The same mesh must retain its framing as a parallel camera moves
        // down the optical axis, including beyond the old 150 m far plane.
        view.eye.z=3;
        view.nearClip=0;
        view.farClip=500;
        view.orthographicHeight=3.25f;
        const auto close=countRed(renderer.renderMappedDisplay(view,assets.target()));
        view.eye.z=350;
        const auto distant=countRed(renderer.renderMappedDisplay(view,assets.target()));
        check(close>1000 && distant>close*95/100 && distant<close*105/100,
              "Lit orthographic coverage changed with the camera distance");
        view.farClip=300;
        check(!countRed(renderer.renderMappedDisplay(view,assets.target())),
              "Orthographic rays ignored the far clip plane");
        view.orthographicHeight=0;
        view.nearClip=300;
        view.farClip=500;
        view.verticalFovRadians=.009f;
        check(countRed(renderer.renderMappedDisplay(view,assets.target()))>1000,
              "Perspective rays ignored the extended camera range");
        view.nearClip=400;
        check(!countRed(renderer.renderMappedDisplay(view,assets.target())),
              "Perspective rays ignored the near clip plane");
    }
}

void importedUnlit(std::span<const cosmic::RenderPath> paths,bool rays) {
    // Two halves of a square. One is a green checker with alpha cutouts.
    // The other gets its red tint and partial opacity from the vertices.
    Fixture f;
    auto doc=change(model(),R"("asset":)",R"("extensionsRequired":["KHR_materials_unlit"],
        "extensionsUsed":["KHR_materials_unlit"],"asset":)");
    doc=change(doc,R"("name":"Tile",)",R"("name":"Tile","doubleSided":true,"extensions":{"KHR_materials_unlit":{}},)");
    doc=change(doc,R"("name":"Gold",)",R"("name":"Gold","extensions":{"KHR_materials_unlit":{}},
        "alphaMode":"BLEND","emissiveFactor":[0,0,1],)");
    doc=change(doc,"[0.85,0.62,0.07,1]","[1,1,1,1]");
    doc=change(doc,R"("textures":[{"source":0})",
        R"("samplers":[{"magFilter":9728,"minFilter":9728}],"textures":[{"source":0,"sampler":0})");
    doc=change(doc,secondPart,R"({"attributes":{"POSITION":0,"TEXCOORD_0":1,"COLOR_0":4},"indices":3,"material":1})");
    // Enclose the card in a reversed, opaque outline. Its back faces must
    // reveal the original artwork, including under a mirrored root node.
    doc=change(doc,R"("children":[1])",R"("children":[1,2],"scale":[-1,1,1])");
    doc=change(doc,R"("mesh":0,"scale":[1,1,1]}])",R"("mesh":0,"scale":[1,1,1]},
        {"name":"Shell","mesh":1,"translation":[0,0,0.12],"rotation":[0,1,0,0]}])");
    doc=change(doc,R"(]}],
 "materials":[)",R"(]},{"name":"Outline","primitives":[
        {"attributes":{"POSITION":0},"indices":2,"material":2},
        {"attributes":{"POSITION":0},"indices":3,"material":2}]}],
 "materials":[)");
    doc=change(doc,R"("roughnessFactor":0.45}})",R"("roughnessFactor":0.45}},
        {"name":"Ink","extensions":{"KHR_materials_unlit":{}},"pbrMetallicRoughness":{"baseColorFactor":[0,0,1,1]}})");
    doc=change(doc,R"("byteLength":76}])",R"("byteLength":76},{"uri":"Color.bin","byteLength":16}])");
    doc=change(doc,R"("byteLength":12}])",R"("byteLength":12},{"buffer":1,"byteLength":16}])");
    doc=change(doc,R"("byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"}])",R"(
        "byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"},
        {"bufferView":2,"count":4,"componentType":5121,"normalized":true,"type":"VEC4"}])");
    constexpr std::array<uint8_t,16> color{255,0,0,96,255,0,0,96,255,0,0,96,255,0,0,96};
    write(f.root/"Color.bin",image(color));
    write(f.root/f.texture,image(maskDark));
    write(f.original,doc);
    f.create()->saveNew(f.pack);
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    auto session=cosmic::scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    const auto geometry=assets.geometry();
    const auto materials=assets.target().materials();
    check(materials.size()==3 && materials[0].parameters.y==float(cosmic::MaterialKind::unlit) && materials[0].alphaCutoff==.2f &&
          materials[1].sourceAlpha && !assets.target().materialLights(),"Invalid unlit material routes");
    check(materials[0].parameters.z==float(cosmic::UnlitTexture::BaseColor) &&
          materials[1].parameters.z==float(cosmic::UnlitTexture::FrontColor) &&
          materials[2].parameters.z==float(cosmic::UnlitTexture::FrontColor) && materials[2].needsCoverageTest() &&
          !geometry.opaqueQueries,"Unlit winding was lost during upload");
    for (const auto& m:materials)
        check(m.emission==glm::vec3(0) &&
              !m.lightingLayer && !m.emissive && !m.castShadow,"An unlit color entered light transport");
    assets.publish();
    for (auto path:paths) {
        cosmic::RendererOptions options;
        options.validate=true;
        options.path=path;
        options.rays=rays ? cosmic::RayMode::Automatic : cosmic::RayMode::Off;
        options.ambient=cosmic::AmbientMode::Off;
        options.antialiasing=cosmic::AntiAliasing::Off;
        options.optics=false;
        constexpr unsigned width=256,height=192;
        cosmic::Renderer renderer(cosmic::OffscreenTarget{width,height},geometry,
                                  cosmic::standard::shaders(geometry),options);
        cosmic::View view{};
        view.verticalFovRadians=1.f;
        view.eye={.125f,0,3};
        view.target={.125f,0,0};
        view.cut=view.resetTransport=true;
        view.lighting.sunLux=view.lighting.skyLux=view.lighting.emissionScale=0;
        view.lighting.ev100=10;
        auto measure=[&] {
            const auto pixels=renderer.renderMappedDisplay(view,assets.target());
            unsigned redPixels{},greenPixels{},clearPixels{},bluePixels{},redSum{},greenSum{};
            for (unsigned y=48;y<144;++y) for (unsigned x=80;x<176;++x) {
                const auto p=pixels[y*width+x];
                const auto r=(p>>16)&255u,g=(p>>8)&255u,b=p&255u;
                redPixels+=r>std::max(g,b)+24;
                greenPixels+=g>std::max(r,b)+24;
                bluePixels+=b>std::max(r,g)+24;
                clearPixels+=std::max({r,g,b})<8;
                redSum+=r;
                greenSum+=g;
            }
            std::cout << "Unlit " << unsigned(path) << " red=" << redPixels << " green=" << greenPixels
                      << " clear=" << clearPixels << " blue=" << bluePixels << '\n';
            if (view.eye.z>0)
                check(redPixels>500 && greenPixels>1200 && clearPixels>1000 && bluePixels<32,
                      "Unlit texture, vertex colors, face coverage or emission isolation was lost");
            else
                check(redPixels<32 && greenPixels>1200 && bluePixels>3000,
                      "The back view lost its double-sided checker or exposed the back of a blend");
            return std::array{redPixels,greenPixels,clearPixels,redSum,greenSum};
        };
        const auto dark=measure();
        view.lighting.sunLux=12000;
        view.lighting.emissionScale=10;
        view.lighting.daylight.direction={0,.1f,1};
        check(measure()==dark,"Illumination changed the unlit checker or blend");
        view.eye.z=-3;
        measure();
        if (rays && renderer.canPathTrace()) {
            renderer.setPathTracing(true);
            view.lighting.sunLux=view.lighting.emissionScale=0;
            measure();
            view.eye.z=3;
            // Stochastic camera rays must see the red face with the
            // authored vertex opacity (96/255), within sampling noise.
            const auto traced=measure();
            const float ratio=float(traced[0])/float(dark[0]);
            check(std::abs(ratio-96.f/255.f)<.06f,"Reference opacity lost the unlit vertex alpha");
        }
    }
}

void importedVertexPaint(std::span<const cosmic::RenderPath> paths,bool rays) {
    // The left card has linear RGB corners and a cutout driven solely by
    // vertex alpha. On the right a partially transparent green card precedes
    // a red one in the source but must be composited on top of it.
    Fixture f;
    constexpr std::array<uint8_t,16> color{255,0,0,255,0,255,0,255,0,0,255,255,255,255,255,0};
    write(f.root/"Color.bin",image(color));
    write(f.original,R"({
        "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1,2]}],
        "nodes":[{"mesh":0,"translation":[-1.08,0,0]},
                 {"mesh":1,"translation":[1.08,0,0.12]},
                 {"mesh":2,"translation":[1.08,0,0]}],
        "meshes":[
          {"name":"Paint","primitives":[{"attributes":{"POSITION":0,"COLOR_0":2},"indices":1,"material":0}]},
          {"name":"Front","primitives":[{"attributes":{"POSITION":0,"COLOR_0":2},"indices":1,"material":1}]},
          {"name":"Back","primitives":[{"attributes":{"POSITION":0},"indices":1,"material":2}]}],
        "materials":[
          {"name":"Mask","alphaMode":"MASK","alphaCutoff":0.6,"pbrMetallicRoughness":{"metallicFactor":0}},
          {"name":"Green","alphaMode":"BLEND","emissiveFactor":[0,1,0],
           "pbrMetallicRoughness":{"baseColorFactor":[0,0,0,0.5]}},
          {"name":"Red","alphaMode":"BLEND","emissiveFactor":[1,0,0],
           "pbrMetallicRoughness":{"baseColorFactor":[0,0,0,0.5]}}],
        "buffers":[{"uri":"Shape.bin","byteLength":76},{"uri":"Color.bin","byteLength":16}],
        "bufferViews":[{"buffer":0,"byteLength":64,"byteStride":16},
                       {"buffer":0,"byteOffset":64,"byteLength":12},{"buffer":1,"byteLength":16}],
        "accessors":[{"bufferView":0,"count":4,"componentType":5126,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]},
                     {"bufferView":1,"count":6,"componentType":5123,"type":"SCALAR"},
                     {"bufferView":2,"count":4,"componentType":5121,"normalized":true,"type":"VEC4"}]
    })");
    const auto source=f.create();
    source->saveNew(f.pack);
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    auto session=cosmic::scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    const auto geometry=assets.geometry();
    check(!geometry.vertexColors.empty() && geometry.vertexColorRanges.size()==1 &&
          geometry.vertices.size()==geometry.vertexColors.size()+6 && assets.target().materials()[1].sourceAlpha &&
          assets.target().materials()[2].sourceAlpha,"Colored and neutral mesh ranges were not compacted");
    assets.publish();
    for (auto path:paths) {
        cosmic::RendererOptions options;
        options.validate=true;
        options.path=path;
        options.rays=rays ? cosmic::RayMode::Automatic : cosmic::RayMode::Off;
        options.ambient=cosmic::AmbientMode::Off;
        options.antialiasing=cosmic::AntiAliasing::Off;
        options.optics=false;
        constexpr unsigned width=384, height=192;
        cosmic::Renderer renderer(cosmic::OffscreenTarget{width,height},geometry,
                                  cosmic::standard::shaders(geometry),options);
        cosmic::View view{};
        view.verticalFovRadians=1.f;
        view.eye={0,0,3};
        view.target={0,0,0};
        view.cut=view.resetTransport=true;
        view.lighting.sunLux=4;
        view.lighting.daylight.direction={0,.1f,1};
        view.lighting.skyLux=0;
        view.lighting.ev100=0;
        const auto lit=renderer.renderMappedDisplay(view,assets.target());
        unsigned redCount{},greenCount{},blueCount{},mixed{},faded{},clear{};
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            const auto pixel=lit[y*width+x];
            const auto r=(pixel>>16)&255u, g=(pixel>>8)&255u, b=pixel&255u;
            if (x<width/2) {
                redCount+=r>std::max(g,b)+32;
                greenCount+=g>std::max(r,b)+32;
                blueCount+=b>std::max(r,g)+32;
                if (x>=78 && x<100 && y>=44 && y<66) clear+=std::max({r,g,b})<8;
            } else {
                mixed+=g>r+8 && r>b+8;
                faded+=r>g+8 && g>b+8;
            }
        }
        std::cout << "Paint " << unsigned(path) << " rgb=" << redCount << ',' << greenCount << ',' << blueCount
                  << " mask=" << clear << " blend=" << mixed << ',' << faded << '\n';
        check(redCount>500 && greenCount>500 && blueCount>500 && clear>400,
              "Per-vertex RGB interpolation or alpha coverage was lost");
        check(mixed>3000 && faded>400,"Source alpha ordering or interpolated blend opacity was lost");
    }
}

void patternedLights(std::span<const cosmic::RenderPath> paths,bool rays) {
    Fixture f;
    auto mesh=change(model(),R"("alphaMode":"MASK","alphaCutoff":0.2,)","");
    mesh=change(mesh,"1,0.5,1,0.75","1,1,1,1");
    mesh=change(mesh,"0.85,0.62,0.07","0,0,1");
    write(f.original,mesh);
    write(f.root/f.texture,image(maskPink));
    (void)f.create();
    auto recipe=change(read(f.recipe),R"("select": "Tile")",
                       R"("select": "Tile", "surface":{"model":"emitter","nits":2})");
    recipe=change(recipe,R"("select": "Gold")",
                  R"("select": "Gold", "surface":{"model":"emitter","nits":2})");
    write(f.recipe,recipe);
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    auto session=cosmic::scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.recipe,2);
    const auto child=session.document().objects[1].transform.id;
    auto& scene=assets.target();
    const auto geometry=assets.geometry();
    const auto light=[&] {
        cosmic::scene::Object object{};
        object.name="Fill";
        object.light.emplace();
        session.create(session.revision(),std::move(object));
    };
    for (unsigned i=0;i<62;++i) light();
    assets.publish();
    cosmic::scene::validateLightBudget(session,scene);
    check(scene.materialLights()!=nullptr,"Two glowing sections lost their light extractor");
    cosmic::Lighting lighting{};
    scene.materialLights()->bind(scene,lighting);
    check(lighting.points.size()==2 && lighting.triangles.size()==2 && lighting.emitterPaint.size()==2 &&
          lighting.points[0].emitterMaterial!=lighting.points[1].emitterMaterial &&
          lighting.points[1].intensity.b>lighting.points[1].intensity.r,
          "Patterned and blue sections collapsed into one light");
    light();
    assets.publish();
    cosmic::scene::validateLightBudget(session,scene);
    check(cosmic::scene::measureLightBudget(session,scene).required()==65,
          "The light budget lost an emitter across a page boundary");
    session.setComponents(session.revision(),session.world().find(child),cosmic::scene::Mesh{1,{1,1}},{},{});
    assets.publish();
    cosmic::scene::validateLightBudget(session,scene);
    lighting={};
    scene.materialLights()->bind(scene,lighting);
    check(lighting.points.size()==1 && lighting.triangles.size()==2,
          "Repeated material bindings on one object consumed extra light slots");
    session.undo(session.revision());
    session.undo(session.revision());
    assets.publish();
    for (auto path:paths) {
        cosmic::RendererOptions options;
        options.validate=true;
        options.path=path;
        options.rays=rays ? cosmic::RayMode::Automatic : cosmic::RayMode::Off;
        options.ambient=cosmic::AmbientMode::Off;
        options.antialiasing=cosmic::AntiAliasing::Off;
        options.optics=false;
        cosmic::Renderer renderer(cosmic::OffscreenTarget{256,192},geometry,cosmic::standard::shaders(geometry),options);
        cosmic::View view{};
        view.eye={.125f,0,3};
        view.target={.125f,0,0};
        view.verticalFovRadians=1;
        view.cut=view.resetTransport=true;
        view.lighting.sunLux=view.lighting.skyLux=0;
        view.lighting.ev100=0;
        auto inspect=[&] {
            unsigned green{},magenta{},bluePixels{};
            for (auto pixel:renderer.renderMappedDisplay(view,scene)) {
                const auto r=(pixel>>16)&255u,g=(pixel>>8)&255u,b=pixel&255u;
                green+=g>r+20 && g>b+20;
                magenta+=r>g+20 && b>g+20;
                bluePixels+=b>r+30 && b>g+30;
            }
            std::cout << "Emitter pattern " << unsigned(path) << " green=" << green
                      << " magenta=" << magenta << " blue=" << bluePixels << '\n';
            check(green>120 && magenta>120 && bluePixels>600,"Glowing sections lost UV variation or distinct colors");
        };
        inspect();
        // Both material IDs must still resolve beyond an 8-bit emitter index.
        const std::vector<cosmic::PointLight> padding(257,cosmic::PointLight{});
        view.lighting.points=padding;
        inspect();
        if (rays && renderer.canPathTrace()) { renderer.setPathTracing(true); inspect(); }
    }
}

void projectResidency() {
    Fixture f;
    f.options.textureSize=17;
    write(f.root/f.texture,image(maskPink));
    auto library=f.create();
    cc::Loader loader(2);
    auto recipe=f.recipe;
    for (const auto& tint:{"0.01,0.02,0.95","0.16,0.96,0.05"}) {
        const auto stem=std::to_string(library->meshes().size());
        const auto name=stem+".gltf";
        write(f.source/name,change(model(),"0.85,0.62,0.07",tint));
        const auto next=f.directory/(stem+".json");
        library=loader.addSource(recipe,"Source/"+name,next,{},library);
        recipe=next;
    }
    check(library->stats().pixelStreams==4 && library->materials().size()==6,
          "The project did not deduplicate its common cutout");
    library->saveNew(f.pack);
    cosmic::scene::Document doc;
    std::vector<uint32_t> layers;
    for (const auto& item:library->meshes()) {
        cosmic::scene::Object object{{++doc.lastId,0,glm::mat4(1)},"Tile",cosmic::scene::Mesh{item.id,item.materials}};
        object.transform.local[3].x=float(layers.size())*8;
        doc.objects.push_back(std::move(object));
        layers.push_back(library->material(item.materials[1])->storage.slot);
    }
    const auto mask=library->materials()[0].storage.slot;
    const auto pack=cc::Library::open(f.pack);
    {
        // A project can contain several imported models when neither
        // viewport has placed one. Exercise the exact Studio upload path.
        const cc::SceneAssets empty({library,cosmic::scene::Document{}});
        cc::ModelUpload background;
        background.build(empty);
        const auto blank=background.geometry();
        check(blank.backgroundOnly && blank.vertices.empty() && !blank.nativeTextures,
              "Empty editable view uploaded unplaced models");
        auto last=doc;
        last.objects.erase(last.objects.begin(),last.objects.end()-1);
        const cc::SceneAssets selected({library,last}),all({library,doc});
        cc::ModelUpload single;
        single.build(selected);
        const auto geometry=single.geometry();
        check(!geometry.backgroundOnly && selected.meshes().size()==1 && selected.materials().size()==2 &&
              selected.usage().pixelStreams==2 && geometry.nativeTextures &&
              geometry.nativeTextures->layers.size()==2 && single.bound.target->materials().size()==2,
              "Editable upload included materials belonging to unplaced models");
        cosmic::scene::Session world(std::move(last));
        world.setCatalog(world.revision(),library->catalog());
        single.bound.publish(world);
        check(single.bound.target->find({doc.objects.back().transform.id,0}).has_value(),
              "Selected model did not publish its remapped slots");
        std::vector<cosmic::TexturePatch> edits;
        check(cc::ModelUpload::compare(selected,all,edits)==cc::ModelUpload::Change::Layout &&
              cc::ModelUpload::compare(selected,cc::SceneAssets({pack,world.document()}),edits)==cc::ModelUpload::Change::Layers &&
              edits.empty(),"Editable dependency or unchanged reimport lost its layout");
    }
    const auto pairBytes=2*cosmic::mips::chainBytes(17);
    const cc::TexturePolicy policy{pairBytes*3,4*17*4,4};
    const auto compact=cc::ModelUpload::texturePlan(pack->materials(),17,{pairBytes*2,4*17,4});
    check(compact.source && compact.source->compactNative,"A tight budget did not reuse native coverage");
    auto legacy=std::vector<cc::Material>(pack->materials().begin(),pack->materials().end());
    for (auto& material:legacy) {
        auto pixels=std::make_shared<cc::Pixels>(*material.data);
        pixels->native={};
        material.data=std::move(pixels);
    }
    bool refused=false;
    try { (void)cc::ModelUpload::texturePlan(legacy,17,{pairBytes*2,4*17,4}); }
    catch (const std::length_error&) { refused=true; }
    check(refused,"A budget with only a pinned layer and a spare must be rejected");
    reject([&] { (void)cc::ModelUpload::texturePlan(pack->materials(),17,{pairBytes*3,4*17-1,4}); });
    cosmic::scene::Session session(std::move(doc));
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    cc::RenderAssets assets(session,session.revision(),f.pack,2,{}, {},policy);
    cosmic::RendererOptions options;
    options.validate=true;
    options.rays=cosmic::RayMode::Off;
    options.ambient=cosmic::AmbientMode::Off;
    options.antialiasing=cosmic::AntiAliasing::Off;
    options.optics=false;
    auto geometry=assets.geometry();
    check(geometry.textures && geometry.baseColor.size==4 && geometry.surface.size==4 &&
          geometry.baseColor.rgba.size()==4*4*4*4,"Incorrect resident page dimensions for a 17 x 17 source");
    check(geometry.textures->compactNative && geometry.nativeTextures &&
          std::ranges::all_of(geometry.nativeTextures->layers,[](const auto& layer){ return layer.active; }),
          "A relaxed detail budget requested duplicate copies of native project textures");
    // Exercise the noncompact source contract as a control. The subsequent
    // library reload must return to the project's native-only layout.
    auto working=std::make_shared<cosmic::TextureSource>(*geometry.textures);
    working->compactNative=false;
    geometry.textures=std::move(working);
    cosmic::Renderer renderer(cosmic::OffscreenTarget{128,128},geometry,cosmic::standard::shaders(geometry),options);
    assets.releaseUpload();
    geometry={};
    assets.publish();
    const auto initial=renderer.textureStats();
    check(initial.streaming && initial.layers==4 && initial.capacity==2 && initial.pinned==1 &&
          renderer.textureResident(mask) && initial.detailBytes==policy.detailBytes,
          "Project textures did not enter the requested pool");
    auto focus=[&](uint32_t index,uint32_t capacity=2) {
        cosmic::View view{};
        view.verticalFovRadians=1;
        view.eye={float(index)*8,0,3};
        view.target={float(index)*8,0,0};
        view.lighting.sunLux=2000;
        view.lighting.skyLux=900;
        view.lighting.ev100=9;
        const auto end=Clock::now()+std::chrono::seconds(30);
        do {
            const auto prior=renderer.textureStats().bytesUploaded;
            (void)renderer.renderMappedDisplay(view,assets.target());
            const auto next=renderer.textureStats();
            check(!next.failed && next.bytesUploaded-prior<=policy.bytesPerFrame &&
                  next.resident<=capacity && renderer.textureResident(mask),"Texture budget or exact coverage violated");
            if (renderer.textureResident(layers[index])) return;
        } while (Clock::now()<end);
        throw std::runtime_error("Camera did not promote the visible material");
    };
    for (uint32_t index:{0u,2u,1u,0u}) focus(index);
    const auto end=renderer.textureStats();
    check(end.evictions>=3 && end.promotions>=4 && !renderer.textureResident(layers[1]) &&
          !renderer.textureResident(layers[2]),"Stale project texture pages survived a camera change");
    // A changed page must replace the immutable source as one unit.
    write(f.source/"Panel.gltf",change(model(),"0.85,0.62,0.07","0.65,0.42,0.97"));
    assets.requestLibrary(recipe);
    const auto result=assets.waitForReload(renderer,std::chrono::seconds(30));
    if (result && result->error) std::rethrow_exception(result->error);
    check(result && result->state==ReloadState::Replaced && renderer.textureStats().streaming,
          "A hot edit left the old detail source attached");
    assets.publish();
    const auto revision=renderer.textureStats().revision;
    for (uint32_t index:{0u,2u,1u,0u}) focus(index,4);
    const auto native=renderer.textureStats();
    check(native.capacity==4 && native.pinned==4 && native.resident==4 && native.wanted==4 &&
          !native.feedback && !native.bytesUploaded && !native.promotions && !native.evictions &&
          !native.loading && !native.missing && native.revision==revision,
          "Camera changes invalidated or transferred immutable native project textures");
    renderer.waitIdle();
    std::cout << "Project texture pool " << end.detailBytes << " detail bytes, " << end.promotions
              << " promotions, " << end.evictions << " evictions\n";
}

void sharedPack(cosmic::RayMode backend,bool residentOnly) {
    Fixture f;
    // Test both APIs against a fresh import. A raw game-side RGBA8 edit
    // supplies final bytes, so use identity factors for that comparison.
    // The full-resolution update must also match non-unit linear factors.
    const auto source=residentOnly ? change(model(),"[1,0.5,1,0.75]","[1,1,1,1]") : model();
    write(f.original,source);
    const auto first = f.create();
    const auto recipe = f.directory/"Both.json";
    write(f.source/"Second.gltf",change(source,"Tex%20%C3%A9.png","Second.png"));
    write(f.source/"Second.png",image(blue));
    cc::Loader loader(2);
    auto library = loader.addSource(f.recipe,"Source/Second.gltf",recipe,{},first);
    library->saveNew(f.pack);
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    auto session = cosmic::scene::Session::load(f.scene);
    const auto child = session.document().objects[1].transform.id;
    const auto camera = session.document().objects[2].transform.id;
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    const auto geometry = assets.geometry();
    const auto materials=assets.target().materials();
    check(materials.size()==assets.library().materials().size(),"Lost material bindings");
    for (size_t i=0;i<materials.size();++i) {
        const auto& pixels=*assets.library().materials()[i].data;
        const auto& material=materials[i];
        if (pixels.decal) check(material.decal,"Water response replaced decal opacity");
        else check(material.parameters.z==(pixels.cutoff>0 ? 0.f : 1.f) && material.parameters.w==pixels.cutoff,
                   "Game lighting lost water response or cutout coverage");
    }
    check(geometry.vertices.size() == 6 && geometry.indices.size() == 6 &&
          geometry.extendedMaterials && geometry.singleSided && geometry.nativeTextures &&
          geometry.nativeTextures->images.size()==3 && geometry.nativeTextures->layers.size()==2 &&
          geometry.baseColor.rgba.size() == 2*16*16*4 &&
          geometry.surface.rgba.size() == 2*16*16*4 &&
          geometry.surfaces && geometry.surfaces->ranges.size() == 2,"Upload expanded shared streams");
    cosmic::RendererOptions options;
    options.validate = true;
    options.rays = backend;
    options.ambient = cosmic::AmbientMode::Off;
    options.antialiasing = cosmic::AntiAliasing::Off;
    options.optics = false;
    cosmic::Renderer renderer(cosmic::OffscreenTarget{320,180},geometry,cosmic::standard::shaders(geometry),options);
    assets.releaseUpload();
    const auto capture = [&](uint64_t id) {
        const auto& mesh = *assets.library().mesh(id);
        session.setComponents(session.revision(),session.world().find(child),
                              cosmic::scene::Mesh{id,mesh.materials},{},{});
        assets.publish();
        cosmic::View view{};
        view.setCamera(cosmic::scene::cameraPose(session,session.world().find(camera)));
        view.lighting.sunLux = 2000;
        view.lighting.skyLux = 900;
        view.lighting.ev100 = 9;
        view.cut = true;
        const auto file = f.root/"Shared.png";
        const auto path = cosmic::pathToUtf8(file);
        check(renderer.render(view,assets.target(),path.c_str()),"Shared image failed");
        renderer.waitIdle();
        return read(file);
    };
    unsigned revision = 0;
    const auto reload = [&](ReloadState state, uint32_t layers) {
        library = loader.open(recipe,library);
        const auto next = f.root/(std::to_string(++revision)+".cpack");
        library->saveNew(next);
        // Test-only pack path in the private fixture. No worker is active
        // while switching the input for the next explicit reload.
        fs::copy_file(next,f.pack,fs::copy_options::overwrite_existing);
        const auto request = assets.requestReload();
        const auto end = Clock::now()+std::chrono::seconds(30);
        while (Clock::now() < end) {
            if (const auto result = assets.poll(renderer)) {
                if (result->error) std::rethrow_exception(result->error);
                check(result->request == request && result->stats.packed && result->state == state &&
                      result->stats.pixelStreams == layers && result->stats.geometryStreams == 1,
                      "Wrong packed reload plan");
                if (state == ReloadState::Patched)
                    check(result->patchedLayers == 1 && result->patchedBytes == 16*16*4 && result->patchedNativeBytes==4,
                          "Shared texture was patched more than once");
                if (state == ReloadState::Unchanged)
                    check(result->stats.meshesReused == 2 && result->stats.materialsReused == 4,
                          "Identical pack was rebuilt before the upload");
                return;
            }
            std::this_thread::yield();
        }
        throw std::runtime_error("Shared pack reload timeout");
    };
    const auto original = capture(1);
    check(capture(2) == original,"Alias changed material or geometry");
    reload(ReloadState::Unchanged,2);
    write(f.source/"Second.png",image(red));
    const auto priorSplit=library;
    reload(ReloadState::Replaced,3);
    {
        cosmic::scene::Document placed;
        placed.objects.emplace_back().mesh=cosmic::scene::Mesh{2,library->mesh(2)->materials};
        const cc::SceneAssets oldArt({priorSplit,placed}),newArt({library,placed});
        std::vector<cosmic::TexturePatch> edits;
        check(cc::ModelUpload::compare(oldArt,newArt,edits)==cc::ModelUpload::Change::Layers &&
              edits.size()==1 && edits.front().layer==0 && edits.front().native,
              "Texture-only reimport used a global slot for a local viewport");
        placed.objects.front().mesh=cosmic::scene::Mesh{1,library->mesh(1)->materials};
        check(cc::ModelUpload::compare(cc::SceneAssets({priorSplit,placed}),cc::SceneAssets({library,placed}),edits)==
              cc::ModelUpload::Change::Layers && edits.empty(),"Unused texture edits invalidated selected geometry");
    }
    const auto revised = capture(2);
    check(revised != original && capture(1) == original,"Detached texture modified the other material");
    write(f.source/f.texture,image(red));
    reload(ReloadState::Replaced,2);
    check(capture(1) == revised && capture(2) == revised,"Merged alias used the wrong texture");
    const auto warmLibrary=library;
    const auto warm = assets.library().material(1)->data;
    write(f.source/f.texture,image(blue));
    write(f.source/"Second.png",image(blue));
    reload(ReloadState::Patched,2);
    check(capture(2) == original && capture(1) == original,"Shared upload did not reach both assets");

    // Consecutive changes with no intervening render own one staging
    // buffer at most. Destroy caller storage immediately after enqueue.
    const auto bytes = renderer.memoryStats().allocatedBytes();
    const auto changeLayer = [&](const cc::Pixels& layer) {
        auto temporary = layer.color;
        cosmic::TexturePatch edit{assets.library().material(1)->storage.slot,temporary,{}};
        if (!residentOnly) {
            const bool hot=&layer==warm.get();
            std::vector<cosmic::TexturePatch> full;
            auto mode=cc::ModelUpload::compare(hot ? *library : *warmLibrary,hot ? *warmLibrary : *library,full);
            check(mode==cc::ModelUpload::Change::Layers && full.size()==1 && full[0].layer==edit.layer &&
                  full[0].native && !full[0].native->rebuild && full[0].native->images.size()==1,
                  "A single native image change rebuilt shared layers");
            edit.native=full[0].native;
        }
        renderer.replaceTextureLayers(assets.target().geometryKey(),std::array{edit});
        std::ranges::fill(temporary,0);
    };
    const auto& cool = *assets.library().material(1)->data;
    changeLayer(*warm);
    const auto staging = renderer.memoryStats().allocatedBytes();
    check(staging > bytes,"Dropped upload storage before completion");
    for (unsigned i = 0; i < 16; ++i) {
        changeLayer(i%2 ? *warm : cool);
        check(renderer.memoryStats().allocatedBytes() == staging,"Accumulated upload buffers");
    }
    renderer.setAllocationLimit(1);
    try {
        changeLayer(cool);
        throw std::runtime_error("Accepted a denied texture change");
    } catch (const cosmic::AllocationLimitExceeded&) {}
    renderer.setAllocationLimit(0);
    check(capture(1) == revised && renderer.memoryStats().allocatedBytes() == bytes,
          "Rejected upload changed submitted pixels or retained storage");
    changeLayer(cool);
    renderer.waitIdle();
    check(renderer.memoryStats().allocatedBytes()==bytes,"Idle retained an upload");
    check(capture(2)==original,"Restoring the original layer changed its rendered image");
    changeLayer(*warm); // Renderer teardown must also drain the pending work.
    std::cout << "Packed aliases shared, split, merged and patched correctly\n";
}

void verify(unsigned cycles, cosmic::RayMode backend, bool audit) {
    Fixture f;
    const auto original = f.create();
    cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
    auto session = cosmic::scene::Session::load(f.scene);
    const auto& objects = session.document().objects;
    check(objects.size() == 3 && objects[1].mesh && objects[2].camera,"Invalid imported fixture");
    const auto parentId = objects[0].transform.id;
    const auto childId = objects[1].transform.id;
    const auto cameraId = objects[2].transform.id;
    cc::RenderAssets assets(session,session.revision(),f.recipe,2);
    cosmic::RendererOptions options;
    options.validate = true;
    options.rays = backend;
    options.viewportCapacity = 1;
    options.ambient = cosmic::AmbientMode::Off;
    options.antialiasing = cosmic::AntiAliasing::Off;
    options.optics = false;
    const auto geometry = assets.geometry();
    cosmic::Renderer renderer(cosmic::OffscreenTarget{320,180},geometry,cosmic::standard::shaders(geometry),options);
    assets.releaseUpload();
    check(renderer.usesGeometry(assets.target().geometryKey()) &&
          !renderer.usesGeometry(std::make_shared<cosmic::GeometryIdentity>()) &&
          !renderer.usesGeometry({}),"Wrong renderer library identity");
    check(!assets.pending() && !assets.poll(renderer),"Unexpected reload at startup");
    check(!assets.waitForReload(renderer,std::chrono::seconds(1)),"Idle wait returned an asset");
    reject([&] { (void)assets.waitForReload(renderer,std::chrono::milliseconds(-1)); });
    const auto camera = [&] {
        cosmic::View view{};
        view.setCamera(cosmic::scene::cameraPose(session,session.world().find(cameraId)));
        view.lighting.sunLux = 2000;
        view.lighting.skyLux = 900;
        view.lighting.ev100 = 9;
        return view;
    };
    const auto capture = [&](bool cut = true) {
        assets.publish();
        auto view = camera();
        view.cut = cut;
        const auto imageFile = f.root/"Render.png";
        const auto path = cosmic::pathToUtf8(imageFile);
        check(renderer.render(view,assets.target(),path.c_str()),"Offscreen frame failed");
        renderer.waitIdle();
        return read(imageFile);
    };
    const auto await = [&](uint64_t token, ReloadState expected) {
        const auto start = Clock::now();
        check(assets.pending(),"Lost reload request");
        while (Clock::now()-start < std::chrono::seconds(30)) {
            if (auto result = assets.poll(renderer)) {
                if (result->error && expected != ReloadState::Failed) std::rethrow_exception(result->error);
                check(result->request == token && result->state == expected && !assets.pending() &&
                      !assets.poll(renderer),"Superseded or incorrect load result");
                std::cout << "Reload " << token << " prepare="
                          << std::chrono::duration<double,std::milli>(result->preparation).count()
                          << " ms install=" << std::chrono::duration<double,std::milli>(result->installation).count()
                          << " ms patched=" << result->patchedBytes << " bytes\n";
                return *result;
            }
            std::this_thread::yield();
        }
        throw std::runtime_error("Reload timed out");
    };
    // Both in-flight slots acquire their capture buffers lazily. Compare
    // allocation counts at the same point after every full replacement.
    const auto record=[&](std::string_view stage,unsigned pass) {
        const auto memory=renderer.memoryStats();
        if (audit) {
            std::cout << "Memory " << stage << ' ' << pass << " total=" << memory.allocatedBytes()
                      << " transient=" << memory.transientBytes;
            for (const auto& allocation:renderer.frameBuffers())
                std::cout << ' ' << allocation.name << '=' << allocation.bytes;
            for (const auto& image:memory.attachments)
                std::cout << " target/" << image.name << '=' << image.bytes;
            std::cout << std::endl;
        }
        return memory.allocatedBytes();
    };
    const auto firstImage = capture();
    const auto firstBytes = record("warm",0);
    const auto initial = capture();
    const auto bytes = record("warm",1);
    std::cout << "First two captures " << firstImage.size() << " vs " << initial.size()
              << " same=" << (firstImage == initial) << " allocations=" << firstBytes << " vs " << bytes << '\n';
    const auto stationaryLayout=renderer.frameBuffers();
    check(initial == capture(),"Successive unchanged captures differ");
    const auto firstScene = assets.target().id();
    const auto first = assets.target().find({childId,0}).value();
    const auto version = renderer.info().geometryRevision;
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        (void)assets.requestReload();
        const auto token = assets.requestReload();
        auto complete = assets.waitForReload(renderer,std::chrono::milliseconds::zero());
        if (!complete) {
            check(assets.pending(),"Zero wait discarded a request");
            complete = assets.waitForReload(renderer,std::chrono::seconds(30));
        }
        check(complete && complete->request == token && complete->state == ReloadState::Unchanged &&
              !assets.pending() && !assets.poll(renderer),"Offline wait accepted the wrong request");
    }
    const auto same = await(assets.requestReload(),ReloadState::Unchanged);
    check(same.stats.materialsReused == 2 && !same.stats.imagesDecoded && !same.stats.chartsBaked &&
          !same.installation.count() &&
          renderer.info().geometryRevision == version && assets.target().contains(first),"Unchanged reload replaced geometry");

    // A pack with identical pixels must still become the new source.
    // Exercise both rollback and supersession with the old recipe broken.
    original->saveNew(f.pack);
    reject([&] { (void)assets.requestLibrary({}); });
    await(assets.requestLibrary(f.pack),ReloadState::Unchanged);
    write(f.source/f.texture,"partial image");
    check(bool(await(assets.requestLibrary(f.recipe),ReloadState::Failed).error),"Lost replacement error");
    await(assets.requestReload(),ReloadState::Unchanged);
    (void)assets.requestLibrary(f.recipe);
    await(assets.requestReload(),ReloadState::Unchanged);
    write(f.source/f.texture,image(blue));
    await(assets.requestLibrary(f.recipe),ReloadState::Unchanged);

    // A project edit can supersede a completed but unconsumed result.
    // The later failed decode proves the stale pack did not become active.
    const auto stale = assets.requestLibrary(f.pack);
    session.select(session.revision(),session.world().find(childId));
    await(stale,ReloadState::Stale);
    const auto oldPlay = assets.requestReload();
    session.enterPlay(session.revision());
    await(oldPlay,ReloadState::Stale);
    const auto revision = session.revision();
    const auto checkOld = [&] {
        check(renderer.info().geometryRevision == version,"Rejected change advanced GPU generation");
        check(assets.target().id() == firstScene && assets.target().contains(first),"Rejected change replaced target");
        check(assets.library().digest() == original->digest(),"Rejected change replaced library");
        check(session.revision() == revision,"Rejected change altered revision");
        check(capture() == initial,"Rejected change altered captured pixels");
        check(renderer.memoryStats().allocatedBytes() == bytes,"Rejected change altered memory usage");
    };
    checkOld();
    write(f.source/f.texture,"partial image");
    check(bool(await(assets.requestReload(),ReloadState::Failed).error),"Lost decode error");
    checkOld();
    write(f.source/f.texture,image(red));
    const auto recipe = read(f.recipe);
    write(f.recipe,change(recipe,R"("name": "Panel")",R"("name": "Replacement")"));
    check(bool(await(assets.requestReload(),ReloadState::Failed).error),"Accepted incompatible layout");
    checkOld();
    write(f.recipe,recipe);
    const auto deny = [&] {
        renderer.setAllocationLimit(1);
        auto failed = await(assets.requestReload(),ReloadState::Failed);
        check(bool(failed.error),"Missing allocation failure");
        try {
            std::rethrow_exception(failed.error);
        } catch (const cosmic::AllocationLimitExceeded&) {}
        renderer.setAllocationLimit(0);
        checkOld();
    };
    deny();
    write(f.source/"Shape.bin",shape(-.6f));
    deny();
    write(f.source/"Shape.bin",shape());
    const auto& key = assets.target().geometryKey();
    const auto& pixels = assets.library().materials()[0].data->color;
    const cosmic::TexturePatch valid{0,pixels,{}};
    const auto invalid = [&](const cosmic::GeometryKey& expected, auto patches) {
        try {
            renderer.replaceTextureLayers(expected,patches);
            throw std::runtime_error("Invalid texture batch accepted");
        } catch (const std::invalid_argument&) {}
    };
    invalid({},std::array{valid});
    invalid(std::make_shared<cosmic::GeometryIdentity>(),std::array{valid});
    invalid(key,std::array<cosmic::TexturePatch,0>{});
    invalid(key,std::array{valid,valid});
    invalid(key,std::array{valid,cosmic::TexturePatch{1,{},std::span(pixels).first(3)}});
    invalid(key,std::array{valid,cosmic::TexturePatch{2,{},pixels}});
    invalid(key,std::array{cosmic::TexturePatch{0,{},{}}});
    checkOld();

    const auto parent = session.world().find(parentId);
    auto pose = session.world().local(parent);
    const auto rest = pose;
    // A transform change reserves a second, independently fenced ray
    // snapshot (and hardware TLAS scratch). Exercise that exact transition
    // with no texture edits before comparing the two patch frame slots.
    auto motion=rest;
    motion[3].x+=.25f;
    session.simulate(std::array{cosmic::scene::TransformEdit{parent,motion,{}}});
    assets.publish();
    session.simulate(std::array{cosmic::scene::TransformEdit{parent,rest,{}}});
    check(capture()==initial,"Motion warm-up changed the restored image");
    const auto motionFirst=record("motion",0);
    const auto firstLayout=renderer.frameBuffers();
    check(capture()==initial,"Motion warm-up changed the second frame slot");
    const auto motionSecond=record("motion",1);
    const auto secondLayout=renderer.frameBuffers();
    const auto dynamicBytes=[](const auto& layout) {
        uint64_t total{};
        for (const auto& item:layout)
            if (item.name.ends_with("/rayInstances") || item.name.ends_with("/rayTop") ||
                item.name.ends_with("/rayScratch")) total+=item.bytes;
        return total;
    };
    check(motionFirst-dynamicBytes(firstLayout)==bytes-dynamicBytes(stationaryLayout) &&
          motionSecond-dynamicBytes(secondLayout)==bytes-dynamicBytes(stationaryLayout),
          "An unexpected frame resource changed while retiring a ray snapshot");
    bool matchedFirst=true,matchedSecond=true;
    const auto replace = [&](unsigned index) {
        const auto old = assets.target().find({childId,0}).value();
        const auto identity = renderer.info().geometryRevision;
        write(f.source/f.texture,image(index%2 ? blue : red));
        for (int i = 0; i < 32; ++i) (void)assets.requestReload();
        const auto latest = assets.requestReload();
        // Advance the play world after scheduling, before polling.
        pose[3].x = .15f+.005f*float(index%10);
        session.simulate(std::array{cosmic::scene::TransformEdit{parent,pose,{}}});
        const auto report = await(latest,ReloadState::Patched);
        check(report.stats.meshesReused == 1 && report.stats.materialsReused == 1 && !report.stats.chartsBaked &&
              report.stats.imagesDecoded == 1 && renderer.info().geometryRevision == identity+1 &&
              report.patchedBytes == 16*16*4 && report.patchedNativeBytes==4 && report.patchedLayers == 1 &&
              assets.target().contains(old) && session.revision() == revision && session.selection() == childId,
              "Pixel reload changed handles, unrelated channels or gameplay");
        assets.publish();
        const auto handle = assets.target().find({childId,0}).value();
        check(assets.target().instance(handle).world == pose,"Installed stale pose");
        session.simulate(std::array{cosmic::scene::TransformEdit{parent,rest,{}}});
        const auto current = capture(false);
        check(renderer.sceneStats().viewPhase == 0,"Texture reload retained old history");
        check((index%2 != 0) == (current == initial),"Incorrect rendered texture after reload");
        const auto firstSlot = record("patch-first",index);
        matchedFirst &= firstSlot==motionFirst && renderer.frameBuffers()==firstLayout;
        check(capture() == current,"Reloaded image changed across frame slots");
        matchedSecond &= record("patch-second",index)==motionSecond && renderer.frameBuffers()==secondLayout;
    };
    for (unsigned i = 0; i < 2*cycles; ++i) replace(i);
    check(matchedFirst,"First slot did not match warmed memory levels");
    check(matchedSecond,"GPU allocation growth across reloads");
    uint64_t alternateBytes{};
    for (unsigned i = 0; i < 4; ++i) {
        const auto old = assets.target().find({childId,0}).value();
        const auto identity = renderer.info().geometryRevision;
        const bool restored = i%2 != 0;
        write(f.source/"Shape.bin",restored ? shape() : shape(-.6f));
        const auto token = assets.requestReload();
        session.simulate(std::array{cosmic::scene::TransformEdit{parent,pose,{}}});
        const auto report = await(token,ReloadState::Replaced);
        check(!report.stats.meshesReused && report.stats.materialsReused == 2 && !report.patchedBytes &&
              report.stats.chartsBaked == 1 && renderer.usesGeometry(assets.target().geometryKey()) &&
              !assets.target().contains(old) && renderer.info().geometryRevision == identity+1 &&
              assets.target().instance(assets.target().find({childId,0}).value()).world == pose,
              "Geometry replacement retained stale state");
        session.simulate(std::array{cosmic::scene::TransformEdit{parent,rest,{}}});
        const auto current = capture();
        check(restored == (current == initial) && current == capture(),"Replaced mesh mismatch");
        // A different mesh can have a different surface atlas and BLAS.
        // Compare equal geometry after each round trip.
        const auto active = renderer.memoryStats().allocatedBytes();
        if (!i) alternateBytes = active;
        check(active == (restored ? bytes : alternateBytes),"GPU growth after geometry round trip");
    }

    // Keep an unread selection and two live cameras across a combined
    // roughness and color edit. Both histories must restart independently.
    const auto auxiliary = renderer.createViewport(128,96);
    if (backend!=cosmic::RayMode::Off && renderer.canPathTrace()) renderer.setPathTracing(auxiliary,true);
    const auto before = renderer.info().geometryRevision;
    std::array views{cosmic::CameraRender{auxiliary,camera()},cosmic::CameraRender{{},camera()}};
    check(renderer.renderViews(assets.target(),views),"First camera pair failed");
    views[1].view.pick = cosmic::PickRequest{{.5f,.5f},17};
    check(renderer.renderViews(assets.target(),views) && renderer.sceneStats(auxiliary).viewPhase == 1 &&
          renderer.sceneStats().viewPhase > 0,"Camera phase did not advance");
    views[1].view.pick.reset();
    check(renderer.viewportInfo(auxiliary).ready,"Missing auxiliary camera output before the edit");
    write(f.source/"Panel.gltf",change(model(),R"("roughnessFactor":0.45)",R"("roughnessFactor":0.75)"));
    write(f.source/f.texture,image(red));
    const auto both = await(assets.requestReload(),ReloadState::Patched);
    check(both.patchedLayers == 2 && both.patchedBytes == 2*16*16*4 && both.patchedNativeBytes==4,"Wrong number of changed channels");
    check(!renderer.viewportInfo(auxiliary).ready,"Published old camera image after texture change");
    const cosmic::ViewportLayer staleLayer{auxiliary};
    views[1].view.layers = {&staleLayer,1};
    try {
        renderer.renderViews(assets.target(),std::span(views).last(1));
        throw std::runtime_error("Composited stale viewport after texture patch");
    } catch (const std::invalid_argument&) {}
    check(renderer.renderViews(assets.target(),views) && !renderer.sceneStats().viewPhase &&
          !renderer.sceneStats(auxiliary).viewPhase && renderer.viewportInfo(auxiliary).ready,
          "Retained a stale view after texture patch");
    renderer.waitIdle();
    const auto pick = renderer.pollPick();
    check(pick && pick->id == 17 && pick->geometryRevision == before &&
          pick->geometryRevision != renderer.info().geometryRevision,"Old pick looks current");
    write(f.source/"Panel.gltf",model());
    write(f.source/f.texture,image(blue));
    await(assets.requestReload(),ReloadState::Patched);
    session.leavePlay(session.revision());
    check(capture() == initial && session.selection() == childId,"Did not restore authored scene");
    // Identical color and surface bytes can still require different
    // pipelines, ray visibility and double-sided lighting charts.
    const auto finish = profiled(recipe);
    write(f.recipe,finish);
    const auto optical = await(assets.requestReload(),ReloadState::Replaced);
    const auto table = assets.target().materials();
    check(!optical.patchedBytes && !optical.stats.imagesDecoded && table.size() == 2 &&
          table[0].thinSheet && table[0].alphaCutoff == .2f && table[0].parameters.z == .44f &&
          table[1].pane && !table[1].castShadow && table[1].alphaBlend &&
          table[1].parameters.z == -1.41f && table[1].parameters.w == -.18f,"Incorrect optical material binding");
    const auto glass = capture();
    check(glass != initial,"Assigned profiles left unmodified pixels");
    write(f.recipe,change(finish,"1.41","4.1"));
    await(assets.requestReload(),ReloadState::Failed);
    check(capture()==glass,"A rejected material profile changed the image");
    write(f.recipe,change(finish,R"("model":"textile","transmission":0.44)",
                                R"("model":"foliage","thickness":0.63)"));
    await(assets.requestReload(),ReloadState::Replaced);
    const auto leaf = assets.target().materials()[0];
    check(leaf.thinSheet && leaf.parameters.z == .63f && capture()!=glass,
          "Leaf response did not replace fabric");
    const auto lit=change(finish,R"("model":"glass","ior":1.41,"opticalDepth":0.18)",
                                 R"("model":"emitter","nits":2400)");
    write(f.recipe,lit);
    await(assets.requestReload(),ReloadState::Replaced);
    const auto bright=capture();
    auto& emitting=assets.target();
    check(emitting.materials()[1].emissive && emitting.materialLights(),"Emitting geometry was not registered");
    auto verifyLamp=[&] {
        auto view=camera();
        assets.target().materialLights()->bind(assets.target(),view.lighting);
        check(view.lighting.points.size()==1 && view.lighting.triangles.size()==1,"Bad emitter section");
        return view.lighting.points[0].intensity;
    };
    const auto amber=verifyLamp();
    check(amber.r>amber.g && amber.g>amber.b && amber.b>0,"Emitting material lost its tint");
    auto dark=camera();
    dark.cut=true;
    dark.lighting.emissionScale=0;
    const auto unlit=f.root/"Dim.png";
    check(renderer.render(dark,emitting,cosmic::pathToUtf8(unlit).c_str()),"Emission scale failed");
    renderer.waitIdle();
    check(bright!=read(unlit) && bright==capture(),"Offscreen material emission was not visible or failed to restore");
    write(f.source/f.texture,image(red));
    write(f.source/"Panel.gltf",change(model(),"0.85,0.62,0.07","0.05,0.62,0.85"));
    const auto tinted=await(assets.requestReload(),ReloadState::Replaced);
    const auto blueLight=verifyLamp();
    check(!tinted.patchedBytes && blueLight.b>blueLight.g && blueLight.g>blueLight.r && capture()!=bright,
          "Texture changes failed to rebuild an emissive light");
    write(f.source/f.texture,image(blue));
    write(f.source/"Panel.gltf",model());
    write(f.recipe,recipe);
    await(assets.requestReload(),ReloadState::Replaced);
    check(capture() == initial && !assets.target().materialLights() && session.selection() == childId,
          "Surface profile reload did not round trip");

    // Identical coverage and pigment. Only the RGB under zero alpha
    // changes. Check both a magnified edge and a minified texture.
    const auto panel=[&](float distance) {
        assets.publish();
        auto view=camera();
        view.eye={.125f,0,distance};
        view.target={.125f,0,0};
        view.cut=view.resetTransport=true;
        const auto pixels=renderer.renderMappedDisplay(view,assets.target());
        return std::vector<uint32_t>(pixels.begin(),pixels.end());
    };
    const auto baseline=panel(28);
    write(f.source/f.texture,image(maskPink));
    await(assets.requestReload(),ReloadState::Patched);
    const auto edge=panel(3), distant=panel(28);
    check(distant!=baseline && edge!=distant,"Missing minified cutout");
    write(f.source/f.texture,image(maskDark));
    // Even invisible RGB is part of the authored mip zero. The working
    // layer remains byte-identical while the original is updated in full.
    const auto hidden=await(assets.requestReload(),ReloadState::Patched);
    check(!hidden.patchedBytes && hidden.patchedNativeBytes==4*(256+64+16+4+1) &&
          image(assets.library().material(1)->data->native.maps[0].encoded)==image(maskDark) &&
          panel(3)==edge && panel(28)==distant,
          "Hidden pixels changed the rendered cutout");
    write(f.source/f.texture,image(blue));
    await(assets.requestReload(),ReloadState::Patched);
    check(panel(28)==baseline,"Mask test could not restore the original surface");

    const auto obsolete = assets.requestReload();
    session.setCatalog(session.revision(),original->catalog());
    await(obsolete,ReloadState::Stale);
    try {
        assets.publish();
        throw std::runtime_error("Kept a publication for a replaced catalog");
    } catch (const std::logic_error&) {}
    {
        cc::RenderAssets stopping(session,session.revision(),f.recipe);
        for (int i = 0; i < 100; ++i) (void)stopping.requestReload();
    }
    std::cout << cycles << " reload cycles, " << bytes << " active GPU bytes, zero lost edits\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        const std::string_view command=argc>1 ? argv[1] : "";
        if (argc==4 && (command=="--native-large" || command=="--native-large-index" ||
                        command=="--native-layer-grid")) {
            const auto layout=command=="--native-layer-grid" ? LargeSource::Tinted :
                              command=="--native-large-index" ? LargeSource::Mixed : LargeSource::Wide;
            verifyLargeSources(cosmic::pathFromUtf8(argv[2]),cosmic::pathFromUtf8(argv[3]),layout);
            check(!cosmic::Renderer::validationErrors(),"GPU validation errors during large source sampling");
            return 0;
        }
        if (argc==3 && std::string_view(argv[1])=="--native-shared") {
            verifySharedTexture(cosmic::pathFromUtf8(argv[2]));
            check(!cosmic::Renderer::validationErrors(),"GPU validation errors during shared texture sampling");
            return 0;
        }
        if (argc==2 && command=="--material-address") {
            content_test::materialAddress();
            std::cout<<"Verified high material addresses, occlusion selection and rebinding.\n";
            return 0;
        }
        if (argc==2 && command=="--material-directory") {
            content_test::manyMaterials(true);
            std::cout<<"Verified "<<cosmic::maxMaterialSources<<" material sources through the indexed library.\n";
            return 0;
        }
        if (argc==2 && command=="--many-materials") {
            content_test::manyMaterials();
            check(!cosmic::Renderer::validationErrors(),"GPU validation errors during large library checks");
            return 0;
        }
        if (argc==2 && command=="--directional") {
            content_test::importedDirectionalLights();
            check(!cosmic::Renderer::validationErrors(),"GPU validation errors during directional checks");
            return 0;
        }
        if (argc==2 && command=="--primitive-modes") {
            content_test::importedPrimitiveModes();
            check(!cosmic::Renderer::validationErrors(),"GPU validation errors during primitive checks");
            return 0;
        }
        if (argc==2 && command=="--native-codecs") {
            content_test::compressed_renderer::verify();
            check(!cosmic::Renderer::validationErrors(),"GPU validation errors during compressed image checks");
            return 0;
        }
        if (argc==2 && std::string_view(argv[1])=="--native-precision") {
            importedNativePrecision();
            importedNativeCoverage();
            check(!cosmic::Renderer::validationErrors(),"GPU validation errors during native texture precision checks");
            return 0;
        }
        if (argc==2 && std::string_view(argv[1])=="--native-detail") {
            importedNativeDetail();
            check(!cosmic::Renderer::validationErrors(),"GPU validation errors during native texture sampling");
            return 0;
        }
        if (argc==2 && (std::string_view(argv[1])=="--specular" || std::string_view(argv[1])=="--specular-rays")) {
            importedSpecular(std::string_view(argv[1])=="--specular-rays");
            check(!cosmic::Renderer::validationErrors(),"GPU validation errors during specular checks");
            return 0;
        }
        if (argc==2 && std::string_view(argv[1])=="--residency") {
            projectResidency();
            check(!cosmic::Renderer::validationErrors(),"GPU validation errors during project streaming");
            return 0;
        }
        if (argc>=2 && (std::string_view(argv[1])=="--surface" || std::string_view(argv[1])=="--surface-rays")) {
            using cosmic::RenderPath;
            const bool rays=std::string_view(argv[1])=="--surface-rays";
            if (argc>3 || (rays && argc!=2))
                throw std::invalid_argument("Use --surface [forward|gbuffer|visibility] or --surface-rays");
            std::vector<RenderPath> paths{RenderPath::Forward,RenderPath::GBuffer,RenderPath::Visibility};
            if (rays || argc==3) {
                const std::string_view selected=rays ? "visibility" : argv[2];
                if (selected=="forward") paths={RenderPath::Forward};
                else if (selected=="gbuffer") paths={RenderPath::GBuffer};
                else if (selected=="visibility") paths={RenderPath::Visibility};
                else throw std::invalid_argument("Unknown surface rendering path");
            }
            auto verify=[&](std::string_view label,auto test) {
                const auto start=Clock::now();
                test(paths,rays);
                const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-start);
                std::cout << label << " passed in " << elapsed.count() << " ms" << std::endl;
            };
            verify("Imported surfaces",importedSurface);
            verify("Unlit materials",importedUnlit);
            verify("Vertex paint",importedVertexPaint);
            verify("Patterned emitters",patternedLights);
            check(!cosmic::Renderer::validationErrors(),"GPU validation errors during imported surface checks");
            return 0;
        }
        const auto cycles = argc > 1 ? std::stoul(argv[1]) : 2ul;
        if (cycles < 1 || cycles > 500) throw std::invalid_argument("Use 1..500 cycles");
        auto backend=cosmic::RayMode::Off;
        bool audit=false;
        for (int i=2;i<argc;++i) {
            const std::string_view option(argv[i]);
            if (option=="--audit") audit=true;
            else if (option=="--rays") backend=cosmic::RayMode::Automatic;
            else if (option=="--software") backend=cosmic::RayMode::Software;
            else if (option=="--hardware") backend=cosmic::RayMode::Hardware;
            else throw std::invalid_argument("Use [cycles [--rays|--software|--hardware] [--audit]]");
        }
        verify(unsigned(cycles),backend,audit);
        sharedPack(backend,false);
        sharedPack(backend,true);
        check(!cosmic::Renderer::validationErrors(),"GPU validation errors during content reload");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
