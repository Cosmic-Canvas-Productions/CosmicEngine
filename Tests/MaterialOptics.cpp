#include "ContentFixture.hpp"
#include "LinearCapture.hpp"
#include <Application/Application.hpp>
#include <Content/RenderAssets.hpp>
#include <Renderer/Standard.hpp>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_surface.h>

#include <cmath>
#include <iostream>

namespace {
using namespace content_test;
using namespace cosmic;
constexpr unsigned side=64,width=6*side,height=10*side;

void targets(Fixture& f,bool cache) {
    // All material inputs are real textures. Distinct RGB and alpha
    // values expose channel routing and linear vs sRGB mistakes.
    auto png=[&](const char* path,std::array<uint8_t,4> sample,bool stripes=false) {
        const int length=stripes ? 32 : 1;
        std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> surface(
            SDL_CreateSurface(length,1,SDL_PIXELFORMAT_RGBA32),SDL_DestroySurface);
        check(bool(surface),"Could not allocate optical probe");
        auto data=static_cast<uint8_t*>(surface->pixels);
        for (int i=0;i<length;++i) {
            std::ranges::copy(sample,data+4*i);
            if (stripes && i%2) std::fill_n(data+4*i,3,uint8_t(0));
        }
        check(SDL_SavePNG(surface.get(),pathToUtf8(f.root/path).c_str()),"Could not write optical input");
    };
    png("Red.png",{255,0,0,0});
    png("Green.png",{0,255,0,255});
    png("Blue.png",{0,0,255,255});
    png("Axis.png",{255,128,255,255});
    png("White.png",{255,255,255,255});
    png("Lines.png",{255,255,255,255},true);
    png("Quarter.png",{64,255,255,255});

    // Independent flat normals on a closed box. Two differently scaled
    // instances test world-space optical depth. Raster uses the thickness
    // map. Both tracing backends must find the real exit of the volume.
    std::string bin=shape().substr(0,64);
    bin+=bin;
    for (int i=4;i<8;++i) {
        const float depth=-.5f;
        std::memcpy(bin.data()+16*i+8,&depth,sizeof(float));
    }
    for (int index:{0,1,2,2,3,0,6,5,4,4,7,6,0,4,5,5,1,0,1,5,6,6,2,1,2,6,7,7,3,2,3,7,4,4,0,3})
        append(bin,uint16_t(index));
    write(f.root/"Shape.bin",bin);

    std::string meshes,nodes,scene,materials;
    auto join=[](std::string& list,const std::string& value) {
        if (!list.empty()) list+=',';
        list+=value;
    };
    unsigned count{};
    auto put=[&](unsigned col,unsigned row,std::string extensions,std::string pbr={},bool box=false,
                 float depthScale=1,bool tilted=false,bool background=false,std::string properties={}) {
        auto id=std::to_string(count++);
        float x=2.f*float(col)-5.f,y=2.f-2.f*float(row);
        if (pbr.empty()) pbr=R"("baseColorFactor":[0,0,0,1],"metallicFactor":0,"roughnessFactor":0.4)";
        join(scene,id);
        join(materials,R"({"name":"Probe )"+id+R"(","doubleSided":true,"pbrMetallicRoughness":{)"+
            pbr+"},"+properties+R"("extensions":{)"+extensions+"}}");
        join(meshes,R"({"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":)"+
            std::string(box ? "3" : "2")+R"(,"material":)"+id+"}]}");
        const std::string rotation=row>=8 ? R"("rotation":[0,0.217267783,0,0.976112038],)" :
            tilted ? R"("rotation":[0,0.342897807,0,0.939372713],)" : "";
        join(nodes,R"({"mesh":)"+id+","+rotation+R"("translation":[)"+std::to_string(x)+','+
            std::to_string(y)+','+(background ? "-2" : "0")+R"(],"scale":[0.92,0.92,)"+
            std::to_string(depthScale)+"]}");
    };
    constexpr auto dark=R"("KHR_materials_specular":{"specularTexture":{"index":0}})";
    put(0,0,dark);
    put(1,0,R"("KHR_materials_specular":{"specularTexture":{"index":2},"specularColorFactor":[4,4,4],
        "specularColorTexture":{"index":0}})");
    put(2,0,std::string(dark)+R"(,"KHR_materials_sheen":{"sheenColorFactor":[1,1,1],
        "sheenRoughnessFactor":1,"sheenColorTexture":{"index":1},"sheenRoughnessTexture":{"index":2}})");
    put(3,0,R"("KHR_materials_specular":{})");
    for (unsigned i:{0u,1u}) {
        put(i+4,0,std::string(R"("KHR_materials_anisotropy":{"anisotropyStrength":0.97,"anisotropyTexture":{"index":3},
            "anisotropyRotation":)")+(i ? "1.570796327" : "0")+"}",
            R"("baseColorFactor":[1,1,1,1],"metallicFactor":1,"roughnessFactor":0.27)");
        put(i,1,std::string(R"("KHR_materials_iridescence":{"iridescenceFactor":1,"iridescenceTexture":{"index":0},
            "iridescenceThicknessTexture":{"index":1},"iridescenceIor":1.95,"iridescenceThicknessMaximum":)")+
            (i ? "465" : "320")+"}");
    }
    constexpr auto leaf=R"("baseColorFactor":[1,0,0,1],"metallicFactor":0,"roughnessFactor":0.65)";
    constexpr auto diffuse=R"("KHR_materials_diffuse_transmission":{"diffuseTransmissionFactor":1,
        "diffuseTransmissionColorTexture":{"index":2},"diffuseTransmissionTexture":{"index":1}})";
    put(2,1,diffuse,leaf);
    put(3,1,R"("KHR_materials_diffuse_transmission":{"diffuseTransmissionFactor":0})",leaf);
    put(4,1,R"("KHR_materials_iridescence":{"iridescenceFactor":1,"iridescenceThicknessMaximum":0})");
    put(5,1,R"("KHR_materials_specular":{"specularFactor":1,"specularColorFactor":[1,1,1]})");
    for (unsigned col=0;col<6;++col) {
        const bool prism=col==3 || col==4;
        std::string ior=prism ? "1.5" : "1";
        std::string volume=col==5 ? R"("thicknessFactor":0)" : R"("thicknessFactor":0.5,"thicknessTexture":{"index":1})";
        if (col==1 || col==2 || col==5) volume+=R"(,"attenuationDistance":0.5,"attenuationColor":[1,0.5,0.25])";
        std::string ext=R"("KHR_materials_transmission":{"transmissionFactor":1},"KHR_materials_ior":{"ior":)"+ior+
            R"(},"KHR_materials_volume":{)"+volume+"}";
        if (col==4) ext+=R"(,"KHR_materials_dispersion":{"dispersion":15})";
        put(col,2,ext,R"("metallicFactor":0,"roughnessFactor":0)",col!=5,col==2 ? 2.f : 1.f,prism);
        put(col,2,R"("KHR_materials_unlit":{})",prism ? R"("baseColorTexture":{"index":5})" :
            R"("baseColorFactor":[1,1,1,1])",false,1,false,true);
    }
    // An empty specular extension must not change either the thin film
    // or the balance of diffuse and specular in a partial metal.
    for (unsigned i:{0u,1u}) {
        std::string ext=R"("KHR_materials_ior":{"ior":1.25})";
        if (i) ext+=R"(,"KHR_materials_specular":{})";
        put(i,3,ext+R"(,"KHR_materials_iridescence":{"iridescenceFactor":1,
            "iridescenceIor":1.6,"iridescenceThicknessMaximum":350})",
            R"("baseColorFactor":[1,0,0,1],"metallicFactor":0.45,"roughnessFactor":0.38)");
        put(i+2,3,ext,R"("baseColorFactor":[1,0.25,0.125,1],"metallicFactor":0.55,"roughnessFactor":0.92)");

        // Without vertex tangents, the normal texture defines the frame
        // even when a direction image uses independent, unrotated UVs.
        std::string normal=R"("normalTexture":{"index":3,"scale":0)";
        if (i) normal+=R"(,"extensions":{"KHR_texture_transform":{"rotation":1.570796327}})";
        put(i+4,3,R"("KHR_materials_anisotropy":{"anisotropyStrength":0.97,"anisotropyTexture":{"index":3}})",
            R"("baseColorTexture":{"index":4},"metallicFactor":1,"roughnessFactor":0.27)",
            false,1,false,false,normal+"},");
    }
    // At the oblique sun angle each receiver sees the sun through the
    // pane one column to its right. The panes also share a camera angle.
    for (unsigned i:{0u,1u,2u}) {
        put(i*2,4,{},R"("metallicFactor":0,"roughnessFactor":0.55)",false,1,false,true);
        std::string pane=R"("KHR_materials_transmission":{"transmissionFactor":1})";
        if (i) pane+=R"(,"KHR_materials_iridescence":{"iridescenceFactor":1,"iridescenceIor":5,
            "iridescenceTexture":{"index":0},"iridescenceThicknessTexture":{"index":1}})";
        if (i==2) pane+=R"(,"KHR_materials_sheen":{"sheenColorFactor":[1,1,1],"sheenColorTexture":{"index":1},
            "sheenRoughnessFactor":1,"sheenRoughnessTexture":{"index":2}})";
        put(i*2+1,4,pane,R"("metallicFactor":0,"roughnessFactor":0)");
    }
    for (unsigned i:{0u,1u}) {
        put(i,5,std::string(R"("KHR_materials_iridescence":{"iridescenceFactor":1,"iridescenceIor":)")+
            (i ? "65536" : "4096")+"}");
        put(i+2,5,R"("KHR_materials_iridescence":{"iridescenceFactor":1,"iridescenceIor":1.95})",
            i ? R"("baseColorFactor":[0,0,0,0.5],"metallicFactor":0,"roughnessFactor":0.4)" : "",
            false,1,false,false,i ? R"("alphaMode":"BLEND",)" : "");
    }
    put(4,5,R"("KHR_materials_specular":{"specularColorFactor":[4,0,0]})");
    put(5,5,R"("KHR_materials_pbrSpecularGlossiness":{"diffuseFactor":[0,0,0,1],
        "specularFactor":[0.16,0,0],"glossinessFactor":0.6})");
    // The thin panels have a black base. The transmitted diffuse dye
    // must come from the independent green map. Red has zero alpha.
    // Two closed volumes differ only in their scattering strength.
    for (unsigned i=0;i<6;++i) {
        const bool thick=i>=4;
        const auto g=i==1 ? "0.6" : i==2 ? "-0.6" : "0";
        std::string ext=R"("KHR_materials_transmission":{"transmissionFactor":1},
            "KHR_materials_ior":{"ior":1},"KHR_materials_scatter":{
                "scatterStrengthFactor":1,"multiscatterColorTexture":{"index":1},
                "scatterStrengthTexture":{"index":)";
        ext+=i==3 || i==5 ? "0" : "2";
        ext+=R"(},"scatterAnisotropy":)";
        ext+=g;
        ext+="}";
        if (thick) ext+=R"(,"KHR_materials_volume":{"thicknessFactor":0.5,
            "attenuationDistance":0.5,"attenuationColor":[0.3,0.3,0.3]})";
        put(i,6,ext,thick ? R"("metallicFactor":0,"roughnessFactor":0)" :
            R"("baseColorFactor":[0,0,0,1],"metallicFactor":0,"roughnessFactor":0)",thick);
    }
    // The volume mode comes from the thickness factor. A zero green
    // texel gives raster a distance of zero, while a traced ray measures
    // the real box depth. Neither case becomes thin-wall scattering.
    for (unsigned i=0;i<6;++i) {
        const bool thick=i!=2 && i!=5;
        const bool tinted=i==3 || i==4;
        std::string ext=R"("KHR_materials_transmission":{"transmissionFactor":1},
            "KHR_materials_ior":{"ior":1},"KHR_materials_scatter":{"scatterStrengthFactor":)";
        ext+=i==5 ? "0" : "1";
        ext+=tinted ? R"(,"multiscatterColorFactor":[0,0,0])" : R"(,"multiscatterColorFactor":[0,1,0])";
        ext+=R"(},"KHR_materials_volume":{"thicknessFactor":)";
        ext+=thick ? "0.5" : "0";
        ext+=R"(,"thicknessTexture":{"index":)";
        ext+=i==0 || i==3 ? "0}" : "1}";
        if (tinted) ext+=R"(,"attenuationDistance":0.5,"attenuationColor":[1,0.5,0.25])";
        ext+="}";
        put(i,7,ext,R"("metallicFactor":0,"roughnessFactor":0)",thick);
        put(i,7,R"("KHR_materials_unlit":{})",R"("baseColorFactor":[1,1,1,1])",false,1,false,true);
    }
    // The last two rows face the half vector of the lateral light.
    // The camera light should peak on a retroreflector and the lateral
    // light on an ordinary mirror. Check dielectric and conductor lobes
    // independently, including a red-only texel with zero alpha.
    for (unsigned row:{8u,9u}) {
        for (unsigned i=0;i<6;++i) {
            std::string layer=R"("KHR_materials_retroreflection":{"retroreflectionFactor":)";
            layer+=i==0 ? "0" : i==2 ? "0.5" : i==5 ? "0.625" : "1";
            if (i>=3) {
                layer+=R"(,"retroreflectionTexture":{"index":)";
                layer+=i==3 ? "0}" : i==4 ? "1}" : "6}";
            }
            layer+="}";
            put(i,row,layer,row==8 ? R"("baseColorFactor":[0,0,0,1],"metallicFactor":0,"roughnessFactor":0.35)" :
                R"("baseColorFactor":[0.4,0.4,0.4,1],"metallicFactor":1,"roughnessFactor":0.35)");
        }
    }
    std::string extensions=R"(["KHR_materials_retroreflection","KHR_materials_scatter","KHR_materials_specular","KHR_materials_sheen","KHR_materials_anisotropy",
        "KHR_materials_iridescence","KHR_materials_diffuse_transmission","KHR_materials_volume",
        "KHR_materials_transmission","KHR_materials_ior","KHR_materials_dispersion","KHR_materials_unlit",
        "KHR_texture_transform","KHR_materials_pbrSpecularGlossiness"])";
    write(f.original,R"({"asset":{"version":"2.0"},"extensionsUsed":)"+extensions+
        R"(,"extensionsRequired":)"+extensions+R"(,"scene":0,"scenes":[{"nodes":[)"+scene+
        R"(]}],"nodes":[)"+nodes+R"(],"meshes":[)"+meshes+R"(],"materials":[)"+materials+R"(],
        "samplers":[{"magFilter":9728,"minFilter":9728}],
        "textures":[{"source":0},{"source":1},{"source":2},{"source":3},{"source":4},{"source":5,"sampler":0},{"source":6}],
        "images":[{"uri":"Red.png"},{"uri":"Green.png"},{"uri":"Blue.png"},{"uri":"Axis.png"},
                  {"uri":"White.png"},{"uri":"Lines.png"},{"uri":"Quarter.png"}],
        "buffers":[{"uri":"Shape.bin","byteLength":200}],
        "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":128,"byteStride":16},
                       {"buffer":0,"byteOffset":128,"byteLength":72}],
        "accessors":[{"bufferView":0,"count":8,"componentType":5126,"type":"VEC3","min":[-1,-1,-0.5],"max":[1,1,0]},
                     {"bufferView":0,"byteOffset":12,"count":8,"normalized":true,"componentType":5123,"type":"VEC2"},
                     {"bufferView":1,"count":6,"componentType":5123,"type":"SCALAR"},
                     {"bufferView":1,"count":36,"componentType":5123,"type":"SCALAR"}]})");
    if (!cache) f.options.chartDensity=0;
    auto loaded=f.create();
    check(!loaded->approximate(),"Optical source lost required features");
    unsigned boundaries{};
    for (const auto& layer:loaded->materials()) {
        const auto& pixels=*layer.data;
        if (pixels.native.factors.physical.surface[2]<=0) continue;
        check(!pixels.frontOnly && pixels.renderFrontOnly(),"Lost the source or effective winding of a volume");
        ++boundaries;
    }
    check(boundaries==11,"Wrong volume boundary count");
    loaded->saveNew(f.pack);
}

