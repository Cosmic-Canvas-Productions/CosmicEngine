#include "ContentFixture.hpp"
#include "LinearCapture.hpp"
#include <Application/Application.hpp>
#include <Content/RenderAssets.hpp>
#include <Renderer/Deformation.hpp>
#include <Renderer/Standard.hpp>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_surface.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <utility>

namespace {
using namespace content_test;
using namespace cosmic;

constexpr unsigned size=256;

// Make 35 interchangeable finishes and one default. The last raw
// coordinate set is physically different from the first 35. Rotate
// and rescale it into the original card's UVs, then offset each map
// independently. The same normal and emission probes must still pass.
void palette(std::string& doc,std::string& bin) {
    std::string names,maps,paints,attributes;
    for (unsigned i=0;i<35;++i) {
        if (i) { names+=','; maps+=','; }
        const auto n=std::to_string(i);
        names+=R"({"name":"Finish )"+n+R"("})";
        maps+=R"({"material":)"+std::to_string(i+2)+R"(,"variants":[)"+n+"]}";
        paints+=R"(,{"name":"Surface )"+n+R"(","pbrMetallicRoughness":{"baseColorTexture":{"index":0,"texCoord":)"+n+"}}}";
        attributes+=R"("TEXCOORD_)"+n+R"(":1,)";
    }
    doc=change(doc,R"("extensionsUsed":["KHR_texture_transform"],)",
        R"("extensionsUsed":["KHR_texture_transform","KHR_materials_variants"],
        "extensions":{"KHR_materials_variants":{"variants":[)"+names+"]}},");
    doc=change(doc,R"("TEXCOORD_0":1},"indices":2,"material":0})",
        attributes+R"("TEXCOORD_35":5},"indices":2,"material":0,"extensions":{"KHR_materials_variants":{"mappings":[)"+maps+"]}}}");
    doc=change(doc,R"("emissiveFactor":[0,1,0]}])",R"("emissiveFactor":[0,1,0]})"+paints+"]");
    doc=change(doc,R"("uri":"Frame.bin","byteLength":64)",R"("uri":"Frame.bin","byteLength":96)");
    doc=change(doc,R"("buffer":1,"byteLength":64}])",
        R"("buffer":1,"byteLength":64},{"buffer":1,"byteOffset":64,"byteLength":32}])");
    doc=change(doc,R"("type":"VEC4"}])",
        R"("type":"VEC4"},{"bufferView":3,"count":4,"componentType":5126,"type":"VEC2"}])");
    for (float v:{.02f,.01f,.02f,0.f,0.f,0.f,0.f,.01f}) append(bin,v);
    doc=change(doc,R"("minFilter":9728)",R"("minFilter":9984)");
    auto transform=[](std::string_view offset) {
        return R"("texCoord":35,"extensions":{"KHR_texture_transform":{
            "rotation":1.57079632679,"scale":[50,100],"offset":[)"+std::string(offset)+"]}}";
    };
    doc=change(doc,R"("extensions":{"KHR_texture_transform":{"offset":[0.5,0]}})",transform("1.5,0"));
    doc=change(doc,R"("extensions":{"KHR_texture_transform":{"offset":[0.25,0]}})",transform("1.25,0"));
    doc=change(doc,R"("extensions":{"KHR_texture_transform":{"offset":[0,0.25]}})",transform("1,0.25"));
    doc=change(doc,R"("baseColorTexture":{"index":0})",R"("baseColorTexture":{"index":0,)"+transform("0.75,0")+"}");
    doc=change(doc,R"("name":"Tile")",R"("name":"Tile","alphaMode":"MASK")");
    doc=change(doc,R"("textures":[{"source":0})",R"("textures":[{"source":3,"sampler":0})");
    doc=change(doc,R"("uri":"Light.png"}])",R"("uri":"Light.png"},{"uri":"Mask.png"}])");
}

