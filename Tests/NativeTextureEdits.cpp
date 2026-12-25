#include "ContentFixture.hpp"
#include <Application/Application.hpp>
#include <Content/LevelAssets.hpp>
#include <Content/ModelUpload.hpp>
#include <Content/RenderAssets.hpp>
#include <Renderer/Standard.hpp>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <iostream>

namespace {
using namespace content_test;
using namespace cosmic;

NativeTextures::Image solid(unsigned color,bool wide,uint32_t width,uint32_t height) {
    return {width,height,true,[color,wide](std::span<uint8_t> pixels) {
        const size_t stride=wide ? 2 : 1;
        std::ranges::fill(pixels,uint8_t(0));
        for (size_t i=0;i<pixels.size();i+=4*stride) {
            for (size_t j=0;j<stride;++j) {
                pixels[i+color*stride+j]=255;
                pixels[i+3*stride+j]=255;
            }
        }
    },wide};
}

// CPU-side upload policy. Deduplicating encoded source files must never
// collapse distinct edge, alpha-coverage or transfer-function semantics.
void sharedPlans() {
    for (bool clamp:{true,false}) {
        Fixture f;
        f.options.chartDensity=0;
        write(f.root/"Second.png",image(blue));
        auto doc=change(model(),R"("normalTexture":{"index":2})",R"("normalTexture":{"index":0})");
        doc=change(doc,R"("metallicRoughnessTexture":{"index":1})",R"("metallicRoughnessTexture":{"index":0})");
        doc=change(doc,R"("textures":[{"source":0},{"source":1},{"source":2}])",
            R"("samplers":[{"wrapS":33071,"wrapT":33648,"magFilter":9728}],
               "textures":[{"source":0},{"source":1},{"source":2},{"source":3,"sampler":0}])");
        if (!clamp) doc=change(doc,R"("source":3,"sampler":0)",R"("source":3)");
        doc=change(doc,"],\n \"buffers\":[",",{\"uri\":\"Second.png\"}],\n \"buffers\":[");
        doc=change(doc,R"("name":"Gold",)",R"("name":"Gold","emissiveFactor":[1,1,1],
            "emissiveTexture":{"index":0},"occlusionTexture":{"index":0},)");
        doc=change(doc,R"("baseColorFactor":[0.85,0.62,0.07,1])",R"("baseColorTexture":{"index":3})");
        write(f.original,doc);
        const auto src=f.create();
        const auto index=f.root/"Game.cindex";
        cc::StreamPack::saveNew(*src,f.pack,index);
        const auto packed=cc::Library::open(f.pack);
        auto stream=cc::StreamPack::open(f.pack,index,src->stats().payloadBytes);
        auto subset=stream.prepare(scene::Document::load(f.scene));
        auto verifyPlan=[&](const auto& assets) {
            const auto plan=cc::ModelUpload::texturePlan(assets.materials(),assets.textureSize(),{}).native;
            check(plan && plan->sourceBytes==blue.size() && plan->images.size()==(clamp ? 4u : 3u) &&
                  plan->layers.size()==2,"Upload counted bindings as encoded image sources");
            const auto& a=plan->layers[0].images;
            const auto& b=plan->layers[1].images;
            check(a[0]==1 && a[1]==2 && a[2]==2 && b[0]==3 && b[3]==(clamp ? 4u : 3u) && b[4]==2 &&
                  plan->images[0].srgb && !plan->images[1].srgb && plan->images[2].srgb &&
                  plan->images.back().srgb,"Incompatible native mip chains merged");
            for (const auto& map:plan->images) {
                std::array<uint8_t,4> sample{};
                map.decode(sample);
                check(sample==std::array<uint8_t,4>{100,180,200,128},"Native upload altered source samples");
            }
        };
        verifyPlan(*src);
        verifyPlan(*packed);
        verifyPlan(*subset);
        write(f.source/"Second.png",image(red));
        auto edited=cc::Library::open(f.recipe,src);
        std::vector<TexturePatch> patches;
        check(cc::ModelUpload::compare(*src,*edited,patches)==cc::ModelUpload::Change::Layers &&
              patches.size()==1 && patches[0].native,"Lost a change to an independently editable image");
        const auto& edit=*patches.front().native;
        check(edit.rebuild==!clamp && edit.source->images.size()==4 &&
              edit.source->sourceBytes==blue.size()+red.size(),"Inconsistent image sharing after an edit");
        if (clamp) {
            check(edit.images.size()==1 && edit.images[0].index==2 &&
                  edit.images[0].pixels==std::vector<uint8_t>{212,70,100,255},
                  "The change modified an unrelated sampler view");
        }
        verifyPlan(*src);
        write(f.source/"Second.png",image(blue));
        const auto joined=cc::Library::open(f.recipe,edited);
        check(cc::ModelUpload::compare(*edited,*joined,patches)==cc::ModelUpload::Change::Layers &&
              patches.size()==1 && patches[0].native && patches[0].native->rebuild==!clamp,
              "Shared mip layout did not recover");
        verifyPlan(*joined);
    }
    std::cout << "Verified shared encoded images, independent mip chains and split/rejoin uploads\n";
}

void verify() {
    Fixture f;
    f.options.chartDensity=0;
    auto doc=change(model(),R"("asset":)",R"("extensionsRequired":["KHR_materials_unlit"],
        "extensionsUsed":["KHR_materials_unlit"],"asset":)");
    const auto start=doc.find(R"("materials":[)");
    const auto end=doc.find(R"("textures":[)",start);
    doc.replace(start,end-start,R"("materials":[
        {"name":"Tile","doubleSided":true,"extensions":{"KHR_materials_unlit":{}},
         "pbrMetallicRoughness":{"baseColorTexture":{"index":0}}},
        {"name":"Gold","doubleSided":true,"extensions":{"KHR_materials_unlit":{}},
         "pbrMetallicRoughness":{"baseColorTexture":{"index":1}}}],
        )");
    write(f.original,doc);
    f.create()->saveNew(f.pack);
    Application host({.mode=WindowMode::Offscreen});
    auto session=scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    auto geometry=assets.geometry();
    assets.publish();
    check(geometry.nativeTextures && geometry.nativeTextures->images.size()==2 &&
          geometry.nativeTextures->layers[0].images[0]==1 && geometry.nativeTextures->layers[1].images[0]==2,
          "The test requires two distinct native color layers");
    // Make the second image begin in the middle of the first row and
    // span several pages. The neighboring images must survive every edit.
    auto source=std::make_shared<NativeTextures>(*geometry.nativeTextures);
    source->images[0]=solid(0,true,17,7);
    source->images[1]=solid(2,true,2049,1025);
    source->images.push_back(solid(1,false,3,3));
    geometry.nativeTextures=source;
    RendererOptions options;
    options.rays=RayMode::Off;
    options.path=RenderPath::Visibility;
    // Inspect the material, independent of display color grading.
    options.debug=DebugView::Base;
    options.validate=true;
    options.ambient=AmbientMode::Off;
    options.antialiasing=AntiAliasing::Off;
    options.optics=false;
    Renderer renderer(OffscreenTarget{256,256},geometry,standard::shaders(geometry),options);
    View view{};
    view.verticalFovRadians=1.f;
    view.eye={.125f,0,3};
    view.target={.125f,0,0};
    view.orthographicHeight=2.5f;
    view.lighting.sunLux=view.lighting.skyLux=0;
    view.lighting.ev100=10;
    view.cut=view.resetTransport=true;
    auto capture=[&] {
        auto pixels=renderer.renderMappedDisplay(view,assets.target());
        return std::vector<uint32_t>(pixels.begin(),pixels.end());
    };
    auto verifyColors=[&](unsigned first,unsigned second) {
        auto pixels=capture();
        check(pixels.size()==256*256,"Invalid native texture frame");
        for (unsigned y=30;y<=225;y+=3) for (unsigned x=30;x<=225;x+=3) {
            if (x+y>=252 && x+y<=260) continue;
            const auto v=pixels[256*y+x];
            const unsigned channel=x+y>256 ? first : second;
            const auto rgb=v&0xffffffu;
            const auto shift=16u-8u*channel;
            if (((rgb>>shift)&255u)<=64 || (rgb&~(255u<<shift))!=0) {
                std::cerr << "Native pixel " << x << "," << y << " expected channel " << channel
                          << " got 0x" << std::hex << rgb << " next to 0x" << (pixels[192*256+192]&0xffffffu) << std::dec << '\n';
                throw std::runtime_error("A native update or its neighbor lost the expected color");
            }
        }
        return pixels;
    };
    const auto original=verifyColors(0,2);
    const auto& key=assets.target().geometryKey();
    auto apply=[&](uint32_t slot,std::shared_ptr<const NativeTextureEdit> edit) {
        renderer.replaceTextureLayers(key,std::array{TexturePatch{slot,{},{},std::move(edit)}});
    };
    auto patch=[&](const std::shared_ptr<NativeTextures>& next,uint32_t index) {
        auto edit=std::make_shared<NativeTextureEdit>();
        edit->source=next;
        const auto& image=next->images.at(index);
        auto& copy=edit->images.emplace_back();
        copy.index=index;
        copy.pixels.resize(size_t(image.mipBytes()));
        image.decode(copy.pixels);
        return edit;
    };
    auto rebuild=[&](const std::shared_ptr<NativeTextures>& next) {
        auto edit=std::make_shared<NativeTextureEdit>();
        edit->source=next;
        edit->rebuild=true;
        apply(1,edit);
    };
    reject([&] { apply(1,patch(source,2)); });
    auto invalid=patch(source,1);
    invalid->images[0].pixels.pop_back();
    reject([&] { apply(1,invalid); });
    auto duplicate=patch(source,1);
    duplicate->images.push_back(duplicate->images[0]);
    reject([&] { apply(1,duplicate); });
    auto changed=std::make_shared<NativeTextures>(*source);
    changed->images[1].srgb=false;
    reject([&] { rebuild(changed); });
    changed->images[1]=solid(0,false,3,7);
    reject([&] { apply(1,patch(changed,1)); });
    check(capture()==original,"An invalid texture patch changed a frame");
    // This pipeline supports both encodings. A full rebuild must
    // relocate the changed image to and from the sRGB array.
    rebuild(changed);
    verifyColors(0,0);
    rebuild(source);
    check(capture()==original,"The precision round trip changed neighboring texels");
    std::vector<uint8_t> green(16*16*4);
    solid(1,false,16,16).decode(green);
    renderer.replaceTextureLayers(key,std::array{TexturePatch{0,green,{}}});
    const auto mixed=verifyColors(1,2);
    changed->images[1]=solid(0,true,2049,1025);
    apply(1,patch(changed,1));
    auto redFrame=verifyColors(1,0);
    // A native factor change alone must reach the GPU as well.
    auto dimmer=std::make_shared<NativeTextures>(*changed);
    dimmer->layers[1].factors.color[0]=.08f;
    apply(1,std::make_shared<NativeTextureEdit>(NativeTextureEdit{dimmer}));
    auto darker=capture();
    check(darker[64*256+64]!=redFrame[64*256+64] && darker[192*256+192]==redFrame[192*256+192],
          "A native factor change altered the wrong material");
    apply(1,std::make_shared<NativeTextureEdit>(NativeTextureEdit{changed}));
    check(capture()==redFrame,"Restoring the original factor changed the image");
    auto resized=std::make_shared<NativeTextures>(*changed);
    resized->images[1]=solid(2,true,2053,9);
    auto broken=std::make_shared<NativeTextures>(*resized);
    broken->images[1].decode=[](std::span<uint8_t>) { throw std::runtime_error("Injected image decoding failure"); };
    reject([&] { rebuild(broken); });
    check(capture()==redFrame,"Failed private page preparation changed the visible library");
    rebuild(resized);
    check(verifyColors(1,2)==mixed,"A resized image invalidated a neighboring override");
    rebuild(source);
    check(verifyColors(1,2)==mixed,"Returning to the first image displaced a resident edit");
    apply(0,patch(source,0));
    check(verifyColors(0,2)==original,"A native update failed to reclaim its own overridden layer");
    // A program address hides the encoding of its primary image and
    // every additional operand. Exercise actual page replacement on
    // an eight-bit renderer with a short, interpolated UV palette.
    auto narrow=std::make_shared<NativeTextures>(*source);
    narrow->images={solid(0,false,3,7),solid(2,false,4,4),solid(2,false,1,1),
                    solid(0,false,2,2),solid(1,false,3,4),solid(2,false,2,1)};
    narrow->images[3].srgb=narrow->images[4].srgb=false;
    auto& layer=narrow->layers[1];
    using Step=TextureStep;
    layer.factors.physical.mask=MaterialOptics::anisotropyBit;
    layer.expressions.refraction.mode=RefractionInputs::tinted;
    layer.expressions.steps={{0,Step::primary},{0,Step::sample},{0,Step::firstBlend},
        {Step::rotation,Step::sample},{Step::ior,Step::sample},{Step::filter,Step::sample}};
    layer.expressionImages={3,4,5,6};
    auto shortPalette=geometry;
    shortPalette.nativeTextures=narrow;
    std::array ranges{VertexUVRange{0,uint32_t(geometry.vertices.size()),1}};
    std::vector<glm::vec2> coordinates(geometry.vertices.size(),glm::vec2(.25f,.75f));
    shortPalette.uvRanges=ranges;
    shortPalette.additionalUV=coordinates;
    const auto shaders=standard::shaders(shortPalette);
    check(!shaders.pullRasterUVs,"The test requires indexed UVs");
    Renderer indexed(OffscreenTarget{256,256},shortPalette,shaders,options);
    auto replace=[&](std::shared_ptr<const NativeTextures> next) {
        auto edit=std::make_shared<NativeTextureEdit>();
        edit->source=std::move(next);
        edit->rebuild=true;
        indexed.replaceTextureLayers(key,std::array{TexturePatch{1,{},{},edit}});
    };
    const auto indexedFrame=[&] {
        auto image=indexed.renderMappedDisplay(view,assets.target());
        return std::vector<uint32_t>(image.begin(),image.end());
    };
    check(indexedFrame()==original,"A layered swatch changed the original colors");
    for (size_t i=1;i<narrow->images.size();++i) {
        auto wide=std::make_shared<NativeTextures>(*narrow);
        wide->images[i]=solid(1,true,2,2);
        wide->images[i].srgb=narrow->images[i].srgb;
        reject([&] { replace(wide); });
    }
    auto leaf=std::make_shared<NativeTextures>(*narrow);
    leaf->layers[1].expressions.steps[1].bindVertexStream(2);
    reject([&] { replace(leaf); });
    check(indexedFrame()==original,"An incompatible shader edit changed the frame");
    leaf->layers[1].expressions.steps[1].bindVertexStream(1);
    replace(leaf);
    check(indexedFrame()==original,"The indexed path failed to read the secondary UV");
    std::cout << "Verified shared pages, RGBA16 updates, layered edits, private resize, rollback and overrides\n";
}
} // namespace

int main(int,char**) {
    try {
        sharedPlans();
        verify();
        check(!cosmic::Renderer::validationErrors(),"GPU validation errors during native texture changes");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