glm::vec3 mean(const LinearCapture& frame,unsigned col,unsigned row,unsigned radius=10) {
    glm::dvec3 total{};
    for (unsigned y=row*side+32-radius;y<row*side+32+radius;++y)
        for (unsigned x=col*side+32-radius;x<col*side+32+radius;++x)
            total+=glm::dvec3(frame.rgb[y*width+x]);
    return glm::vec3(total/double(4*radius*radius));
}

void print(const LinearCapture& frame) {
    for (unsigned y=0;y<height/side;++y) {
        for (unsigned x=0;x<6;++x) {
            auto c=mean(frame,x,y);
            std::cout << "(" << c.r << ',' << c.g << ',' << c.b << ") ";
        }
        std::cout << std::endl;
    }
}

float split(const LinearCapture& image,unsigned col) {
    double sum{};
    for (unsigned y=138;y<182;++y) for (unsigned x=side*col+17;x<side*col+42;++x) {
        auto rgb=image.rgb[y*width+x];
        sum+=std::abs(rgb.r-rgb.b);
    }
    return float(sum/(44*25));
}

void verify(const Fixture& f,const Geometry& geometry,RenderScene& world,RenderPath path,RayMode mode,bool cache=false) {
    RendererOptions opts;
    opts.validate=true;
    opts.rays=mode;
    opts.path=path;
    opts.pipelineWorkers=2;
    opts.ambient=AmbientMode::Off;
    opts.gi=cache ? GlobalIllumination::SurfaceCache : GlobalIllumination::Environment;
    opts.antialiasing=AntiAliasing::Off;
    opts.multisample=opts.optics=false;
    Renderer renderer(OffscreenTarget{width,height},geometry,standard::shaders(geometry),opts);
    View view{};
    view.verticalFovRadians=1.f;
    view.eye={0,-7,4};
    view.target={0,-7,0};
    view.orthographicHeight=20;
    view.cut=view.resetTransport=true;
    view.lighting.skyLux=0;
    view.lighting.ev100=0;
    const auto file=f.root/"Optical.exr";
    auto capture=[&](glm::vec3 direction,float lux) {
        view.lighting.sunLux=lux;
        view.lighting.daylight.direction=glm::normalize(direction);
        check(renderer.render(view,world,pathToUtf8(file).c_str()),"Material capture failed");
        LinearCapture frame(file,width,height);
        print(frame);
        return frame;
    };
    auto measure=[&](bool traced) {
        std::cout << "Path " << unsigned(path) << " rays " << unsigned(mode) << " reference " << traced << std::endl;
        auto lit=capture({0,.01f,1},10);
        auto dark=mean(lit,0,0),redValue=mean(lit,1,0),control=mean(lit,3,0);
        auto filmA=mean(lit,0,1),filmB=mean(lit,1,1);
        check(control.g>.001f && glm::length(dark)<control.g*.05f,
              "Zero specular alpha retained a dielectric lobe");
        check(redValue.r>control.r*2.7f && redValue.r>10*std::max(redValue.g,redValue.b),
              "Specular strength, color or alpha was ignored");
        check(glm::length(filmA-filmB)>.1f*control.g &&
              std::abs(filmA.r-filmA.b)+std::abs(filmB.r-filmB.b)>.1f*control.g,
              "Iridescent thickness produced no spectral change");
        for (auto col:{4u,5u}) check(glm::length(mean(lit,col,1)-control)<.08f*control.g,
                                     "Neutral extension changed dielectric reflection");
        for (auto col:{0u,2u}) {
            const auto plain=mean(lit,col,3),explicitLayer=mean(lit,col+1,3);
            check(glm::length(plain-explicitLayer)<.04f*glm::length(plain),
                  "An empty specular layer changed a partially metallic surface");
        }
        // Both extreme indices approach unit reflection. Film inputs
        // can exceed the finite half-float range on the deferred path.
        const auto high=mean(lit,0,5),higher=mean(lit,1,5);
        check(high.g>control.g && glm::length(higher-high)<.03f*glm::length(high),
              "Large legal thin-film IOR lost its reflection");
        const auto painted=mean(lit,2,5),blended=mean(lit,3,5);
        check(glm::length(2.f*blended-painted)<.15f*glm::length(painted),
              "Alpha blending lost the spectral response");
        const auto dyed=mean(lit,4,5),legacy=mean(lit,5,5);
        check(dyed.r>control.r && glm::length(dyed-legacy)<.04f*dyed.r,
              "Layered and specular-glossiness materials interfered in one draw set");
        auto lateral=capture({.72f,.025f,.6f},12);
        for (auto row:{8u,9u}) {
            auto retro=[&](const LinearCapture& image,bool aligned) {
                const auto ordinary=mean(image,0,row),full=mean(image,1,row);
                const auto peak=aligned ? full : ordinary;
                const auto tail=aligned ? ordinary : full;
                check(peak.g>.001f && peak.g>4*tail.g,"Retroreflection peak was missing or reversed");
                constexpr float factors[]={0,1,.5f,1,0,.625f*64.f/255.f};
                for (unsigned col=2;col<6;++col) {
                    const auto expected=glm::mix(ordinary,full,factors[col]);
                    check(glm::length(mean(image,col,row)-expected)<.045f*glm::length(peak),
                          "Retroreflection changed the red channel, transfer function or linear blend");
                }
            };
            retro(lit,true);
            retro(lateral,false);
        }
        auto sheen=mean(lateral,2,0);
        check(sheen.g>.001f && sheen.g>10*std::max(sheen.r,sheen.b),
              "Sheen failed to reflect its independent dye");
        check(mean(lateral,4,0).g>2.f*mean(lateral,5,0).g,
              "Rotating the tangent frame did not rotate the anisotropic highlight");
        check(mean(lateral,4,3).g>2.f*mean(lateral,5,3).g,
              "Changing normal UVs did not reorient anisotropy in the generated tangent frame");
        if (mode!=RayMode::Off) {
            const float clear=mean(lateral,0,4).g,film=mean(lateral,2,4).g,fiber=mean(lateral,4,4).g;
            check(fiber>0 && fiber<.98f*film && film<.8f*clear,
                  "Direct light passed through an iridescent or fiber coating without attenuation");
        }
        auto back=capture({0,.01f,-1},12);
        auto dye=mean(back,2,1);
        check(dye.b>.001f && dye.b>5*std::max(dye.r,dye.g) && mean(back,3,1).b<dye.b*.1f,
              "Diffuse transmission used the face dye or the wrong hemisphere");
        // For g=+/-0.6 the same-side and opposite-side fractions
        // are 0.2 and 0.8, compared to 0.5 for isotropic scattering.
        auto scatterCheck=[&](const LinearCapture& frame,unsigned weak,unsigned strong) {
            const auto neutral=mean(frame,0,6),dim=mean(frame,weak,6),bright=mean(frame,strong,6);
            const auto off=mean(frame,3,6);
            check(neutral.g>.001f && neutral.g>8*std::max(neutral.r,neutral.b) &&
                  off.g<.08f*neutral.g && std::abs(dim.g/neutral.g-.4f)<.12f &&
                  std::abs(bright.g/neutral.g-1.6f)<.18f,
                  "Scattering changed phase, tint, strength alpha or hemisphere");
        };
        scatterCheck(lit,1,2);
        scatterCheck(back,2,1);
        auto medium=mean(lit,4,6),absorber=mean(lit,5,6);
        check(medium.g>.0005f && medium.g>4*std::max(medium.r,medium.b) &&
              medium.g>absorber.g+.0005f,"Volume scattering lost the attenuated green contribution");
        auto unlit=capture({0,.01f,1},0);
        auto white=mean(unlit,0,2);
        auto one=mean(unlit,1,2),two=mean(unlit,2,2);
        check(white.g>.05f && glm::length(white-mean(unlit,5,2))<.15f*white.g,
              "Transparent volume or zero thickness changed the neutral backdrop");
        for (auto v:{one,two}) check(v.r>0 && v.r>v.g && v.g>v.b,
                                    "Volume absorption did not preserve the dye");
        const auto relative=[&](glm::vec3 color) { return color/color.r; };
        check(glm::length(relative(one)-glm::vec3(1,.5f,.25f))<.06f &&
              glm::length(relative(two)-glm::vec3(1,.25f,.0625f))<.06f,
              "Optical distance disagrees with Beer attenuation under nonuniform scale");
        for (auto col:{0u,1u,5u})
            check(glm::length(mean(unlit,col,7)-white)<.15f*white.g,
                  "A black thickness texel made a clear volume scatter like a sheet");
        const auto sheet=mean(unlit,2,7);
        check(std::max(sheet.r,sheet.b)<.08f*white.g,
              "A fully scattering thin wall retained specular transmission");
        const auto mapped=mean(unlit,3,7),full=mean(unlit,4,7);
        check(mapped.r>.8f*white.r && full.r>.8f*white.r &&
              glm::length(relative(full)-glm::vec3(1,.5f,.25f))<.06f &&
              glm::length(relative(mapped)-(traced ? glm::vec3(1,.5f,.25f) : glm::vec3(1)))<.06f,
              "A black thickness texel changed volume mode or the true ray length");
        std::cout << "Spectral contrast " << split(unlit,3) << " / " << split(unlit,4) << std::endl;
        check(split(unlit,4)>split(unlit,3)+.03f*white.g,"Dispersive volume did not separate the three bands");
    };
    measure(false);
    if (mode!=RayMode::Off && !cache) {
        check(renderer.canPathTrace(),"Missing optical path tracer");
        renderer.setPathTracing(true);
        measure(true);
    }
}