// A normal whose tangent points along Y (the position derivative points
// along X), a clockwise bitangent, and a distinct UV transform on each
// map. The two normal texels tilt toward opposite ends of that tangent.
void card(Fixture& f,bool variants,bool darkMask=false) {
    auto doc=change(model(),R"("asset":)",R"("extensionsRequired":["KHR_texture_transform"],
        "extensionsUsed":["KHR_texture_transform"],"asset":)");
    doc=change(doc,R"("POSITION":0)",R"("POSITION":0,"TANGENT":4)");
    doc=change(doc,R"("byteLength":76}])",R"("byteLength":76},{"uri":"Frame.bin","byteLength":64}])");
    doc=change(doc,R"("byteLength":12}])",R"("byteLength":12},{"buffer":1,"byteLength":64}])");
    doc=change(doc,R"("byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"}])",R"(
        "byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"},
        {"bufferView":2,"count":4,"componentType":5126,"type":"VEC4"}])");
    std::string bin;
    for (unsigned i=0;i<4;++i) for (float v : {0.f,1.f,0.f,-1.f}) append(bin,v);
    const auto start=doc.find(R"("materials":[)");
    const auto end=doc.find(R"("buffers":[)",start);
    doc.replace(start,end-start,R"("materials":[
        {"name":"Tile","normalTexture":{"index":2,"extensions":{"KHR_texture_transform":{"offset":[0.5,0]}}},
         "emissiveFactor":[1,0,0],"emissiveTexture":{"index":3,"extensions":{"KHR_texture_transform":{"offset":[0.25,0]}}},
         "pbrMetallicRoughness":{"baseColorTexture":{"index":0},
          "metallicRoughnessTexture":{"index":1,"extensions":{"KHR_texture_transform":{"offset":[0,0.25]}}}}},
        {"name":"Gold","doubleSided":true,"emissiveFactor":[0,1,0]}],
        "samplers":[{"magFilter":9728,"minFilter":9728}],
        "textures":[{"source":0},{"source":0},{"source":1,"sampler":0},{"source":2,"sampler":0}],
        "images":[{"uri":"Tex%20%C3%A9.png"},{"uri":"Tilt.png"},{"uri":"Light.png"}],
        )");
    if (variants) palette(doc,bin);
    write(f.root/"Frame.bin",bin);
    write(f.original,doc);
    auto png=[&](const char* name,std::vector<uint8_t> pixels) {
        const int width=int(pixels.size()/4);
        auto release=[](SDL_Surface* s){ SDL_DestroySurface(s); };
        std::unique_ptr<SDL_Surface,decltype(release)> surface(
            SDL_CreateSurfaceFrom(width,1,SDL_PIXELFORMAT_RGBA32,pixels.data(),width*4),release);
        check(surface && SDL_SavePNG(surface.get(),pathToUtf8(f.root/name).c_str()),"Cannot write test map");
    };
    png("Tilt.png",{204,179,216,255,51,179,216,255});
    if (variants) {
        // The raw UV footprint covers a fraction of a texel. The actual
        // transform projects 2.5 texels per pixel. Missing derivatives
        // alias these stripes and cut the red pixel count in half.
        std::vector<uint8_t> stripes(512*4);
        for (size_t i=0;i<512;++i) {
            stripes[i*4]=(i<256 && !(i%2)) ? 255 : 0;
            stripes[i*4+3]=255;
        }
        png("Light.png",std::move(stripes));
        const uint8_t c=darkMask ? 0 : 255;
        png("Mask.png",{c,c,c,255,c,c,c,255,c,c,c,255,c,c,c,0});
    } else png("Light.png",{255,0,0,255,0,0,0,255});
    f.options.chartDensity=0;
    f.create()->saveNew(f.pack);
}

View camera() {
    View view{};
    view.verticalFovRadians=1.f;
    view.eye={.125f,0,3};
    view.target={.125f,0,0};
    view.orthographicHeight=2.5f;
    view.cut=view.resetTransport=true;
    view.lighting.sunLux=view.lighting.skyLux=0;
    view.lighting.ev100=0;
    return view;
}

