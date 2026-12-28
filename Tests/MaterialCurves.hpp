#pragma once

#include "CharacterFixture.hpp"
#include "LinearCapture.hpp"
#include <Content/CharacterScene.hpp>
#include <Content/LevelView.hpp>

#include <cmath>
#include <iostream>
#include <optional>

namespace character_test {

enum class CurveSurface { Unlit, DiffuseTransmission, Scattering };

inline std::string materialCurves(CurveSurface kind,bool reference=false,float repeatedOffset=.5f,float phase=-.8f) {
    const bool unlit=kind==CurveSurface::Unlit;
    const bool scatter=kind==CurveSurface::Scattering;
    std::string bytes,views,accessors,samplers,channels;
    uint32_t count=0;
    auto stream=[&](unsigned width,std::initializer_list<float> row,std::string bounds="") {
        const auto start=bytes.size();
        for (auto v:row) append(bytes,v);
        if (count) { views+=','; accessors+=','; }
        views+=R"({"buffer":0,"byteOffset":)"+std::to_string(start)+
            R"(,"byteLength":)"+std::to_string(bytes.size()-start)+"}";
        accessors+=R"({"bufferView":)"+std::to_string(count)+
            R"(,"componentType":5126,"count":)"+std::to_string(row.size()/width)+
            R"(,"type":")"+(width==1 ? std::string("SCALAR") : "VEC"+std::to_string(width))+"\""+bounds+"}";
        return count++;
    };
    stream(1,{0,2},R"(,"min":[0],"max":[2])");
    stream(3,{-1,-1,0,1,-1,0,1,1,0, -1,-1,0,1,1,0,-1,1,0},R"(,"min":[-1,-1,0],"max":[1,1,0])");
    stream(2,{.25f,.5f,.25f,.5f,.25f,.5f, .25f,.5f,.25f,.5f,.25f,.5f});
    const auto channel=[&](const std::string& path,std::initializer_list<float> row) {
        const auto index=stream(uint32_t(row.size()/2),row);
        if (index>3) { samplers+=','; channels+=','; }
        samplers+=R"({"input":0,"output":)"+std::to_string(index)+"}";
        channels+=R"({"sampler":)"+std::to_string(index-3)+R"(,"target":{"path":"pointer",
            "extensions":{"KHR_animation_pointer":{"pointer":"/materials/0/)"+path+R"("}}}})";
    };
    const std::string pbr="pbrMetallicRoughness/", transform="/extensions/KHR_texture_transform/";
    channel(pbr+"baseColorFactor",{1,1,1,.7f, .5f,.8f,.3f,.6f});
    channel(pbr+"baseColorTexture"+transform+"offset",{0,0,.5f,0});
    channel("alphaCutoff",{0,.4f});
    std::string extensions=R"("KHR_materials_unlit")";
    std::string extra=R"("extensions":{"KHR_materials_unlit":{}})";
    std::string surface;
    if (!unlit) {
        extensions=R"("KHR_materials_emissive_strength","KHR_materials_clearcoat","KHR_materials_transmission",
                     "KHR_materials_ior","KHR_materials_volume","KHR_materials_specular","KHR_materials_sheen",
                     "KHR_materials_anisotropy","KHR_materials_iridescence","KHR_materials_diffuse_transmission",
                     "KHR_materials_dispersion","KHR_materials_retroreflection")";
        surface=R"(,"metallicRoughnessTexture":{"index":0,"extensions":{"KHR_texture_transform":{}}})";
        extra=R"("normalTexture":{"index":0},"occlusionTexture":{"index":0},
            "emissiveFactor":[0.2,0.3,0.4],"extensions":{
              "KHR_materials_emissive_strength":{"emissiveStrength":0},
              "KHR_materials_clearcoat":{"clearcoatNormalTexture":{"index":0}},
              "KHR_materials_transmission":{},"KHR_materials_ior":{},
              "KHR_materials_volume":{"attenuationDistance":20},"KHR_materials_specular":{},
              "KHR_materials_sheen":{},"KHR_materials_iridescence":{},
              "KHR_materials_anisotropy":{},"KHR_materials_dispersion":{},
              "KHR_materials_retroreflection":{"retroreflectionFactor":0.2,
                  "retroreflectionTexture":{"index":0,"extensions":{"KHR_texture_transform":{}}}},
              "KHR_materials_diffuse_transmission":{}})";
        if (scatter) {
            extensions=change(extensions,"KHR_materials_diffuse_transmission","KHR_materials_scatter");
            extra=change(extra,R"("KHR_materials_diffuse_transmission":{})",
                R"("KHR_materials_scatter":{"scatterStrengthTexture":{"index":0,"extensions":{"KHR_texture_transform":{}}},
                   "multiscatterColorTexture":{"index":0,"extensions":{"KHR_texture_transform":{}}}})");
        }
        channel(pbr+"metallicRoughnessTexture"+transform+"rotation",{0,1.4f});
        channel(pbr+"metallicRoughnessTexture"+transform+"scale",{1,1,3,2});
        channel(pbr+"roughnessFactor",{1,.3f});
        channel(pbr+"metallicFactor",{1,.1f});
        channel("normalTexture/scale",{1,2});
        channel("occlusionTexture/strength",{1,.2f});
        channel("emissiveFactor",{.2f,.3f,.4f,.4f,.5f,.6f});
        const std::string ext="extensions/KHR_materials_";
        channel(ext+"emissive_strength/emissiveStrength",{0,8});
        channel(ext+"clearcoat/clearcoatFactor",{0,.6f});
        channel(ext+"clearcoat/clearcoatRoughnessFactor",{0,.8f});
        channel(ext+"clearcoat/clearcoatNormalTexture/scale",{1,4});
        channel(ext+"transmission/transmissionFactor",{0,.7f});
        channel(ext+"ior/ior",{1.5f,1.9f});
        channel(ext+"volume/thicknessFactor",{0,.9f});
        channel(ext+"volume/attenuationColor",{1,1,1,.4f,.1f,.3f});
        channel(ext+"volume/attenuationDistance",{20,10});
        channel(ext+"specular/specularFactor",{1,.4f});
        channel(ext+"specular/specularColorFactor",{1,1,1,.1f,.3f,.7f});
        channel(ext+"sheen/sheenRoughnessFactor",{0,.8f});
        channel(ext+"sheen/sheenColorFactor",{0,0,0,.2f,.5f,.3f});
        channel(ext+"iridescence/iridescenceFactor",{0,.8f});
        channel(ext+"iridescence/iridescenceIor",{1.3f,1.5f});
        channel(ext+"iridescence/iridescenceThicknessMinimum",{100,60});
        channel(ext+"iridescence/iridescenceThicknessMaximum",{400,480});
        channel(ext+"anisotropy/anisotropyStrength",{0,.8f});
        channel(ext+"anisotropy/anisotropyRotation",{0,-1.2f});
        channel(ext+"dispersion/dispersion",{0,.3f});
        channel(ext+"retroreflection/retroreflectionFactor",{.2f,.9f});
        channel(ext+"retroreflection/retroreflectionTexture"+transform+"offset",{0,0,-.5f,.625f});
        channel(ext+"retroreflection/retroreflectionTexture"+transform+"rotation",{0,-.25f});
        if (scatter) {
            channel(ext+"scatter/scatterStrengthFactor",{0,.4f});
            channel(ext+"scatter/multiscatterColorFactor",{1,1,1,.6f,.2f,.4f});
            channel(ext+"scatter/scatterAnisotropy",{0,phase});
            channel(ext+"scatter/scatterStrengthTexture"+transform+"offset",{0,0,0,.75f});
            channel(ext+"scatter/multiscatterColorTexture"+transform+"offset",{0,0,.5f,.25f});
        } else {
            channel(ext+"diffuse_transmission/diffuseTransmissionFactor",{0,.4f});
            channel(ext+"diffuse_transmission/diffuseTransmissionColorFactor",{1,1,1,.6f,.2f,.4f});
        }
    }
    // Independent output accessors target the same UV offset, with
    // unrelated channels between them. Retain one identical sampler.
    channel(pbr+"baseColorTexture"+transform+"offset",{0,0,repeatedOffset,0});
    const auto mask=stream(1,{0,1.8f});
    auto json=R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],
      "nodes":[{"name":"Left","mesh":0,"translation":[-1.1,0,0]},
               {"name":"Right","mesh":0,"translation":[1.1,0,0]}],
      "meshes":[{"name":"Billboard","primitives":[{"attributes":{"POSITION":1,"TEXCOORD_0":2},"material":0}]}],
      "extensionsUsed":["KHR_animation_pointer","KHR_texture_transform",)"+extensions+R"(],
      "extensionsRequired":["KHR_animation_pointer","KHR_texture_transform"],
      "materials":[{"name":"Stage","doubleSided":true,"alphaMode":"MASK","alphaCutoff":0,
        "pbrMetallicRoughness":{"baseColorFactor":[1,1,1,0.7],
           "baseColorTexture":{"index":0,"extensions":{"KHR_texture_transform":{}}})"+surface+"},"+extra+R"(}],
      "textures":[{"source":0,"sampler":0}],"images":[{"uri":"Duo.png"}],
      "samplers":[{"magFilter":9728,"minFilter":9728}],
      "buffers":[{"byteLength":)"+std::to_string(bytes.size())+R"(}],
      "bufferViews":[)"+views+R"(],"accessors":[)"+accessors+R"(],
      "animations":[{"name":"Color","samplers":[)"+samplers+R"(],"channels":[)"+channels+R"(]},
        {"name":"Hide","samplers":[{"input":0,"output":)"+std::to_string(mask)+R"(}],
         "channels":[{"sampler":0,"target":{"path":"pointer","extensions":{
             "KHR_animation_pointer":{"pointer":"/materials/0/alphaCutoff"}}}}]}]})";
    if (reference) {
        // Independent, static authoring of the final keys. Keep only the
        // original positions and UVs, without any channels or pose data.
        const auto start=json.find(R"("materials":[)");
        const auto textures=json.find(R"("textures":[)");
        const auto clipKey=json.find(R"("animations":[)");
        check(start<textures && textures<clipKey && clipKey<json.size(),"Bad reference material fixture");
        json=json.substr(0,start)+R"("materials":[{
            "name":"Stage","doubleSided":true,"alphaMode":"MASK","alphaCutoff":0.4,
            "pbrMetallicRoughness":{
              "roughnessFactor":0.3,"metallicFactor":0.1,"baseColorFactor":[0.5,0.8,0.3,0.6],
              "baseColorTexture":{"index":0,"extensions":{"KHR_texture_transform":{"offset":[0.5,0]}}},
              "metallicRoughnessTexture":{"index":0,"extensions":{"KHR_texture_transform":{"rotation":1.4,"scale":[3,2]}}}},
            "normalTexture":{"index":0,"scale":2},"occlusionTexture":{"index":0,"strength":0.2},
            "emissiveFactor":[0.4,0.5,0.6],"extensions":{
              "KHR_materials_emissive_strength":{"emissiveStrength":8},
              "KHR_materials_clearcoat":{"clearcoatFactor":0.6,"clearcoatRoughnessFactor":0.8,
                 "clearcoatNormalTexture":{"index":0,"scale":4}},
              "KHR_materials_transmission":{"transmissionFactor":0.7},"KHR_materials_ior":{"ior":1.9},
              "KHR_materials_volume":{"thicknessFactor":0.9,"attenuationColor":[0.4,0.1,0.3],"attenuationDistance":10},
              "KHR_materials_specular":{"specularFactor":0.4,"specularColorFactor":[0.1,0.3,0.7]},
              "KHR_materials_sheen":{"sheenColorFactor":[0.2,0.5,0.3],"sheenRoughnessFactor":0.8},
              "KHR_materials_iridescence":{"iridescenceFactor":0.8,"iridescenceIor":1.5,
                 "iridescenceThicknessMinimum":60,"iridescenceThicknessMaximum":480},
              "KHR_materials_anisotropy":{"anisotropyStrength":0.8,"anisotropyRotation":-1.2},
              "KHR_materials_dispersion":{"dispersion":0.3},
              "KHR_materials_retroreflection":{"retroreflectionFactor":0.9,
                  "retroreflectionTexture":{"index":0,"extensions":{"KHR_texture_transform":{"offset":[-0.5,0.625],"rotation":-0.25}}}},
              "KHR_materials_diffuse_transmission":{"diffuseTransmissionFactor":0.4,
                 "diffuseTransmissionColorFactor":[0.6,0.2,0.4]}}}],)"+
            json.substr(textures,json.rfind(',',clipKey)-textures)+"}";
        if (scatter) {
            json=change(json,R"("KHR_materials_diffuse_transmission":{"diffuseTransmissionFactor":0.4,
                 "diffuseTransmissionColorFactor":[0.6,0.2,0.4]})",
                 R"("KHR_materials_scatter":{"scatterStrengthFactor":0.4,"multiscatterColorFactor":[0.6,0.2,0.4],
                 "scatterAnisotropy":-0.8,
                 "scatterStrengthTexture":{"index":0,"extensions":{"KHR_texture_transform":{"offset":[0,0.75]}}},
                 "multiscatterColorTexture":{"index":0,"extensions":{"KHR_texture_transform":{"offset":[0.5,0.25]}}}})");
        }
        json=change(change(json,R"("KHR_animation_pointer",)",""),R"("KHR_animation_pointer",)","");
    }
    return glb(json,bytes);
}