void run(RayMode mode,bool cache) {
    Application host({.mode=WindowMode::Offscreen});
    Fixture f;
    targets(f,cache);
    auto session=scene::Session::load(f.scene);
    cc::RenderAssets assets(session,session.revision(),f.pack,2);
    const auto geometry=assets.geometry();
    check(geometry.usesOpticalLayers() && geometry.transmissiveMaterials &&
          geometry.nativeTextures && geometry.thinSheets,"Missing physical material input");
    assets.publish();
    if (mode==RayMode::Off) {
        verify(f,geometry,assets.target(),RenderPath::Forward,mode);
        verify(f,geometry,assets.target(),RenderPath::GBuffer,mode);
    }
    verify(f,geometry,assets.target(),RenderPath::Visibility,mode,cache);
}
} // namespace

int main(int argc,char** argv) {
    try {
        auto mode=cosmic::RayMode::Off;
        const bool cache=argc==2 && std::string_view(argv[1])=="--cache";
        if (cache || (argc==2 && std::string_view(argv[1])=="--rays")) mode=cosmic::RayMode::Automatic;
        else if (argc==2 && std::string_view(argv[1])=="--software") mode=cosmic::RayMode::Software;
        else if (argc!=1) throw std::invalid_argument("Expected --rays, --software or --cache");
        run(mode,cache);
        check(!cosmic::Renderer::validationErrors(),"GPU validation errors during material comparisons");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