RendererOptions options(RenderPath path,RayMode rays) {
    RendererOptions opts;
    opts.validate=true;
    opts.path=path;
    opts.rays=rays;
    opts.ambient=AmbientMode::Off;
    opts.gi=GlobalIllumination::Environment;
    opts.antialiasing=AntiAliasing::Off;
    opts.multisample=opts.optics=false;
    return opts;
}

// Resolve the same authored basis in both visibility reconstruction and
// the interpolated G-buffer. Compare scene-linear world normals numerically.
void normals(const Fixture& f,const Geometry& geometry,RenderScene& world,RenderPath path) {
    auto opts=options(path,RayMode::Off);
    opts.debug=DebugView::Normal;
    Renderer renderer(OffscreenTarget{size,size},geometry,standard::shaders(geometry),opts);
    auto view=camera();
    const auto file=f.root/"Normal.exr";
    const auto name=pathToUtf8(file);
    auto measure=[&](bool mirror,bool resident) {
        check(renderer.render(view,world,name.c_str()),"Normal capture failed");
        LinearCapture frame(file,size,size);
        auto worst=0.f;
        for (unsigned y=188;y<220;++y) for (unsigned x=102;x<211;++x) {
            // UV0=0.5 is the transition after a half-width repeat offset.
            if (x==127 || x==128) continue;
            const auto v=frame.rgb[y*size+(mirror ? size-x-1 : x)];
            const auto n=v*2.f-1.f;
            const float sign=x>128 ? 1.f : -1.f;
            glm::vec3 expected;
            if (resident) {
                // Resident RG stores +X and -Y of the tangent-space normal.
                const float t=-sign*(177.f/127.5f-1.f), b=1.f-93.f/127.5f;
                expected={b,t,std::sqrt(1-t*t-b*b)};
            } else {
                // The authored tangent is +Y. Handedness -1 gives +X for B.
                expected=glm::normalize(glm::vec3(51.5f,sign*76.5f,88.5f));
            }
            if (mirror) expected.x=-expected.x;
            const auto error=glm::length(n-expected);
            if (!(error<.004f)) {
                std::cerr << "Normal at " << x << "," << y << " got " << n.x << "," << n.y << "," << n.z
                          << " expected " << expected.x << "," << expected.y << "," << expected.z << '\n';
                throw std::runtime_error("Authored tangent, handedness or third UV changed");
            }
            worst=std::max(worst,error);
        }
        std::cout << "Normal path " << unsigned(path) << " mirrored " << mirror << " resident " << resident
                  << " max error " << worst << std::endl;
    };
    measure(false,false);
    auto pick=renderer.pickDisplay({{.75f,.75f},1},world);
    check(pick.hit.has_value(),"Front face could not be selected");
    auto instance=pick.hit->instance;
    const auto original=world.instance(instance).world;
    auto reflected=original;
    reflected[0]=-reflected[0];
    world.setTransform(instance,reflected);
    measure(true,false);
    std::vector<uint8_t> pixels(16*16*4);
    for (unsigned i=0;i<256;++i) {
        pixels[i*4]=(i%16)<8 ? 78 : 177;
        pixels[i*4+1]=93;
        pixels[i*4+2]=255;
    }
    renderer.replaceTextureLayers(world.geometryKey(),std::array{TexturePatch{0,{},pixels}});
    measure(true,true);
    world.setTransform(instance,original);
    measure(false,true);
    // Clearing the override must restore the exact authored UV table.
    auto restore=std::make_shared<NativeTextureEdit>(NativeTextureEdit{geometry.nativeTextures});
    renderer.replaceTextureLayers(world.geometryKey(),std::array{TexturePatch{0,{},{},restore}});
    measure(false,false);
}