inline void animatedSurfaces(CurveSurface kind,bool gpu=false,cosmic::RayMode mode=cosmic::RayMode::Off) {
    const bool unlit=kind==CurveSurface::Unlit;
    const bool scatter=kind==CurveSurface::Scattering;
    namespace sc=cosmic::scene;
    Fixture fixture;
    constexpr std::array<uint8_t,77> duo{
        137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,1,8,6,0,0,0,244,34,127,138,0,0,0,20,
        73,68,65,84,120,1,1,9,0,246,255,0,255,0,0,255,0,255,0,255,16,248,3,253,217,100,188,83,0,0,0,0,73,69,78,68,174,66,96,130};
    write(fixture.root/"Duo.png",image(duo));
    const auto source=fixture.root/"Curves.glb";
    write(source,materialCurves(kind));
    const auto library=cc::createProject(source,fixture.directory,fixture.options);
    const auto asset=cc::Character::fromLibrary(library);
    const auto expected=unlit ? 3u : scatter ? 38u : 35u;
    check(asset && asset->parts().size()==2,"Material-only motion lost placements");
    check(asset->rig().parameters().size()==expected && asset->rig().clips()[0].channels.size()==expected,
          "Material sampler count changed with mesh instancing");
    auto doc=sc::Document::load(fixture.scene);
    std::vector<sc::ObjectId> ids;
    for (auto& item:doc.objects) if (item.mesh) {
        ids.push_back(item.transform.id);
        item.scripts={170};
    }
    const std::array<sc::AssetId,1> scripts{170};
    check(ids.size()==2,"Missing animated material controllers");
    if (!gpu) {
        sc::Document projector;
        auto& light=projector.objects.emplace_back().light.emplace();
        light.outerRadians=.6;
        light.projectionMaterial=library->materials().front().id;
        const cc::SceneAssets surface({library,projector});
        cc::CharacterScene projected(*asset,surface,1,{});
        check(projected.geometry().backgroundOnly && projected.target().materialPoses().size()==1,
              "An isolated projector lost its animated material table");
    }
    const auto near=[](float a,float b) {
        if (!(std::abs(a-b)<.0001f)) {
            std::cerr<<"Value "<<a<<" expected "<<b<<"\n";
            throw std::runtime_error("Wrong animated surface value");
        }
    };
    auto verify=[&](cc::CharacterScene& cast,bool render) {
        auto& world=cast.target();
        check(cast.controllers()==2 && world.materials().size()==3 && world.materialPoses().size()==2,
              "An animated material must share images but keep an independent numeric block");
        const auto geometry=cast.geometry();
        check(geometry.nativeTextures && geometry.nativeTextures->layers.size()==1 &&
              geometry.alphaTests && (unlit || (geometry.usesClearcoat() && geometry.transmissiveMaterials)),
              "Animated material dropped an inactive feature or duplicated the logical image");
        // Physical extension order in the JSON is independent of the
        // material map enumeration. Follow the actual sampled socket.
        const auto coordinate=[&](cosmic::MaterialMap map) {
            const auto& optics=geometry.nativeTextures->layers[0].factors.physical;
            return optics.samplers.at(size_t(map)-cosmic::baseMapCount).coordinate();
        };
        const auto retro=coordinate(cosmic::MaterialMap::Retroreflection);
        const auto first=world.materialBindings(*world.find({ids[0],0}))[0];
        const auto second=world.materialBindings(*world.find({ids[1],0}))[0];
        check(first==1 && second==2,"A material binding escaped its animation controller");
        std::array<cc::CharacterFrame,2> frames{{{ids[0],170,120,0,0},{ids[1],170,240,0,0}}};
        const auto revision=world.worldRevision(),shadow=world.shadowRevision();
        check(cast.sample(frames,120) && world.worldRevision()!=revision &&
              (!world.materials()[first].castShadow || world.shadowRevision()!=shadow),
              "An animated surface reused stale coverage");
        const auto poses=world.materialPoses();
        const auto& left=poses[first-1];
        const auto& right=poses[second-1];
        near(left.factors[0].r,.75f);
        near(right.factors[0].r,.5f);
        near(left.cutoff,.2f);
        near(world.materials()[second].parameters.w,.4f);
        near(world.materials()[0].parameters.w,0);
        const auto& uv=left.transforms.at(0);
        near(uv.offset[0],.25f);
        near(right.transforms.at(0).offset[0],.5f);
        if (!unlit) {
            check(left.transforms.size()==(scatter ? 8u : 6u) && left.transforms[1].source==uv.source,
                  "Coincident transforms were merged before playback");
            near(left.transforms[1].rotation,.7f);
            near(left.transforms[1].scale[0],2);
            near(left.transforms[1].offset[0],0);
            near(left.emission.r,1.2f);
            near(world.materials()[first].emission.b,2);
            const auto& f=left.factors;
            near(f[1].x,.65f);
            near(f[1].y,.55f);
            near(f[2].x,1.5f);
            near(f[2].y,.6f);
            near(f[2].z,.3f);
            near(f[2].w,.4f);
            near(f[3].x,2.5f);
            near(f[3].y,.35f);
            near(f[3].z,1.7f);
            near(f[4].r,.55f);
            near(f[4].w,.7f);
            near(f[5].b,.65f);
            near(f[5].w,15);
            near(f[6].g,.25f);
            near(f[6].w,.4f);
            near(f[7].x,1.4f);
            near(f[7].y,80);
            near(f[7].z,440);
            near(f[7].w,.4f);
            near(f[8].r,.8f);
            near(f[8].w,.2f);
            near(f[9].x,.4f);
            near(f[9].y,-.6f);
            near(f[9].z,.45f);
            near(f[9].w,.15f);
            near(f[10].x,scatter ? -.4f : 0.f);
            near(right.factors[10].x,scatter ? -.8f : 0.f);
            near(f[10].y,.55f);
            near(right.factors[10].y,.9f);
            near(left.transforms.at(retro).offset[0],-.25f);
            near(left.transforms.at(retro).offset[1],.3125f);
            near(left.transforms.at(retro).rotation,-.125f);
            near(right.transforms.at(retro).offset[0],-.5f);
            near(right.transforms.at(retro).rotation,-.25f);
            if (scatter) {
                near(left.transforms.at(coordinate(cosmic::MaterialMap::DiffuseTransmission)).offset[0],0);
                near(left.transforms.at(coordinate(cosmic::MaterialMap::DiffuseTransmission)).offset[1],.375f);
                near(left.transforms.at(coordinate(cosmic::MaterialMap::DiffuseTransmissionColor)).offset[0],.25f);
                near(left.transforms.at(coordinate(cosmic::MaterialMap::DiffuseTransmissionColor)).offset[1],.125f);
            }
        }
        const auto stable=world.materialRevision();
        check(!cast.sample(frames,120) && world.materialRevision()==stable,"A held material changed revision");
        frames[0].secondClip=1;
        frames[0].secondTick=120;
        frames[0].mix=.5f;
        cast.sample(frames,120);
        near(left.cutoff,.55f);
        near(left.factors[10].x,scatter ? -.2f : 0.f);
        if (!unlit) {
            near(left.factors[10].y,.375f);
            near(left.transforms.at(retro).offset[0],-.125f);
            near(left.transforms.at(retro).rotation,-.0625f);
        }
        near(left.transforms.at(0).offset[0],.125f);
        near(left.factors[0].r,.875f);
        near(right.cutoff,.4f);
        frames[0].secondTick=240;
        frames[0].mix=1;
        cast.sample(frames,120);
        near(left.cutoff,1.8f);
        frames[0]={ids[0],170};
        cast.sample(frames,120);
        near(left.transforms.at(0).offset[0],0);
        near(left.factors[0].r,1);
        near(left.cutoff,0);
        near(left.factors[10].x,0);
        if (!unlit) {
            near(left.factors[10].y,.2f);
            near(left.transforms.at(retro).rotation,0);
        }
        if (!render) return;

        cosmic::RendererOptions options;
        options.validate=true;
        options.rays=mode;
        options.ambient=cosmic::AmbientMode::Off;
        options.antialiasing=cosmic::AntiAliasing::Off;
        options.optics=false;
        options.debug=unlit ? cosmic::DebugView::Base : cosmic::DebugView::Lit;
        options.multisample=false;
        options.gi=cosmic::GlobalIllumination::Environment;
        options.path=cosmic::RenderPath::Visibility;
        const cosmic::View camera{{0,0,4},{0,0,0},.8f};
        std::optional<LinearCapture> reference;
        if (!unlit) {
            Fixture control;
            const auto still=control.root/"Static.glb",file=control.root/"Static.exr";
            write(control.root/"Duo.png",image(duo));
            write(still,materialCurves(kind,true));
            cc::ModelUpload upload;
            upload.build(cc::createProject(still,control.directory,control.options));
            const sc::Session scene(sc::Document::load(control.scene));
            upload.bound.publish(scene);
            const auto model=upload.geometry();
            cosmic::Renderer fixed(cosmic::OffscreenTarget{256,144},model,cosmic::standard::shaders(model),options);
            check(fixed.render(camera,*upload.bound.target,cosmic::pathToUtf8(file).c_str()),
                  "Static material comparison render failed");
            fixed.waitIdle();
            reference.emplace(file,256,144);
        }
        cosmic::Renderer renderer(cosmic::OffscreenTarget{256,144},geometry,cosmic::standard::shaders(geometry),options);
        cast.releaseUpload();
        const auto renderPose=[&] {
            const auto file=fixture.root/"Curves.exr";
            check(renderer.render(camera,world,cosmic::pathToUtf8(file).c_str()),"Material property render failed");
            renderer.waitIdle();
            return LinearCapture(file,256,144);
        };
        const auto capture=[&](uint32_t a,uint32_t b) {
            frames[0]={ids[0],170,a,0,0};
            frames[1]={ids[1],170,b,0,0};
            cast.sample(frames,120);
            return renderPose();
        };
        if (reference) {
            for (unsigned step=0;step<3;++step) {
                const auto frame=capture(step==1 ? 0u : 240u,step==1 ? 0u : 240u);
                float peak=0;
                for (int center:{81,175}) for (int y=52;y<92;++y) for (int x=center-20;x<center+20;++x) {
                    const auto i=size_t(y)*256+x;
                    const auto value=frame.rgb[i];
                    const auto control=reference->rgb[i];
                    const auto error=glm::length(value-control);
                    check(std::isfinite(error) && glm::length(control)>1,
                          "Invalid or unlit static material control");
                    if (step!=1 && error>.012f) {
                        std::cerr<<"Animated material result "<<value.r<<","<<value.g<<","<<value.b
                                 <<" expected "<<control.r<<","<<control.g<<","<<control.b<<"\n";
                        throw std::runtime_error("Animated optics differ from the independently authored frame");
                    }
                    peak=std::max(peak,error);
                }
                check(step!=1 || peak>1,"Animated material remained at its final key");
            }
        } else for (unsigned step=0;step<6;++step) {
            const auto frame=capture((step&1u)*240,(1-(step&1u))*240);
            for (int side=0;side<2;++side) {
                const bool green=(step&1u)!=unsigned(side);
                const auto center=side ? 175 : 81;
                for (int y=52;y<92;++y) for (int x=center-20;x<center+20;++x) {
                    const auto pixel=frame.rgb[size_t(y)*256+x];
                    const auto expectedColor=green ? glm::vec3(0,.8f,0) : glm::vec3(1,0,0);
                    if (glm::length(pixel-expectedColor)>.02f) {
                        std::cerr<<"Material frame "<<step<<" side "<<side<<" rgb "
                                 <<pixel.r<<","<<pixel.g<<","<<pixel.b<<"\n";
                        throw std::runtime_error("Wrong animated material color, UV or coverage");
                    }
                }
            }
        }
        if (unlit) {
            // FBX can apply nonuniform scale after rotation. Exercise the
            // general 2x2 rows in the same live upload as ordinary glTF.
            // At (.25, .5) the shear switches red to green. Transposing
            // those rows or leaking them to the neighbor changes the image.
            frames[0]={ids[0],170,0,0,0};
            frames[1]={ids[1],170,0,0,0};
            cast.sample(frames,120);
            std::vector<cosmic::MaterialPose> samples(poses.begin(),poses.end());
            for (int active:{0,1,-1}) {
                for (int side=0;side<2;++side) {
                    auto& basis=samples[side].transforms[0].basis;
                    if (side==active) basis=glm::vec4(1,1,0,1);
                    else basis.reset();
                }
                check(world.sampleMaterials(samples),"The UV basis update was lost");
                const auto frame=renderPose();
                for (int side=0;side<2;++side) {
                    const auto center=side ? 175 : 81;
                    const auto expectedColor=active==side ? glm::vec3(0,1,0) : glm::vec3(1,0,0);
                    for (int y=52;y<92;++y) for (int x=center-20;x<center+20;++x)
                        check(glm::length(frame.rgb[size_t(y)*256+x]-expectedColor)<.02f,
                              "Full material UV matrix was transposed, lost or shared across actors");
                }
            }
            std::vector<uint32_t> display(256*144);
            for (uint32_t i=0;i<6;++i) {
                frames[0]={ids[0],170,240,0,i%2};
                cast.sample(frames,120);
                auto view=camera;
                view.pick=cosmic::PickRequest{{.31f,.5f},i+1};
                renderer.renderDisplay(view,world,display);
                const auto pick=renderer.pollPick();
                check(pick && pick->id==i+1 && bool(pick->hit)==(i%2==0),
                      "Animated cutoff did not reach GPU picking");
            }
        }
        check(!cosmic::Renderer::validationErrors(),"GPU validation errors during animated material playback");
    };
    const auto run=[&](const cc::Character& actor,bool render) {
        sc::Session scene(doc);
        cc::CharacterScene cast(actor,scene,scripts);
        verify(cast,render);
    };
    run(*asset,gpu);
    if (gpu) return;
    run(*cc::Character::openEditable(fixture.recipe,asset->motionBytes(),1),false);
    const auto conflict=fixture.root/"Conflicting.glb";
    write(conflict,materialCurves(kind,false,.25f));
    reject([&] { (void)cc::createProject(conflict,fixture.root/"Conflicting",fixture.options); });
    if (scatter) for (float end:{-1.f,1.f}) {
        const auto invalid=fixture.root/"InvalidPhase.glb";
        write(invalid,materialCurves(kind,false,.5f,end));
        const auto output=fixture.root/(end<0 ? "Back" : "Forward");
        reject([&] { (void)cc::createProject(invalid,output,fixture.options); });
    }
    const auto packed=fixture.root/"Curves";
    asset->saveNew(packed);
    const auto cooked=cc::Character::openPacked(packed);
    check(cooked->clipDigest(0)==asset->clipDigest(0),"Material curve clip identity changed during cooking");
    run(*cooked,false);
    const auto pack=fixture.root/"Curves.cpack",index=fixture.root/"Curves.cindex";
    cc::StreamPack::saveNew(*library,pack,index);
    auto stream=cc::StreamPack::open(pack,index,64ull<<20);
    const auto motion=cc::CharacterMotion::openIndexed(stream,packed/"Motion.crig",64ull<<20);
    const auto selection=stream.prepare(doc,{});
    sc::Session scene(doc);
    cc::CharacterScene cast(*motion,*selection,2,{});
    cast.publishWithControllers(scene,scripts);
    verify(cast,false);
    std::cout<<"Animated surface controls passed editable, packed and indexed, unlit="<<unlit<<" scatter="<<scatter<<"\n";
}

} // namespace character_test