// The red half is single-sided. It has a fourth UV layout for emission
// that exchanges a dark and a bright region. The green half is two-sided.
void faces(const Geometry& geometry,RenderScene& world,RenderPath path,RayMode rays,bool variants) {
    auto opts=options(path,rays);
    Renderer renderer(OffscreenTarget{size,size},geometry,standard::shaders(geometry),opts);
    auto view=camera();
    uint64_t id=1;
    auto measure=[&](bool mirror,bool back) {
        view.eye.z=back ? -3.f : 3.f;
        const auto image=renderer.renderMappedDisplay(view,world);
        unsigned reds{},greens{};
        for (auto v:image) {
            const unsigned r=(v>>16)&255u, g=(v>>8)&255u;
            reds+=r>g+48;
            greens+=g>r+48;
        }
        std::cout << "Coverage path " << unsigned(path) << " mirrored " << mirror << " back " << back
                  << " red " << reds << " green " << greens << std::endl;
        check(greens>18000 && (back ? reds==0 : reds>7800 && reds<13900),
              "Lost authored sidedness in displayed colors");
        auto horizontal=[&](unsigned x){return mirror!=back ? size-x-1 : x;};
        if (!back) {
            auto redValue=[&](unsigned x){ return (image[size*204+horizontal(x)]>>16)&255u; };
            check(redValue(192)>redValue(96)+48,"Emission used the wrong texture coordinates");
        }
        auto pick=[&](unsigned x,unsigned y) {
            return renderer.pickDisplay({{(horizontal(x)+.5f)/size,(y+.5f)/size},++id},world);
        };
        auto redHalf=pick(192,192);
        auto greenHalf=pick(64,64);
        check(bool(redHalf.hit)!=back && greenHalf.hit.has_value(),"Picking and rendered face coverage disagree");
        if (variants && !back)
            check(!pick(58,222).hit && pick(92,222).hit,"Picking ignored the mapped alpha cutout");
        return greenHalf.hit->instance;
    };
    auto checkBoth=[&] {
        auto instance=measure(false,false);
        const auto original=world.instance(instance).world;
        measure(false,true);
        auto reflected=original;
        reflected[0]=-reflected[0];
        world.setTransform(instance,reflected);
        measure(true,false);
        measure(true,true);
        world.setTransform(instance,original);
    };
    checkBoth();
    if (rays!=RayMode::Off && renderer.canPathTrace()) {
        renderer.setPathTracing(true);
        checkBoth();
    }
}

// Two points, a line and a triangle. Start the triangle at index 4,
// leaving a nonzero corner lane. Only its last sampled UV will change.
void mixedUV(RenderPath path) {
    Fixture f;
    card(f,true,true);
    auto session=scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    auto geometry=assets.geometry();
    assets.publish();
    const auto materials=assets.target().materials();
    std::vector<SceneMaterial> table(materials.begin(),materials.end());
    // Exercise both halves of the first row that cannot be interpolated
    // directly. Middle rows represent other slots in the same palette.
    auto native=std::make_shared<NativeTextures>(*geometry.nativeTextures);
    auto& inputs=native->layers[0].factors.transforms;
    inputs.resize(baseMapCount);
    inputs[12]=std::exchange(inputs[3],TextureTransform{});
    inputs[13]=std::exchange(inputs[0],TextureTransform{});
    const auto assign=[](TextureSampler& sampler,uint32_t slot) {
        sampler.bits=(sampler.bits&~TextureSampler::coordinateMask)|(slot<<8);
    };
    assign(table[0].sampling.emission,12);
    assign(table[0].sampling.color,13);
    geometry.nativeTextures=native;
    constexpr uint32_t stride=35;
    std::array<Vertex,7> vertices{{
        {{-.65f,.85f,0},{0,0,1}},{{.65f,.85f,0},{0,0,1}},
        {{-.8f,.55f,0},{0,0,1}},{{.8f,.55f,0},{0,0,1}},
        {{-.9f,-.9f,0},{0,0,1}},{{.9f,-.9f,0},{0,0,1}},{{0,.2f,0},{0,0,1}}
    }};
    const std::array indices{0u,1u,2u,3u,4u,5u,6u};
    // A single morph section may span adjacent ranges with wide metadata.
    const std::array ranges{VertexUVRange{0,5,stride},VertexUVRange{5,2,stride}};
    const Bounds bounds{{-1,-1,0},{1,1,0}};
    const std::vector<MeshPrimitive> parts{{{0,2},bounds,0,MeshTopology::UnlitPoints},
                                            {{2,2},bounds,1,MeshTopology::UnlitLines},
                                            {{4,3},bounds,2}};
    std::vector<glm::vec2> texcoords(7*stride);
    // Keep an identical copy in UV1 as a reference that never uses
    // sparse vertex addressing. Only UV35 participates in the morph.
    for (size_t i=0;i<7;++i) {
        texcoords[i*stride+33]={.005f,.00124f};
        vertices[i].uv1=texcoords[i*stride+33];
    }
    geometry.vertices=vertices;
    geometry.indices=indices;
    geometry.tangentRanges={};
    geometry.vertexTangents={};
    geometry.uvRanges=ranges;
    geometry.additionalUV=texcoords;
    geometry.rayPrimitives=parts;
    geometry.surfaces=nullptr;
    std::vector<glm::vec2> uv(texcoords.begin()+4*stride,texcoords.end());
    const MorphAttributes attributes{{},{},uv};
    const std::array bind{MorphBinding{2,attributes}};
    geometry.deformation=std::make_shared<DeformationLayout>(vertices,indices,parts,std::array{2u},
                                                            std::span<const SkinBinding>{},bind);
    const MeshAsset mesh{bounds,0,0,3,stride+2};
    RenderScene world({mesh},parts,std::move(table),geometry.deformation,geometry.library);
    // A real slot and packet offset exposes mistakes in indirect commands.
    const auto first=world.add(0,glm::mat4(1),std::array{1u,1u,1u});
    world.setVisible(first,false);
    world.add(0,glm::mat4(1),std::array{0u,0u,0u});
    auto opts=options(path,RayMode::Off);
    auto view=camera();
    view.eye.x=view.target.x=0;
    Renderer renderer(OffscreenTarget{size,size},geometry,standard::shaders(geometry),opts);
    std::vector<uint32_t> original;
    auto read=[&](std::string_view prefix,bool restored=false) {
        auto image=renderer.renderMappedDisplay(view,world);
        if (original.empty()) original.assign(image.begin(),image.end());
        if (restored) check(std::ranges::equal(image,original),"Wide UV reset changed pixels");
        std::array<unsigned,3> regions{};
        for (size_t i=0;i<image.size();++i) {
            unsigned pixel=image[i];
            unsigned r=(pixel>>16)&255u,g=(pixel>>8)&255u;
            if (r>g+48) ++regions[i/size<57 ? 0 : i/size<89 ? 1 : 2];
        }
        std::cout<<"Mixed "<<unsigned(path)<<" "<<prefix<<" points="<<regions[0]<<" line="<<regions[1]
                 <<" triangle="<<regions[2]<<std::endl;
        return regions;
    };
    const auto bindRegion=read("bind");
    for (size_t i=0;i<3;++i) uv[i*stride+33].y=.009f;
    const PoseUpdate painted{2,PoseUpdate::Morph{std::span(vertices).subspan(4),attributes}};
    world.setPose({&painted,1});
    const auto hidden=read("hidden");
    world.resetDeformation(2);
    const auto reset=read("reset",true);
    check(bindRegion[0]==2 && bindRegion[1]>150 && bindRegion[2]>9500,"Mixed primitive source changed");
    check(hidden[0]==bindRegion[0] && hidden[1]==bindRegion[1] && hidden[2]==0,"Wide morph failed");
    check(reset==bindRegion,"Wide morph reset failed");
    if (path==RenderPath::Visibility) {
        check(inputs[12].source==35 && inputs[13].source==35,"Missing sparse test coordinates");
        // Project the alternating emission stripes at about two texels
        // per pixel. Each pose has a nonzero gradient on only one axis.
        // UV1 uses the primary interpolation and UV35 the sparse hit data.
        auto striped=[&](bool vertical) {
            auto posed=vertices;
            auto streams=uv;
            for (size_t i=0;i<3;++i) {
                const float y=vertical ? (i==2 ? .00062f : .00512f) : .00352f+.0035f*posed[4+i].position.x;
                posed[4+i].uv1=streams[i*stride+33]={.005f,y};
            }
            const PoseUpdate pose{2,PoseUpdate::Morph{std::span(posed).subspan(4),{{},{},streams}}};
            world.setPose({&pose,1});
            auto image=renderer.renderMappedDisplay(view,world);
            return std::vector<uint32_t>(image.begin(),image.end());
        };
        const auto horizontal=striped(false),vertical=striped(true);
        check(horizontal!=original && vertical!=original && horizontal!=vertical,
              "Mapped UV gradient probes did not distinguish both axes");
        world.resetDeformation(2);
        auto primary=std::make_shared<NativeTextures>(*native);
        for (auto& transform:primary->layers[0].factors.transforms)
            if (transform.source==35) transform.source=1;
        auto edit=std::make_shared<NativeTextureEdit>();
        edit->source=std::move(primary);
        edit->rebuild=true;
        renderer.replaceTextureLayers(world.geometryKey(),std::array{TexturePatch{0,{},{},edit}});
        check(std::ranges::equal(renderer.renderMappedDisplay(view,world),original),
              "Identical primary and sparse UVs produced different visibility frames");
        world.setPose({&painted,1});
        check(std::ranges::equal(renderer.renderMappedDisplay(view,world),original),
              "Changing UV35 affected the rebound UV1 material");
        check(striped(false)==horizontal && striped(true)==vertical,
              "Varying primary and sparse UVs produced different visibility frames");
    }
}

void run(RayMode rays,bool variants) {
    Fixture f;
    card(f,variants);
    auto session=scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    const auto geometry=assets.geometry();
    assets.publish();
    auto& world=assets.target();
    const auto materials=world.materials();
    check(materials.size()==(variants ? 37u : 2u) && materials[0].frontOnly && !materials[1].frontOnly &&
          materials[0].sampling.surface.coordinate()==1 && materials[0].sampling.normal.coordinate()==2 &&
          materials[0].sampling.emission.coordinate()==3 && !geometry.vertexTangents.empty() &&
          !geometry.additionalUV.empty() && geometry.singleSided,"Lost a packed material or vertex attribute");
    if (variants) {
        const auto& transforms=geometry.nativeTextures->layers[0].factors.transforms;
        check(transforms.size()==4 && std::ranges::all_of(transforms,[](auto& t){return t.source==35;}),
              "Variant palette lost its independent material transforms");
    }
    if (rays==RayMode::Off) {
        for (auto path:{RenderPath::Visibility,RenderPath::GBuffer}) normals(f,geometry,world,path);
        for (auto path:{RenderPath::Forward,RenderPath::GBuffer}) faces(geometry,world,path,rays,variants);
        auto disabled=geometry;
        disabled.singleSided=false;
        Renderer guard(OffscreenTarget{64,64},disabled,standard::shaders(disabled),options(RenderPath::Visibility,rays));
        reject([&]{(void)guard.renderMappedDisplay(camera(),world);});
    }
    faces(geometry,world,RenderPath::Visibility,rays,variants);
}
} // namespace

int main(int argc,char** argv) {
    try {
        auto mode=cosmic::RayMode::Off;
        if (argc==2 && std::string_view(argv[1])=="--rays") mode=cosmic::RayMode::Automatic;
        else if (argc==2 && std::string_view(argv[1])=="--software") mode=cosmic::RayMode::Software;
        else if (argc!=1) throw std::invalid_argument("Expected --rays or --software");
        {
            cosmic::Application host({.mode=cosmic::WindowMode::Offscreen});
            run(mode,false);
            run(mode,true);
            if (mode==cosmic::RayMode::Off)
                for (auto path:{RenderPath::Forward,RenderPath::GBuffer,RenderPath::Visibility}) mixedUV(path);
        }
        check(!cosmic::Renderer::validationErrors(),"GPU validation errors during imported attribute checks");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
