#include "ContentFixture.hpp"
#include <Content/LevelAssets.hpp>
#include <Content/Character.hpp>
#include <Content/Images.h>
#include <Content/Snapshot.h>
#include <future>

#include <bit>
#include <cmath>
#include <iostream>
#include <limits>

namespace {
using namespace content_test;

void snapshotStorage() {
    using cosmic::content::detail::Snapshot;
    constexpr size_t MiB=1u<<20;
    auto build=[](size_t size,uint32_t salt) {
        auto storage=std::make_shared<Snapshot>();
        size_t used{};
        storage->capture(size,[&](char* part,size_t count) {
            check(count && count<=MiB && count<=size-used,"Invalid snapshot read request");
            for (size_t i=0;i<count;++i) {
                uint32_t v=uint32_t(used+i)*0x9e3779b9u+salt;
                part[i]=char(v>>24);
            }
            used+=count;
        });
        check(used==size && storage->size()==size && storage->digest()==cc::Digest::compute(*storage),
              "Source snapshot changed content or length");
        const auto* address=reinterpret_cast<const uint8_t*>(storage->data());
        std::weak_ptr<Snapshot> lease=storage;
        cc::EncodedImage image{std::shared_ptr<const uint8_t>(storage,address),size,storage->digest()};
        storage.reset();
        check(!lease.expired() && image.data()==address,"Lost source image lease");
        return image;
    };
    constexpr size_t bytes=21*MiB+45;
    std::array<std::future<cc::EncodedImage>,4> jobs;
    for (uint32_t i=0;i<jobs.size();++i)
        jobs[i]=std::async(std::launch::async,build,i ? bytes : MiB-1,i*0x12345678);
    std::array<cc::EncodedImage,4> pages;
    for (size_t i=0;i<jobs.size();++i) pages[i]=jobs[i].get();
    // Read every byte again after all concurrent writers and handles have
    // been released. This covers the unaligned final chunk of each file.
    for (uint32_t i=0;i<pages.size();++i) {
        const auto& page=pages[i];
        check(page.size()==(i ? bytes : MiB-1),"Changed source length");
        for (size_t at=0;at<page.size();++at) {
            uint32_t v=uint32_t(at)*0x9e3779b9u+i*0x12345678;
            if (page.data()[at]!=(v>>24)) throw std::runtime_error(
                "Mapped source mismatch on page "+std::to_string(i)+" at "+std::to_string(at));
        }
    }
    Snapshot failed;
    reject([&]{
        size_t used{};
        failed.capture(bytes,[&](char* part,size_t count) {
            if (used) throw std::runtime_error("Simulated interrupted source read");
            std::fill_n(part,count,0);
            used+=count;
        });
    });
    check(!failed.size() && !failed.data(),"Interrupted source escaped publication");
    for (const auto length : {MiB-1,bytes}) {
        std::stop_source cancelled;
        size_t used{};
        reject([&]{
            failed.capture(length,[&](char* part,size_t count) {
                std::fill_n(part,count,0);
                used+=count;
                if (used==length) cancelled.request_stop();
            },cancelled.get_token());
        });
        check(used==length && !failed.size() && !failed.data() && !failed.mapped() &&
              failed.digest()==cc::Digest{},"A cancellation on the final read retained a partial snapshot");
        bool allocationFailed{};
        try {
            failed.capture(length,[](char*,size_t) { throw std::bad_alloc(); });
        } catch (const std::bad_alloc&) {
            allocationFailed=true;
        }
        check(allocationFailed && !failed.size() && !failed.data() && !failed.mapped() &&
              failed.digest()==cc::Digest{},"An allocation failure retained a partial snapshot");
    }
    failed.capture(4,[](char* part,size_t count) { std::fill_n(part,count,'x'); });
    check(failed.digest()==cc::Digest::compute("xxxx") && std::string_view(failed)=="xxxx",
          "A rejected capture changed the next input");
}

void unlitMaterials() {
    for (bool required : {false,true}) {
        Fixture f;
        const auto tag=R"("extensions":{"KHR_materials_unlit":{}},)";
        auto doc=change(model(),R"("asset":)",required ?
            R"("extensionsRequired":["KHR_materials_unlit"],"extensionsUsed":["KHR_materials_unlit"],"asset":)" :
            R"("extensionsUsed":["KHR_materials_unlit"],"asset":)");
        doc=change(doc,R"("name":"Tile",)",std::string(R"("name":"Tile",)")+tag);
        doc=change(doc,R"("name":"Gold",)",std::string(R"("name":"Gold","alphaMode":"BLEND","doubleSided":true,)")+tag);
        doc=change(doc,R"("baseColorFactor":[0.85,0.62,0.07,1])",
            R"("baseColorFactor":[1,0.5,1,0.75],"baseColorTexture":{"index":0})");
        // The fallback references unused UV sets and glowing maps. Only
        // the base texture should contribute to unlit color and coverage.
        doc=change(doc,R"("normalTexture":{"index":2})",R"("normalTexture":{"index":2,"texCoord":1},
            "occlusionTexture":{"index":2,"texCoord":2},"emissiveFactor":[1,0,0],
            "emissiveTexture":{"index":1,"texCoord":3})");
        doc=change(doc,R"("textures":[{"source":0})",
            R"("samplers":[{"magFilter":9728,"wrapS":33071}],"textures":[{"source":0,"sampler":0})");
        write(f.original,doc);
        const auto library=f.create();
        check(!library->approximate() && library->stats().imagesDecoded==1,
              "Unlit import requested an approximation or used a fallback map");
        const auto verify=[](const auto& data) {
            const auto& mask=*data.materials()[0].data;
            const auto& blend=*data.materials()[1].data;
            check(mask.profile.model==cc::SurfaceModel::UnlitFront && blend.profile.model==cc::SurfaceModel::Unlit,
                  "Default front winding and explicit double-sided coverage were confused");
            for (const auto* pixels:{&mask,&blend})
                check(pixels->profile.unlit() && pixels->lighting.empty() &&
                      pixels->emission==glm::vec3(0) && pixels->profile.radiance(pixels->color)==glm::vec3(0) &&
                      pixels->sampling.color.nearestMag() &&
                      pixels->sampling.color.s()==cosmic::TextureSampler::Edge::Clamp &&
                      pixels->color[0]==100 && std::abs(int(pixels->color[1])-131)<=1 &&
                      pixels->color[2]==200 && pixels->color[3]==96,
                      "Unlit texture, linear tint, alpha, sampler or light isolation changed");
            check(mask.cutoff==.2f && !mask.blend && !mask.decal && blend.blend && !blend.decal &&
                  blend.cutoff==0,"Unlit mask and blend coverage were confused");
        };
        verify(*library);
        const auto index=f.root/"Game.cindex";
        cc::StreamPack::saveNew(*library,f.pack,index);
        verify(*cc::Library::open(f.pack));
        auto stream=cc::StreamPack::open(f.pack,index,library->stats().payloadBytes);
        verify(*stream.prepare(cosmic::scene::Document::load(f.scene)));
        const auto source=f.source/"Panel.gltf";
        write(source,change(doc,R"("doubleSided":true)",R"("doubleSided":false)"));
        const auto flipped=cc::Library::open(f.recipe,library);
        check(flipped->material(2)->data->profile.model==cc::SurfaceModel::UnlitFront &&
              flipped->material(2)->data!=library->material(2)->data,"Reimport reused a changed face mode");
        if (required) {
            write(source,change(model(),R"("asset":)",R"("extensionsRequired":["KHR_materials_unlit"],"asset":)"));
            reject([&]{ cc::Library::open(f.recipe,library); });
        }
        write(source,change(doc,R"("KHR_materials_unlit":{})",R"("KHR_materials_unlit":true)"));
        reject([&]{ cc::Library::open(f.recipe,library); });
        write(source,change(doc,R"("KHR_materials_unlit":{})",
            R"("KHR_materials_unlit":{},"KHR_materials_pbrSpecularGlossiness":{})"));
        reject([&]{ cc::Library::open(f.recipe,library); });
        write(source,model());
        const auto reloaded=cc::Library::open(f.recipe,library);
        check(reloaded->material(1)->data->profile.model==cc::SurfaceModel::Solid &&
              reloaded->material(1)->data!=library->material(1)->data,"Unlit profile survived a source edit");
    }

    Fixture f;
    const auto solid=f.create();
    const auto recipe=read(f.recipe);
    write(f.recipe,change(recipe,R"("select": "Gold")",R"("select": "Gold", "surface":{"model":"unlit"})"));
    const auto revised=cc::Library::open(f.recipe,solid);
    check(revised->material(2)->data->profile.model==cc::SurfaceModel::Unlit &&
          revised->material(2)->data->color==solid->material(2)->data->color &&
          revised->material(2)->origin.inputs!=solid->material(2)->origin.inputs &&
          revised->material(1)->data==solid->material(1)->data,
          "A profile-only edit lost color or reused a lit stream");
    std::cout << "Required and optional unlit materials, fallback isolation, masks, blends and packs passed\n";
}

void imageBasedLighting() {
    namespace sc=cosmic::scene;
    using sc::Document;
    Fixture f;
    auto doc=change(model(),R"("scenes":[{"nodes":[0]}])",R"(
 "extensionsRequired":["EXT_lights_image_based"],
 "extensionsUsed":["EXT_lights_image_based"],
 "extensions":{"EXT_lights_image_based":{"lights":[{
    "intensity":2,"rotation":[0,0.70710678,0,0.70710678],
    "irradianceCoefficients":[[1,2,3],[4,5,6],[7,8,9],[10,11,12],[13,14,15],
                              [16,17,18],[19,20,21],[22,23,24],[25,26,27]],
    "specularImageSize":1,"specularImages":[[0,1,2,3,3,0]]
 }]}},
 "scenes":[{"nodes":[0],"extensions":{"EXT_lights_image_based":{"light":0}}},{"nodes":[0]}])");
    doc=change(doc,R"(}],
 "buffers")",R"(},{"uri":"Sky.png"}],
 "buffers")");
    // An RGB PNG with a tRNS color key has no authored alpha divisor.
    constexpr std::array<uint8_t,87> keyed{
        137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,1,0,0,0,1,8,2,0,0,0,
        144,119,83,222,0,0,0,6,116,82,78,83,0,200,0,70,0,100,137,11,240,184,0,0,0,12,73,68,65,
        84,120,156,99,56,225,150,2,0,3,76,1,115,33,70,162,80,0,0,0,0,73,69,78,68,174,66,96,130};
    write(f.root/"Sky.png",image(keyed));
    write(f.original,doc);
    const auto source=f.create();
    const auto scene=Document::load(f.scene);
    check(scene.environment && scene.environment->skyModel==sc::SkyModel::ImageBased &&
          scene.environment->skyLux==1 && scene.environment->sunLux==0 &&
          scene.environment->panorama && source->imageLights().size()==1 &&
          read(f.source/"Sky.png")==image(keyed),"Missing environment scene, source or defaults");
    const auto key=source->imageLights().front().digest;
    const auto verify=[&](const auto& assets){
        check(assets.imageLights().size()==1,"Missing or duplicate image light");
        const auto& light=assets.imageLights().front();
        const auto& h=light.header;
        check(light.id==scene.environment->panorama && light.digest==key && light.identity()==key &&
              h.faceSize==1 && h.mipCount==1 && h.intensity==2 &&
              std::abs(h.rotation.y-.70710678f)<1e-6f && h.rotation.w==h.rotation.y &&
              std::abs(h.diffuse[0].y-.17958712f)<1e-5f &&
              std::abs(h.diffuse[1].x-1.5552701f)<1e-5f &&
              std::abs(h.diffuse[2].x-.62210805f)<1e-5f &&
              std::abs(h.diffuse[3].x-1.08868909f)<1e-5f,
              "Image lighting orientation, intensity or SH changed");
        std::vector<uint32_t> rgba;
        light.decode(rgba);
        const auto sample=[&](size_t i) { return std::bit_cast<float>(rgba[i]); };
        const auto linear=[](double byte){return std::pow((byte/255+.055)/1.055,2.4);};
        check(rgba.size()==24 && std::abs(sample(0)-linear(100)*255/128)<1e-6 &&
              std::abs(sample(2)-linear(200)*255/128)<1e-6 && sample(3)==1 &&
              sample(0)==sample(20) && sample(12)==sample(16) && std::abs(sample(12)-linear(200))<1e-6,
              "RGBD samples were clipped, misordered or incorrectly scaled");
    };
    verify(*source);
    verify(*cc::Library::open(f.recipe));
    const auto index=f.root/"Game.cindex";
    const std::array levels{f.scene};
    cc::StreamPack::saveGame(*source,f.pack,index,levels);
    verify(*cc::Library::open(f.pack));
    const auto bytes=source->stats().payloadBytes;
    auto stream=cc::StreamPack::open(f.pack,index,bytes);
    auto active=stream.prepare(scene);
    verify(*active);
    const auto cost=active->usage().residentBytes;
    cc::StreamBudget budget(source);
    budget.add(scene);
    check(cost==bytes && stream.activeBytes()==bytes && budget.plan().entry.payload==cost &&
          stream.preloadedUsage(scene).residentBytes==cost,
          "The packed, streamed and planned image light charges differ");
    auto unlit=scene;
    unlit.environment.reset();
    auto without=stream.prepare(unlit,active);
    check(without->imageLights().empty() && without->usage().residentBytes<cost &&
          without->usage().addedBytes()==0,"Dropping a sky retained or reloaded stored faces");
    // A live previous level still owns its pages under an exact budget.
    reject([&]{(void)stream.prepare(scene,without);});
    active.reset();
    check(stream.activeBytes()==without->usage().residentBytes,"Unused image light pages stayed charged");
    auto reselect=stream.prepare(scene,without);
    verify(*reselect);
    check(reselect->usage().addedBytes()==cost-without->usage().residentBytes,
          "Reactivating a sky duplicated unrelated pages");
    auto unknown=scene;
    ++unknown.environment->panorama;
    reject([&]{(void)stream.prepare(unknown);});
    reject([&]{(void)cc::StreamPack::open(f.pack,index,bytes-1).prepare(scene);});
    // All three integer fields can be encoded as whole-valued decimals or exponents.
    auto numeric=change(doc,R"("light":0)",R"("light":0.0)");
    numeric=change(numeric,R"("specularImageSize":1)",R"("specularImageSize":10e-1)");
    numeric=change(numeric,"[0,1,2,3,3,0]","[0,1.0,2e0,3,3,0]");
    write(f.source/"Panel.gltf",numeric);
    verify(*cc::Library::open(f.recipe));
    for (const auto& invalid : {
        change(doc,"[0,1,2,3,3,0]","[0,1.25,2,3,3,0]"),
        change(doc,"[0,1,2,3,3,0]","[0,1,2,3,3]"),
        change(doc,"[0,1,2,3,3,0]","[0,1,2,3,3,4]"),
        change(doc,R"("specularImageSize":1)",R"("specularImageSize":2)"),
        change(doc,"[0,0.70710678,0,0.70710678]","[0,0,0,0]")}) {
        write(f.source/"Panel.gltf",invalid);
        reject([&]{(void)cc::Library::open(f.recipe);});
    }
}

void imageLightWithoutGeometry() {
    namespace sc=cosmic::scene;
    Fixture f;
    write(f.root/"Sky.png",image(red));
    write(f.original,R"({
 "asset":{"version":"2.0"},
 "extensionsRequired":["EXT_lights_image_based"],
 "extensionsUsed":["EXT_lights_image_based"],
 "images":[{"uri":"Sky.png"}],
 "extensions":{"EXT_lights_image_based":{"lights":[{
    "intensity":2,
    "irradianceCoefficients":[[1,2,3],[4,5,6],[7,8,9],[10,11,12],[13,14,15],
                              [16,17,18],[19,20,21],[22,23,24],[25,26,27]],
    "specularImageSize":1,"specularImages":[[0,0,0,0,0,0]]
 }]}},
 "scenes":[{"extensions":{"EXT_lights_image_based":{"light":0}}}],
 "scene":0
})");
    const auto source=f.create();
    const auto scene=sc::Document::load(f.scene);
    check(scene.environment && scene.environment->skyModel==sc::SkyModel::ImageBased &&
          scene.environment->panorama && scene.objects.size()==1 && scene.objects.front().camera &&
          scene.compile()->matrices()[0]==glm::mat4(1) &&
          source->catalog().entries().empty() && source->meshes().empty() &&
          source->materials().empty() && source->imageLights().size()==1,
          "Image-only scene lost its environment or fabricated unrelated objects and assets");
    const auto& original=source->imageLights().front();
    const auto verify=[&](const auto& assets){
        check(assets.imageLights().size()==1,"Missing or duplicate image-only light");
        const auto& light=assets.imageLights().front();
        std::vector<uint32_t> rgba;
        light.decode(rgba);
        check(light.id==scene.environment->panorama && light.digest==original.digest &&
              light.identity()==original.digest && light.header.intensity==2 &&
              rgba.size()==24 && rgba[0]==rgba[20] && rgba[0]!=rgba[1],
              "Image-only source, pack or stream lost or changed its stored faces");
    };
    verify(*source);
    verify(*cc::Library::open(f.recipe));
    const auto cache=f.root/"Cache";
    const auto written=source->saveCacheNew(f.recipe,cache);
    check(written>0,"Empty cache output");
    cc::Loader loader(1);
    const auto hit=loader.openCached(f.recipe,cache);
    verify(*hit);
    check(hit->stats().cache.state==cc::CacheState::Hit && hit->stats().cache.acceptedBytes==written,
          "Cache missed the exact imported environment");
    const auto index=f.root/"Game.cindex";
    const std::array levels{f.scene};
    cc::StreamPack::saveGame(*source,f.pack,index,levels);
    verify(*cc::Library::open(f.pack));
    const auto bytes=source->stats().payloadBytes;
    auto stream=cc::StreamPack::open(f.pack,index,bytes);
    auto active=stream.prepare(scene);
    verify(*active);
    cc::StreamBudget budget(source);
    budget.add(scene);
    check(bytes && active->usage().residentBytes==bytes && stream.activeBytes()==bytes &&
          budget.plan().entry.payload==bytes && stream.preloadedUsage(scene).residentBytes==bytes,
          "Image-only stream budget mismatch");
    auto blank=scene;
    blank.environment.reset();
    auto without=stream.prepare(blank,active);
    active.reset();
    check(without->imageLights().empty() && !without->usage().residentBytes && !stream.activeBytes(),
          "Removing an image-only environment left resident pages");
    verify(*stream.prepare(scene,without));
    reject([&]{(void)cc::StreamPack::open(f.pack,index,bytes-1).prepare(scene);});
    std::cout << "Image-only source, editable, packed and indexed scene with no catalog entries passed\n";
}

void projectedLightAndSky() {
    namespace sc=cosmic::scene;
    Fixture f;
    write(f.root/"Sky.png",image(red));
    write(f.root/"Filter.png",image(blue));
    write(f.original,R"({
 "asset":{"version":"2.0"},
 "extensionsRequired":["EXT_lights_image_based","KHR_lights_punctual","COSMIC_light"],
 "extensionsUsed":["EXT_lights_image_based","KHR_lights_punctual","COSMIC_light"],
 "images":[{"uri":"Sky.png"},{"uri":"Filter.png"}],
 "textures":[{"source":1,"sampler":0}],
 "samplers":[{"wrapS":33071,"wrapT":33071}],
 "materials":[{"alphaMode":"BLEND","pbrMetallicRoughness":{"metallicFactor":0,"baseColorTexture":{"index":0}}}],
 "extensions":{"EXT_lights_image_based":{"lights":[{
    "intensity":2,
    "irradianceCoefficients":[[1,2,3],[4,5,6],[7,8,9],[10,11,12],[13,14,15],
                              [16,17,18],[19,20,21],[22,23,24],[25,26,27]],
    "specularImageSize":1,"specularImages":[[0,0,0,0,0,0]]
 }]},"KHR_lights_punctual":{"lights":[{"type":"spot","intensity":40,"spot":{"outerConeAngle":0.5}}]}},
 "nodes":[{"extensions":{"KHR_lights_punctual":{"light":0},"COSMIC_light":{"projectionMaterial":0,"emission":{}}}}],
 "scenes":[{"nodes":[0],"extensions":{"EXT_lights_image_based":{"light":0}}}],
 "scene":0
})");
    const auto source=f.create();
    const auto scene=sc::Document::load(f.scene);
    check(scene.environment && scene.environment->skyModel==sc::SkyModel::ImageBased &&
          scene.environment->panorama && scene.objects.size()==2 && scene.objects.front().light && scene.objects.back().camera &&
          source->catalog().entries().size()==1 && source->meshes().empty() &&
          source->materials().size()==1 && source->imageLights().size()==1 &&
          source->materials().front().id==scene.objects.front().light->projectionMaterial,
          "Projector or sky lost its material or environment binding");
    const auto verify=[&](const auto& assets){
        check(assets.imageLights().size()==1 && assets.materials().size()==1 &&
              assets.materials().front().id==scene.objects.front().light->projectionMaterial &&
              assets.imageLights().front().id==scene.environment->panorama &&
              assets.imageLights().front().identity()==source->imageLights().front().digest,
              "Mixed sky and projector light-only pack changed source assets");
    };
    verify(*source);
    verify(*cc::Library::open(f.recipe));
    const auto cache=f.root/"Cache";
    const auto written=source->saveCacheNew(f.recipe,cache);
    check(written>0,"Empty cache output");
    cc::Loader loader(1);
    const auto hit=loader.openCached(f.recipe,cache);
    verify(*hit);
    check(hit->stats().cache.state==cc::CacheState::Hit && hit->stats().cache.acceptedBytes==written,
          "Cache missed the exact imported environment");
    const auto index=f.root/"Game.cindex";
    const std::array levels{f.scene};
    cc::StreamPack::saveGame(*source,f.pack,index,levels);
    verify(*cc::Library::open(f.pack));
    const auto bytes=source->stats().payloadBytes;
    auto stream=cc::StreamPack::open(f.pack,index,bytes);
    auto active=stream.prepare(scene);
    verify(*active);
    auto sky=scene;
    sky.objects.clear();
    auto skyOnly=stream.prepare(sky,active);
    check(skyOnly->imageLights().size()==1 && skyOnly->materials().empty(),
          "Removing a projected light discarded the sky or retained its filter");
    auto lamp=scene;
    lamp.environment.reset();
    auto lampOnly=stream.prepare(lamp,active);
    check(lampOnly->imageLights().empty() && lampOnly->materials().size()==1 &&
          lampOnly->usage().residentBytes+skyOnly->usage().residentBytes==bytes &&
          !skyOnly->usage().addedBytes() && !lampOnly->usage().addedBytes(),
          "Projector and sky stream charges leaked, overlapped or scaled with unrelated geometry");
    std::cout << "Mixed projected spot and image-only environment with no meshes passed\n";
}

void surfaceLighting() {
    Fixture f;
    auto doc=change(model(),R"("asset":)",R"("extensionsRequired":["KHR_materials_emissive_strength"],"asset":)");
    doc=change(doc,R"("name":"Gold",)",R"("name":"Gold",
        "extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":4}},
        "emissiveFactor":[0.5,0.25,0.125],"emissiveTexture":{"index":0},
        "occlusionTexture":{"index":0,"strength":0.5},)");
    doc=change(doc,R"("textures":[{"source":0})",R"(
        "samplers":[{"magFilter":9728,"minFilter":9984,"wrapS":33071,"wrapT":33648}],
        "textures":[{"source":0,"sampler":0})");
    write(f.original,doc);
    auto first=f.create();
    const auto& gold=*first->material(2)->data;
    using Edge=cosmic::TextureSampler::Edge;
    using Min=cosmic::TextureSampler::Min;
    const cosmic::TextureSampler sampler{Edge::Clamp,Edge::Mirror,true,Min::NearestMipNearest};
    check(gold.emission==glm::vec3(2.f,1.f,.5f) && gold.sampling.emission==sampler &&
          gold.sampling.occlusion==sampler && gold.sampling.color.bits==0 &&
          first->material(1)->data->sampling.color==sampler,"Independent emission or sampler metadata was lost");
    check(gold.lighting.size()==16*16*4 && gold.lighting[0]==100 && gold.lighting[1]==180 &&
          gold.lighting[2]==200 && std::abs(int(gold.lighting[3])-178)<=1 && gold.color[0]>230 &&
          gold.surface[2]==115 && gold.surface[3]==255,"Emission overwrote reflected light or packed AO incorrectly");
    check(!first->approximate() && first->warnings().size()==1 &&
          first->material(1)->data->lighting.empty(),"Missing emission disclosure or unexpected extra texture");
    const auto index=f.root/"Game.cindex";
    cc::StreamPack::saveNew(*first,f.pack,index);
    auto frozen=cc::Library::open(f.pack);
    auto stream=cc::StreamPack::open(f.pack,index,first->stats().payloadBytes);
    auto selected=stream.prepare(cosmic::scene::Document::load(f.scene));
    for (const auto& layer:{frozen->material(2)->data,selected->materials()[1].data}) {
        check(layer->emission==gold.emission && layer->sampling==gold.sampling &&
              layer->lighting==gold.lighting && layer->color==gold.color,"Packed emission or sampler mismatch");
    }
    check(stream.activeBytes()==first->stats().payloadBytes,"Indexed lighting payload accounting differs");
    const auto path=f.source/"Panel.gltf";
    write(path,change(doc,R"("emissiveStrength":4)",R"("emissiveStrength":2)"));
    const auto edited=cc::Library::open(f.recipe,first);
    check(edited->material(2)->data->emission.x==1 && edited->material(1)->data==first->material(1)->data,
          "Emission-only reload retained stale strength or recooked unrelated layers");
    auto inactive=change(doc,R"("emissiveStrength":4)",R"("emissiveStrength":0)");
    inactive=change(inactive,R"("strength":0.5)",R"("strength":0)");
    write(path,inactive);
    const auto disabled=cc::Library::open(f.recipe,edited);
    const auto& dark=*disabled->material(2)->data;
    check(dark.emission==glm::vec3(0) && dark.native.factors.visibility==0 &&
          dark.sampling==gold.sampling && dark.lighting.size()==gold.lighting.size() && dark.lighting[3]==255 &&
          image(dark.native.maps[size_t(cosmic::MaterialMap::Emission)].encoded)==image(blue) &&
          image(dark.native.maps[size_t(cosmic::MaterialMap::Occlusion)].encoded)==image(blue),
          "Zero strength lost a source map or changed unoccluded brightness");
    const auto darkPack=f.root/"Inactive.cpack";
    disabled->saveNew(darkPack);
    const auto stored=cc::Library::open(darkPack);
    check(stored->material(2)->data->native==dark.native,"Packing dropped an inactive lighting input");
    write(path,doc);
    const auto enabled=cc::Library::open(f.recipe,disabled);
    check(enabled->material(2)->data->lighting==gold.lighting && enabled->material(2)->data->native==gold.native &&
          enabled->material(2)->data->emission==gold.emission,"Re-enabling a lighting map changed its appearance");
    for (auto invalid : {change(doc,"9984","9988"),change(doc,"33071","33072"),
             change(doc,R"("emissiveStrength":4)",R"("emissiveStrength":-1)"),
             change(doc,R"("strength":0.5)",R"("strength":1.1)")}) {
        write(path,invalid);
        reject([&]{ cc::Library::open(f.recipe,edited); });
    }
}

void texturePrograms() {
    // A red/green, blue/yellow 2x2 image sampled through a shared UV
    // stream. Swapping the axes and offsetting both requires repeat in
    // one direction and mirror in the other, followed by a central mix.
    constexpr uint8_t corners[]{
        137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,2,8,6,0,0,0,
        114,182,13,36,0,0,0,20,73,68,65,84,120,156,99,248,207,192,240,31,12,129,52,16,
        48,252,7,0,71,202,8,248,139,78,67,133,0,0,0,0,73,69,78,68,174,66,96,130};
    using Edge=cosmic::TextureSampler::Edge;
    using Min=cosmic::TextureSampler::Min;
    const cosmic::TextureSampler nearest{Edge::Repeat,Edge::Mirror,true,Min::Nearest};
    std::array<uint16_t,16> samples{};
    cc::detail::decodeTexture16(corners,samples,2,2,false,true,*std::pmr::new_delete_resource(),{},nearest,
        std::array{0.f,1.f,-.5f,1.f,0.f,1.f});
    check(samples==std::array<uint16_t,16>{65535,65535,0,65535,0,65535,0,65535,0,0,65535,65535,65535,0,0,65535},
          "A transformed point sample lost its coordinate or edge mode");
    cc::detail::decodeTexture16(corners,samples,2,2,false,true,*std::pmr::new_delete_resource(),{},{},
        std::array{0.f,0.f,.5f,0.f,0.f,.5f});
    for (size_t i=0;i<samples.size();i+=4)
        check(samples[i]==32768 && samples[i+1]==32768 && samples[i+2]==16384 && samples[i+3]==65535,
              "A singular affine lost its bilinear footprint");
    // Independent mid-alpha backdrop and foreground values. Compare
    // unassociated linear source-over, before applying the glTF factors.
    constexpr int backdrop[]{100,180,200},foreground[]{212,70,100};
    const auto linear=[](int n) { return std::pow((n/255.+.055)/1.055,2.4); };
    const auto display=[](double n) { return std::lround(255*(1.055*std::pow(n,1./2.4)-.055)); };
    for (const int mode:{3,5,13,23}) {
        Fixture f;
        write(f.root/"Over.png",image(red));
        auto doc=change(model(),R"("asset":)",R"("extensionsRequired":["COSMIC_material_maps"],
            "extensionsUsed":["COSMIC_material_maps","KHR_texture_transform"],"asset":)");
        doc=change(doc,R"("textures":[)",R"("samplers":[{"magFilter":9728,"wrapS":33071}],
            "textures":[)");
        doc=change(doc,R"({"source":2}])",R"({"source":2},{"source":3,"sampler":0}])");
        doc.insert(doc.find("],",doc.find(R"("images":[)")),R"(,{"uri":"Over.png"})");
        const auto operations=std::string(R"([{"primary":true},{"index":3,)")+
            (mode>=13 ? R"("affine":[1,-0.5,0.125,0.25,-1,1],)" : "")+R"(
            "extensions":{"KHR_texture_transform":{"offset":[0.125,-0.5],"scale":[2,0.5]}}},
            {"blend":)"+std::to_string(mode)+R"(,"opacity":0.75}])";
        doc=change(doc,R"("name":"Tile",)",R"("name":"Tile",
            "extensions":{"COSMIC_material_maps":{"expressions":{"baseColorTexture":)"+operations+"}}},");
        const bool shared=mode==5 || mode==23;
        if (shared) doc=change(doc,R"("roughnessFactor":0.45)",R"("roughnessFactor":0.45,"baseColorTexture":{"index":3})");
        write(f.original,doc);
        const auto library=f.create();
        const auto& original=*library->material(1)->data;
        const auto& native=original.native;
        check(native.maps.size()==cosmic::materialMapCount+1 && native.expressions.images()==1 &&
              image(native.maps[0].encoded)==image(blue) && image(native.maps[cosmic::materialMapCount].encoded)==image(red),
              "A layer operation overwrote an original image");
        const auto& steps=native.expressions.steps;
        check(steps.size()==3 && steps[0].op==cosmic::TextureStep::primary &&
              steps[1].op==cosmic::TextureStep::sample && steps[1].sampler.coordinate()==1 &&
              steps[1].affine==(mode>=13 ? std::array{1.f,-.5f,.125f,.25f,-1.f,1.f} : cosmic::TextureStep::identity) &&
              steps[1].sampler.s()==cosmic::TextureSampler::Edge::Clamp && steps[1].sampler.nearestMag() &&
              steps[2].op==uint32_t(mode) && steps[2].opacity==.75f,"Lost independent layer operands");
        for (int c=0;c<3;++c) {
            const auto a=linear(backdrop[c]),b=linear(foreground[c]);
            const auto mix=mode==3 ? a*b : mode==5 ? b : mode==13 ? 1-(1-a)*(1-b) : std::abs(a-b);
            const auto coverage=128./255,under=coverage*.25;
            const auto result=(.75*(b+(mix-b)*coverage)+a*under)/(.75+under);
            check(std::abs(long(original.color[c])-display(result*(c==1 ? .5 : 1)))<=1,
                  "Incorrect linear FBX blend or material multiplier");
        }
        check(original.color[3]==167,"Incorrect layered alpha coverage");
        const auto index=f.root/"Game.cindex";
        cc::StreamPack::saveNew(*library,f.pack,index);
        check(uint8_t(read(f.pack).at(7))==(shared ? 21 : 20),"Unexpected material expression pack layout");
        const auto cooked=cc::Library::open(f.pack);
        auto stream=cc::StreamPack::open(f.pack,index,library->stats().payloadBytes);
        const auto resident=stream.prepare(cosmic::scene::Document::load(f.scene));
        for (const auto& layer:{cooked->material(1)->data,resident->materials()[0].data})
            check(layer->native==native && layer->color==original.color,"Texture program changed during pack reload");
        check(stream.activeBytes()==library->stats().payloadBytes,"Expression source accounting differs");
        write(f.source/"Over.png",image(blue));
        const auto changed=cc::Library::open(f.recipe,library);
        check(changed->material(1)->data->color!=original.color &&
              changed->material(1)->data->native.maps[0]==native.maps[0],"Secondary image change was ignored");
        if (mode==3) {
            for (const auto* invalid:{R"([{"primary":true}])",R"([{"primary":true},{"blend":5}])",
                R"([{"index":3},{"index":3},{"blend":5}])",R"([{"primary":true},{"primary":true},{"blend":5}])",
                R"([{"primary":true},{"index":3},{"blend":32}])",R"([{"primary":true},{"index":3},{"blend":5,"opacity":-1}])",
                R"([{"primary":true},{"index":3,"affine":[1,2,3]},{"blend":5}])",
                R"([{"primary":true,"affine":[1,0,0,0,1,1]},{"index":3},{"blend":5}])",
                R"([{"primary":true},{"blend":5,"isolated":true,"reverse":true}])"}) {
                write(f.source/"Panel.gltf",change(doc,operations,invalid));
                reject([&] {cc::Library::open(f.recipe);});
            }
        }
    }
    // A PBR fallback can include inactive optical operands. Preserve the
    // unlit color stack while leaving unused images and UV sets unopened.
    {
        Fixture f;
        auto doc=change(model(),R"("asset":)",R"("extensionsRequired":["COSMIC_material_maps","KHR_materials_unlit"],
            "extensionsUsed":["COSMIC_material_maps","KHR_materials_unlit"],"asset":)");
        doc=change(doc,R"("name":"Tile",)",R"("name":"Tile","extensions":{
            "KHR_materials_unlit":{},"COSMIC_material_maps":{"refraction":{"mode":1},
            "expressions":{"baseColorTexture":[{"primary":true},{"index":0},{"blend":5}],
            "iorTexture":[{"index":3,"texCoord":23}],"transmissionFilterTexture":[{"index":3,"texCoord":31}]}}},)");
        doc=change(doc,R"({"source":2}])",R"({"source":2},{"source":3}])");
        doc.insert(doc.find("],",doc.find(R"("images":[)")),R"(,{"uri":"Dormant.png"})");
        write(f.original,doc);
        const auto unlit=f.create();
        const auto& active=unlit->material(1)->data->native.expressions;
        check(!fs::exists(f.source/"Dormant.png") && active.steps.size()==3 &&
              active.has(uint32_t(cosmic::MaterialMap::Color)) && !active.extended(),
              "Unlit selection lost its color stack or loaded an unused optical operand");
        write(f.source/"Panel.gltf",change(doc,R"("mode":1)",R"("mode":99)"));
        reject([&] {cc::Library::open(f.recipe);});
    }
    // A named finish reads more source UV sets than the local sampler
    // table holds. Its declaration deliberately omits set 1 until the
    // last leaf, so every extra local index differs from its final mesh
    // address. One high leaf also composes an independent shear with SRT.
    {
        Fixture f;
        auto doc=change(model(),R"("scene":0,)",R"("scene":0,
            "extensionsUsed":["KHR_materials_variants","KHR_texture_transform","COSMIC_material_maps"],
            "extensionsRequired":["KHR_materials_variants","COSMIC_material_maps"],
            "extensions":{"KHR_materials_variants":{"variants":[{"name":"Alternate"}]}},)");
        std::string attributes=R"("POSITION":0,"TEXCOORD_0":1)";
        std::string program=R"({"primary":true})";
        for (int local=1;local<=32;++local) {
            attributes+=R"(,"TEXCOORD_)"+std::to_string(local)+R"(":1)";
            const int set=local==32 ? 1 : local+1;
            program+=R"(,{"index":1,"texCoord":)"+std::to_string(set);
            if (uint32_t(set)==cosmic::maxTextureCoordinates+1) program+=R"(,"affine":[1,0.5,0.125,-0.25,1,0.125],
                "extensions":{"KHR_texture_transform":{"offset":[0.125,0.25],"scale":[2,3]}})";
            program+=R"(},{"blend":5,"opacity":0.25})";
        }
        doc=change(doc,firstPart,R"({"attributes":{)"+attributes+R"(},"indices":2,"material":0,
            "extensions":{"KHR_materials_variants":{"mappings":[{"material":2,"variants":[0]}]}}})");
        doc=change(doc,R"("roughnessFactor":0.45}})",R"("roughnessFactor":0.45}},
            {"name":"Stack","pbrMetallicRoughness":{"baseColorTexture":{"index":0}},
             "extensions":{"COSMIC_material_maps":{"expressions":{"baseColorTexture":[)"+program+"]}}}}");
        write(f.original,doc);
        const auto library=f.create();
        const auto verify=[](const cc::Library& source) {
            const auto& mesh=*source.mesh(1)->data;
            const auto& native=source.material(3)->data->native;
            const auto& steps=native.expressions.steps;
            constexpr auto first=cosmic::maxTextureCoordinates;
            check(mesh.uvStride()==31 && mesh.additionalUV.at(first-1)==glm::vec2(0,1) &&
                  steps.size()==65 && native.maps.size()==cosmic::materialMapCount+32 &&
                  native.factors.transforms.size()==first &&
                  !steps[2*first-3].direct() && steps[2*first-3].sampler.coordinate()==first-1 &&
                  native.factors.transforms.back().source==first &&
                  steps[2*first-1].direct() && steps[2*first-1].vertexStream()==first+1 &&
                  steps[2*first-1].affine==std::array{2.f,1.5f,.375f,-.5f,3.f,.34375f} &&
                  steps[63].direct() && steps[63].vertexStream()==1 &&
                  steps[63].affine==cosmic::TextureStep::identity,
                  "A variant changed a direct UV address or the order of its affine composition");
        };
        verify(*library);
        const auto index=f.root/"Game.cindex";
        cc::StreamPack::saveNew(*library,f.pack,index);
        verify(*cc::Library::open(f.pack));
    }
    // Constant transmission filters need no synthetic images. Mapped
    // inputs retain separate selectors even when images are shared.
    for (bool mapped:{false,true}) {
        Fixture f;
        auto doc=change(model(),R"("asset":)",R"("extensionsRequired":["COSMIC_material_maps"],
            "extensionsUsed":["COSMIC_material_maps","KHR_materials_transmission","KHR_materials_ior"],"asset":)");
        const auto controls=std::string(R"("mode":3,"filter":[0.375,0.5,0.625])")+
            (mapped ? R"(,"filterChannel":"a","filterGain":-0.5,"filterBias":1,"iorChannel":"l","iorGain":2)" : "");
        const auto inputs=mapped ? R"(,"expressions":{"iorTexture":[{"index":1}],
            "transmissionFilterTexture":[{"index":0}]})" : "";
        doc=change(doc,R"("name":"Tile",)",R"("name":"Tile","extensions":{
            "KHR_materials_transmission":{"transmissionFactor":0.875},
            "KHR_materials_ior":{"ior":1.625},"COSMIC_material_maps":{"refraction":{)"+
            controls+"}"+inputs+"}},");
        write(f.original,doc);
        const auto original=f.create();
        const auto& native=original->material(1)->data->native;
        const auto& program=native.expressions;
        const auto& r=program.refraction;
        check(!program.empty() && program.extended() && program.images()==(mapped ? 2 : 0) &&
              r.mode==cosmic::RefractionInputs::fresnelLoss && r.filter==std::array{.375f,.5f,.625f} &&
              native.factors.film.ior==1.625f && native.factors.film.transmission==.875f,
              "Independent optical factors disappeared");
        if (mapped)
            check(program.has(cosmic::TextureStep::ior) && program.has(cosmic::TextureStep::filter) &&
                  r.iorChannel==4 && r.filterChannel==4 && r.iorAdjust.gain==2 &&
                  r.filterAdjust==cosmic::TextureAdjust{1,-.5f} &&
                  native.maps[cosmic::materialMapCount]==native.maps[1] &&
                  native.maps[cosmic::materialMapCount+1]==native.maps[0],
                  "A filter selector, signed adjustment or optical input changed");
        const auto index=f.root/"Game.cindex";
        cc::StreamPack::saveNew(*original,f.pack,index);
        auto stream=cc::StreamPack::open(f.pack,index,original->stats().payloadBytes);
        const auto resident=stream.prepare(cosmic::scene::Document::load(f.scene));
        check(cc::Library::open(f.pack)->material(1)->data->native==native &&
              resident->materials()[0].data->native==native &&
              stream.activeBytes()==original->stats().payloadBytes,"A packed optical control changed");
        const auto path=f.source/"Panel.gltf";
        write(path,change(doc,"0.375,0.5,0.625","0.125,0.5,0.625"));
        const auto edited=cc::Library::open(f.recipe,original);
        check(edited->material(1)->data->native.expressions.refraction.filter[0]==.125f &&
              edited->material(1)->data!=original->material(1)->data,"Transmission filter edit reused stale data");
        for (const auto* invalid:{R"("mode":4)",R"("mode":0,"filter":[1,0,1])",
             R"("mode":1,"filter":[1,-1,1])",R"("mode":1,"filter":[1,2])",
             R"("mode":2,"filterChannel":"z")",R"("mode":3,"iorChannel":"b","iorGain":"bad")"}) {
            write(path,change(doc,controls,invalid));
            reject([&]{ cc::Library::open(f.recipe); });
        }
        if (!mapped) {
            write(path,change(doc,controls,R"("mode":1,"filterGain":0.25)"));
            reject([&]{ cc::Library::open(f.recipe); });
        }
    }
    std::cout<<"Layered material numerics, separate samplers, source revisions and indexed expression packs passed\n";
}

void independentMaps() {
    Fixture f;
    std::string uv;
    for (float v : {2.f,3.f,1.f,4.f,5.f,1.f,0.f,1.f}) append(uv,v);
    write(f.root/"Alternate.bin",uv);
    auto doc=change(model(),R"("POSITION":0)",R"("POSITION":0,"TEXCOORD_2":4)");
    doc=change(doc,R"("byteLength":76}])",R"("byteLength":76},{"uri":"Alternate.bin","byteLength":32}])");
    doc=change(doc,R"("byteLength":12}])",R"("byteLength":12},{"buffer":1,"byteLength":32}])");
    doc=change(doc,R"("byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"}])",R"(
        "byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"},
        {"bufferView":2,"count":4,"componentType":5126,"type":"VEC2"}])");
    doc=change(doc,R"("normalTexture":{"index":2})",R"(
        "normalTexture":{"index":2,"texCoord":2},"emissiveFactor":[1,0,0],"emissiveTexture":{"index":0},
        "occlusionTexture":{"index":1,"texCoord":2})");
    doc=change(doc,R"("metallicRoughnessTexture":{"index":1})",R"(
        "metallicRoughnessTexture":{"index":1,"extensions":{"KHR_texture_transform":{"texCoord":2}}})");
    write(f.original,doc);
    auto first=f.create();
    check(read(f.recipe).contains("Alternate.bin"),"Missing secondary UV dependency");
    const auto index=f.root/"Game.cindex";
    cc::StreamPack::saveNew(*first,f.pack,index);
    const auto frozen=cc::Library::open(f.pack);
    auto stream=cc::StreamPack::open(f.pack,index,first->stats().payloadBytes);
    auto selected=stream.prepare(cosmic::scene::Document::load(f.scene));
    const auto verify=[](const auto& source) {
        const auto& sampling=source.materials().front().data->sampling;
        const auto& v=source.meshes().front().data->vertices[0];
        check(v.uv==glm::vec2(0,1) && v.uv1==glm::vec2(2,3) && !sampling.color.secondary() &&
              sampling.surface.secondary() && sampling.normal.secondary() && sampling.occlusion.secondary() &&
              !sampling.emission.secondary(),"Map UV streams or channel selections were lost");
    };
    verify(*first);
    verify(*frozen);
    verify(*selected);
    auto path=f.source/"Panel.gltf";
    // Sharing a base accessor must not erase the second UV stream.
    const auto alias=change(doc,R"("TEXCOORD_2":4)",R"("TEXCOORD_2":1)");
    write(path,alias);
    auto shared=cc::Library::open(f.recipe,first);
    check(shared->mesh(1)->data->vertices.front().uv1==glm::vec2(0,1),
          "A shared UV accessor lost the secondary coordinates");
    write(path,change(doc,R"("children":[1])",R"("children":[1,1])"));
    reject([&]{ cc::Library::open(f.recipe,first); });
    auto third=change(doc,R"("emissiveTexture":{"index":0})",R"("emissiveTexture":{"index":0,
        "extensions":{"KHR_texture_transform":{"offset":[0.5,0]}}})");
    write(path,third);
    auto extended=cc::Library::open(f.recipe,first);
    const auto verifyExtra=[](const auto& source,glm::vec2 primary,glm::vec2 thirdUV) {
        const auto& layer=*source.materials()[0].data;
        const auto& mesh=*source.meshes()[0].data;
        check(layer.sampling.emission.coordinate()==2 && layer.sampling.surface.coordinate()==1 &&
              mesh.uvStride()==1 && mesh.vertices[0].uv==primary && mesh.additionalUV.at(0)==thirdUV,
              "Third UV transform was dropped or assigned to the wrong map");
    };
    verifyExtra(*extended,glm::vec2(0,1),glm::vec2(.5f,1));
    const auto extraPack=f.root/"Extended.cpack";
    const auto extraIndex=f.root/"Extended.cindex";
    cc::StreamPack::saveNew(*extended,extraPack,extraIndex);
    verifyExtra(*cc::Library::open(extraPack),glm::vec2(0,1),glm::vec2(.5f,1));
    auto packed=cc::StreamPack::open(extraPack,extraIndex,extended->stats().payloadBytes);
    verifyExtra(*packed.prepare(cosmic::scene::Document::load(f.scene)),glm::vec2(0,1),glm::vec2(.5f,1));
    write(path,change(doc,R"("baseColorTexture":{"index":0})",R"("baseColorTexture":{"index":0,
        "extensions":{"KHR_texture_transform":{"offset":[0.5,0]}}})"));
    verifyExtra(*cc::Library::open(f.recipe,extended),glm::vec2(.5f,1),glm::vec2(0,1));
}

void vertexPaint() {
    Fixture f;
    auto doc=change(model(),R"("POSITION":0)",R"("POSITION":0,"COLOR_0":4)");
    doc=change(doc,R"("byteLength":76}])",R"("byteLength":76},{"uri":"Color.bin","byteLength":16}])");
    doc=change(doc,R"("byteLength":12}])",R"("byteLength":12},{"buffer":1,"byteLength":16}])");
    doc=change(doc,R"("byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"}])",R"(
        "byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"},
        {"bufferView":2,"count":4,"componentType":5121,"normalized":true,"type":"VEC4"}])");
    doc=change(doc,R"("name":"Gold",)",R"("name":"Gold","emissiveFactor":[1.00000012,0,0],)");
    doc=change(doc,"MASK","BLEND");
    constexpr std::array<uint8_t,16> color{255,0,0,255,0,255,0,128,0,0,255,0,255,255,255,255};
    write(f.root/"Color.bin",image(color));
    write(f.original,doc);
    auto first=f.create();
    const auto index=f.root/"Game.cindex";
    cc::StreamPack::saveNew(*first,f.pack,index);
    const auto frozen=cc::Library::open(f.pack);
    auto stream=cc::StreamPack::open(f.pack,index,first->stats().payloadBytes);
    auto selected=stream.prepare(cosmic::scene::Document::load(f.scene));
    const auto verify=[&](const auto& source) {
        const auto& colors=source.meshes().front().data->colors;
        const auto& layer=*source.materials().front().data;
        check(colors.size()==6 && colors[0]==glm::vec4(1,0,0,1) && colors[1]==glm::vec4(0,1,0,128.f/255.f) &&
              colors[2]==glm::vec4(0,0,1,0) && colors[3]==glm::vec4(1) && layer.blend &&
              !layer.decal && layer.color[3]==96 && source.materials()[1].data->emission.x==1,
              "Vertex colors, linear blend alpha or unit color normalization did not survive import");
    };
    verify(*first);
    verify(*frozen);
    verify(*selected);
    {
        Fixture pose;
        auto tinted=change(doc,R"("name":"Panel",)",R"("name":"Panel","weights":[0.5],)");
        tinted=change(tinted,R"("indices":2,)",R"("targets":[{"COLOR_0":5,"TEXCOORD_0":6}],"indices":2,)");
        tinted=change(tinted,R"("indices":3,)",R"("targets":[{"POSITION":0}],"indices":3,)");
        tinted=change(tinted,R"("uri":"Color.bin","byteLength":16}])",
            R"("uri":"Color.bin","byteLength":16},{"uri":"Deltas.bin","byteLength":16}])");
        tinted=change(tinted,R"("buffer":1,"byteLength":16}])",
            R"("buffer":1,"byteLength":16},{"buffer":2,"byteLength":16,"byteStride":4}])");
        tinted=change(tinted,R"("normalized":true,"type":"VEC4"}])",R"("normalized":true,"type":"VEC4"},
            {"bufferView":3,"count":4,"componentType":5120,"normalized":true,"type":"VEC3"},
            {"bufferView":3,"count":4,"componentType":5120,"normalized":true,"type":"VEC2"}])");
        std::string deltas;
        for (int i=0;i<4;++i) append(deltas,0x007f7f80u);
        write(pose.root/"Color.bin",image(color));
        write(pose.root/"Deltas.bin",deltas);
        write(pose.original,tinted);
        auto active=pose.create();
        const auto& mesh=*active->mesh(1)->data;
        check(mesh.colors[0]==glm::vec4(.5f,.5f,.5f,1) && mesh.colors[1]==glm::vec4(0,1,.5f,128.f/255.f) &&
              mesh.vertices[0].uv==glm::vec2(-.5f,1.5f) && read(pose.recipe).contains("Deltas.bin"),
              "Morph deltas lost signed UVs, RGB clamping, base alpha or a selected dependency");
        write(pose.source/"Deltas.bin",std::string(16,'\0'));
        const auto reset=cc::Library::open(pose.recipe,active);
        check(reset->mesh(1)->data->colors[0]==glm::vec4(1,0,0,1) &&
              reset->mesh(1)->data->vertices[0].uv==glm::vec2(0,1),"Color or UV delta edit reused stale vertices");
    }
    const auto path=f.source/"Panel.gltf";
    write(f.source/"Color.bin",std::string(16,'\xff'));
    const auto neutral=cc::Library::open(f.recipe,first);
    check(neutral->mesh(1)->data->colors.empty() && neutral->stats().meshesReused==0 &&
          neutral->stats().materialsReused==2,"A color-only reload reused the wrong vertex data");
    for (const auto& invalid : {change(doc,"1.00000012","1.00001"),
                               change(doc,"5121","5120")}) {
        write(path,invalid);
        reject([&]{ cc::Library::open(f.recipe); });
    }
}

void staticMorphs() {
    Fixture f;
    auto doc=change(model(),R"("name":"Panel",)",R"("name":"Panel","weights":[-0.5],)");
    doc=change(doc,R"("indices":2,)",R"("targets":[{"POSITION":0}],"indices":2,)");
    doc=change(doc,R"("indices":3,)",R"("targets":[{"POSITION":0}],"indices":3,)");
    const auto overridePose=change(doc,R"("name":"Child",)",R"("name":"Child","weights":[0.25],)");
    write(f.original,overridePose);
    auto first=f.create();
    const auto path=f.source/"Panel.gltf";
    check(first->mesh(1)->bounds.upper.x==1.25f && first->warnings().size()==1 &&
          cc::Library::open(f.recipe)->mesh(1)->bounds.lower.y==-1.25f,
          "Node morph weights did not override the mesh default on discovery or reopen");
    write(path,doc);
    auto edited=cc::Library::open(f.recipe,first);
    check(edited->mesh(1)->bounds.upper.y==.5f && edited->stats().meshesReused==0,
          "The new rest pose reused the prior converted vertices");
    write(path,change(doc,R"("weights":[-0.5],)",""));
    check(cc::Library::open(f.recipe,edited)->mesh(1)->bounds.upper.y==1,
          "Absent morph weights changed the rest pose");
    auto conflict=change(overridePose,R"("children":[1])",R"("children":[1,2])");
    conflict=change(conflict,R"("scale":[1,1,1]})",R"("scale":[1,1,1]},{"mesh":0})");
    // An existing single-ID recipe cannot silently reassign one of its
    // instances. A fresh import discovers and binds both placements.
    for (const auto& invalid : {conflict,change(doc,"[-0.5]","[0,1]"),change(doc,"[-0.5]","[false]"),
         change(doc,R"("targets":[{"POSITION":0}])",R"("targets":[{"NORMAL":0}])")}) {
        write(path,invalid);
        reject([&]{ cc::Library::open(f.recipe,edited); });
    }
    Fixture variants;
    write(variants.original,conflict);
    variants.options.selection.model=cosmic::scene::PrefabInfo{{std::byte{1}}, {std::byte{2}}, "Shapes"};
    const auto both=variants.create();
    cc::Loader reader;
    const auto before=reader.readModel(variants.recipe,*both,0);
    check(!both->motion() && both->meshes().size()==2 && before.objects().size()==4 &&
          both->mesh(1)->bounds.upper.y==1.25f && both->mesh(2)->bounds.upper.y==.5f &&
          before.objects()[2].mesh && before.objects()[2].mesh->asset==1 &&
          before.objects()[3].mesh && before.objects()[3].mesh->asset==2,
          "A repeated rigid mesh lost its node overrides or created an unnecessary rig");
    auto reordered=change(conflict,R"({"name":"Child","weights":[0.25],"mesh":0,"scale":[1,1,1]},{"mesh":0})",
        R"({"mesh":0},{"name":"Child","weights":[0.75],"mesh":0,"scale":[2,1,1]})");
    write(variants.source/"Panel.gltf",reordered);
    for (const auto& value:{reader.open(variants.recipe),reader.open(variants.recipe,both)}) {
        const auto after=reader.readModel(variants.recipe,*value,0);
        check(after.objects().size()==4 && after.objects()[2].mesh && after.objects()[2].mesh->asset==2 &&
              after.objects()[3].mesh && after.objects()[3].mesh->asset==1 &&
              after.objects()[3].transform.local[0].x==2 && value->mesh(1)->bounds.upper.y==1.75f &&
              value->mesh(2)->bounds.upper.y==.5f,"Reordered rigid poses lost their identities or reused stale geometry");
    }
}

void compressedFallbacks() {
    Fixture f;
    auto doc=model();
    doc=change(doc,R"("byteLength":76}])",R"("byteLength":76},{"uri":"Compressed.bin","byteLength":16}])");
    doc=change(doc,R"("byteLength":12}])",R"("byteLength":12},{"buffer":1,"byteLength":16}])");
    doc=change(doc,R"("byteStride":16})",R"("byteStride":16,"extensions":{
        "EXT_meshopt_compression":{"buffer":1,"byteLength":16,"byteStride":16,"count":4,"mode":"ATTRIBUTES"}}})");
    doc=change(doc,R"("indices":2,)",R"("indices":2,"extensions":{"KHR_draco_mesh_compression":{
        "bufferView":2,"attributes":{"POSITION":0,"TEXCOORD_0":1}}},)");
    doc=change(doc,R"("asset":)",R"("extensionsUsed":["EXT_meshopt_compression","KHR_draco_mesh_compression"],"asset":)");
    write(f.original,doc);
    const auto first=f.create();
    check(first->mesh(1)->bounds.upper.x==1 && first->warnings().size()==2 &&
          !fs::exists(f.source/"Compressed.bin"),"Optional compression did not use the uncompressed fallback");
    const auto path=f.source/"Panel.gltf";
    for (const auto& invalid : {
        change(doc,R"("asset":)",R"("extensionsRequired":["KHR_draco_mesh_compression"],"asset":)"),
        change(doc,R"("asset":)",R"("extensionsRequired":["EXT_meshopt_compression"],"asset":)"),
        change(doc,R"("uri":"Shape.bin",)",""),
        change(doc,R"("bufferView":0,"count":4,"componentType":5126)",R"("count":4,"componentType":5126)")}) {
        write(path,invalid);
        reject([&]{ cc::Library::open(f.recipe,first); });
    }
}

void sharedGeometryBudget() {
    // The logical vertex streams exceed 2 GiB. Every binding has its
    // own identity and references the same 2 MiB of unanimated geometry.
    Fixture f;
    f.options.chartDensity=0;
    constexpr uint32_t count=1025,triangles=16384;
    std::string bin,meshes;
    for (uint32_t t=0;t<triangles;++t)
        for (auto v:{0.f,0.f,0.f,1.f,0.f,0.f,0.f,1.f,0.f}) append(bin,v);
    for (uint32_t i=0;i<count;++i) {
        const auto name="Piece"+std::to_string(i);
        f.options.selection.meshes.push_back(name);
        if (i) meshes+=',';
        meshes+=R"({"name":")"+name+R"(","primitives":[{"attributes":{"POSITION":0},"material":0}]})";
    }
    const auto length=std::to_string(bin.size());
    const auto doc=R"({"asset":{"version":"2.0"},"meshes":[)"+meshes+
        R"(],"nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"materials":[{"name":"Paint"}],)"
        R"("buffers":[{"uri":"Shape.bin","byteLength":)"+length+
        R"(}],"bufferViews":[{"buffer":0,"byteLength":)"+length+
        R"(}],"accessors":[{"bufferView":0,"count":)"+std::to_string(triangles*3)+
        R"(,"type":"VEC3","componentType":5126,"min":[0,0,0],"max":[1,1,0]}]})";
    write(f.root/"Shape.bin",bin);
    write(f.original,doc);
    const auto verify=[](const cc::Library& value) {
        const auto& stats=value.stats();
        check(value.meshes().size()==count && stats.geometryStreams==1 &&
              value.mesh(1)->data==value.mesh(count)->data && stats.cookedBytes>(2ull<<30) &&
              stats.payloadBytes<(3ull<<20) && stats.payloadBytes==stats.resourceBytes,
              "Identical geometry was charged to the working budget more than once");
    };
    auto created=f.create();
    verify(*created);
    cc::Loader reader;
    verify(*reader.open(f.recipe,created));
    created->saveNew(f.pack);
    check(fs::file_size(f.pack)<(3ull<<20),"Pack duplicated immutable geometry");
    verify(*reader.open(f.pack));
    created->saveCacheNew(f.recipe,f.root/"Cache");
    const auto cached=reader.openCached(f.recipe,f.root/"Cache");
    verify(*cached);
    check(cached->stats().cache.state==cc::CacheState::Hit,"A geometry alias invalidated the cache");
}

void namedVertexChannels() {
    for (bool textured:{false,true}) {
        Fixture f;
        const auto attributes=R"("POSITION":0,"TEXCOORD_0":1,"TEXCOORD_1":1,"TEXCOORD_2":1,
            "COLOR_0":4,"COLOR_1":5,"_ID":6,"_FRAME":7,"_HEAT":8)";
        const auto part=[&](unsigned mode) {
            return std::string(R"({"attributes":{)")+attributes+R"(},"targets":[{"COLOR_1":9}],
                "material":)"+(textured ? "0" : "1")+R"(,"mode":)"+std::to_string(mode)+"}";
        };
        auto doc=change(model(),std::string(firstPart)+","+secondPart,part(5)+","+part(0));
        doc=change(doc,R"("name":"Panel",)",R"("name":"Panel","weights":[0.5],)");
        doc=change(doc,R"("byteLength":76}])",R"("byteLength":76},{"uri":"Masks.bin","byteLength":120}])");
        doc=change(doc,R"("byteLength":12}])",R"("byteLength":12},
            {"buffer":1,"byteLength":112,"byteStride":28},
            {"buffer":1,"byteOffset":112,"byteLength":1},
            {"buffer":1,"byteOffset":116,"byteLength":4}])");
        doc=change(doc,R"("type":"SCALAR"}])",R"("type":"SCALAR"},
            {"bufferView":2,"count":4,"componentType":5121,"normalized":true,"type":"VEC4"},
            {"bufferView":2,"byteOffset":4,"count":4,"componentType":5121,"normalized":true,"type":"VEC4"},
            {"bufferView":2,"byteOffset":8,"count":4,"componentType":5123,"type":"SCALAR"},
            {"bufferView":2,"byteOffset":12,"count":4,"componentType":5121,"type":"MAT3"},
            {"bufferView":2,"byteOffset":24,"count":4,"componentType":5126,"type":"SCALAR"},
            {"count":4,"componentType":5120,"normalized":true,"type":"VEC4",
             "sparse":{"count":1,"indices":{"bufferView":3,"componentType":5121},"values":{"bufferView":4}}}])");
        std::string masks;
        for (unsigned i=0;i<4;++i) {
            for (auto v:{20u,30u,40u,255u,100u+i,77u,55u,250u}) append(masks,uint8_t(v));
            append(masks,uint16_t(60000+i)); append(masks,uint16_t(0));
            for (unsigned k=0;k<3;++k) {
                for (unsigned j=0;j<3;++j) append(masks,uint8_t(9*i+3*k+j));
                append(masks,uint8_t(255)); // column padding
            }
            append(masks,-.25f-float(i));
        }
        append(masks,2u);
        for (int v:{-127,64,3,5}) append(masks,int8_t(v));
        write(f.root/"Masks.bin",masks);
        write(f.original,doc);
        const auto first=f.create();
        const auto verify=[](const auto& source) {
            const auto& g=*source.meshes()[0].data;
            const auto& channels=g.channels;
            size_t cursor{};
            uint32_t count{};
            while (channels.next(cursor)) ++count;
            check(count==12 && cursor==channels.storage.size() && !channels.find(0,"_ABSENT"),
                  "Missing or extraneous vertex streams");
            const std::array<unsigned,10> original{0,1,2,2,1,3,0,1,2,3};
            for (unsigned i=0;i<original.size();++i) {
                const uint32_t slot=i<6 ? 0u : 1u;
                const auto color=channels.find(slot,"COLOR_1").value();
                const auto delta=channels.find(slot,"COLOR_1",0).value();
                const auto orientation=channels.find(slot,"_FRAME").value();
                const auto sourceRow=original[i];
                check(g.colors[i].r==20/255.f &&
                      color.component(i,0)==(100+sourceRow)/255. &&
                      delta.component(i,0)==(sourceRow==2 ? -1. : 0.) &&
                      channels.find(slot,"TEXCOORD_2")->component(i,1)==(sourceRow<2 ? 1. : 0.) &&
                      channels.find(slot,"_ID")->component(i,0)==60000+sourceRow &&
                      channels.find(slot,"_HEAT")->component(i,0)==-.25-sourceRow &&
                      orientation.columns==3 && orientation.raw(i).size()==9 &&
                      orientation.component(i,8)==9*sourceRow+8,
                      "Corner expansion, sparse delta, normalized color or matrix padding changed");
            }
        };
        check(!first->approximate(),"Extra vertex channels required a loss approval");
        verify(*first);
        const auto index=f.root/"Channels.cindex";
        cc::StreamPack::saveNew(*first,f.pack,index);
        verify(*cc::Library::open(f.pack));
        const auto stream=cc::StreamPack::open(f.pack,index,first->stats().payloadBytes);
        const auto active=stream.prepare(cosmic::scene::Document::load(f.scene));
        verify(*active);
        const auto& g=*active->meshes()[0].data;
        check(active->uploadBytes(0)+g.channels.storage.size()+g.sections.size()*(sizeof(cosmic::MeshRange)+
              sizeof(cosmic::MeshTopology))==active->usage().residentBytes,"Auxiliary channel upload price mismatch");
        cc::Loader reader;
        first->saveCacheNew(f.recipe,f.root/"Cache");
        const auto warm=reader.openCached(f.recipe,f.root/"Cache");
        check(warm->stats().cache.state==cc::CacheState::Hit,"Vertex channels lost the warm cache");
        verify(*warm);
        masks[4]=char(91);
        write(f.source/"Masks.bin",masks);
        const auto changed=reader.open(f.recipe,warm);
        check(changed->mesh(1)->data!=warm->mesh(1)->data &&
              changed->mesh(1)->data->channels.find(0,"COLOR_1").value().raw(0)[0]==91,
              "An edit to secondary paint reused stale geometry");
        auto broken=changed->mesh(1)->data->channels;
        broken.storage.pop_back();
        reject([&]{
            size_t cursor{};
            while (broken.next(cursor)) {}
        });
    }
}

void primitiveLists() {
    using Mode=cosmic::MeshTopology;
    for (bool charts:{true,false}) {
        Fixture f;
        if (!charts) f.options.chartDensity=0;
        const auto parts=R"({"mode":0,"attributes":{"POSITION":0},"indices":2,"material":1},
                          {"mode":1,"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":0},
                          {"mode":2,"attributes":{"POSITION":0},"indices":3,"material":1},
                          {"mode":3,"attributes":{"POSITION":0},"material":1},
                          {"mode":4,"attributes":{"POSITION":0},"indices":2,"material":1},
                          {"mode":5,"attributes":{"POSITION":0},"material":1},
                          {"mode":6,"attributes":{"POSITION":0},"indices":2,"material":1})";
        const auto doc=change(model(),std::string(firstPart)+","+secondPart,parts);
        write(f.original,doc);
        const auto library=f.create();
        const auto verify=[&](const cc::Library& assets) {
            const auto& mesh=*assets.mesh(1);
            const auto& geo=*mesh.data;
            check(!assets.approximate() && geo.vertices.size()==28 && geo.triangleCount()==4 &&
                  geo.topologies==std::vector{Mode::UnlitPoints,Mode::UnlitLines,Mode::UnlitLines,Mode::UnlitLines,
                                              Mode::Triangles,Mode::Triangles,Mode::Triangles},
                  "Mixed primitive types or vertex counts were lost");
            check(geo.indices==std::vector<uint32_t>{0,1,2, 4,5,6,7, 10,11,11,8,8,10, 12,13,13,14,14,15,
                                                    16,17,18, 19,20,21,22,23,24, 25,26,27},
                  "Primitive order, strip adjacency or loop closure changed");
            if (charts) {
                check(mesh.charts && mesh.charts->ranges.size()==7,"Missing mixed primitive charts");
                for (uint32_t slot=0;slot<4;++slot)
                    check(mesh.charts->ranges[slot].count==0,"Line or point created a lighting surface");
            }
        };
        verify(*library);
        library->saveNew(f.pack);
        verify(*cc::Library::open(f.pack));
        cc::Loader reader;
        library->saveCacheNew(f.recipe,f.root/"Cache");
        const auto warm=reader.openCached(f.recipe,f.root/"Cache");
        check(warm->stats().cache.state==cc::CacheState::Hit,"Primitive modes invalidated a warm cache");
        verify(*warm);
        const auto path=f.source/"Panel.gltf";
        write(path,change(doc,R"("mode":0)",R"("mode":1)"));
        reject([&]{reader.open(f.recipe,warm);}); // Odd line index count.
        write(path,change(doc,R"("mode":3)",R"("mode":0)"));
        const auto changed=reader.open(f.recipe,warm);
        check(changed->mesh(1)->data->topology(3)==Mode::UnlitPoints &&
              changed->mesh(1)->data!=library->mesh(1)->data,
              "A topology-only edit reused stale segment indices");
    }
}

void bakedVariantCoordinates() {
    // No retroreflection and no local transform table. The last variant
    // uses a baked UV beyond the 24 slots that earlier packs can address.
    for (bool program:{false,true}) for (uint32_t count:{24u,25u}) {
        Fixture f;
        std::string variants,choices,materials;
        for (uint32_t i=0;i<count;++i) {
            const auto id=std::to_string(i);
            const auto input=R"({"index":0,"extensions":{"KHR_texture_transform":{"offset":[)"+
                std::to_string(float(i)/32)+R"(,0]}}})";
            const bool layered=program && i+1==count;
            materials+=R"({"name":"Finish)"+id+R"(","extensions":{"KHR_materials_specular":{"specularTexture":)"+
                (layered ? R"({"index":0})" : input)+"}";
            if (layered) materials+=R"(,"COSMIC_material_maps":{"expressions":{"specularTexture":[{"primary":true},)"+
                input+R"(,{"blend":3,"opacity":0.5}]}})";
            materials+="}},";
            if (!i) continue;
            if (i>1) { variants+=','; choices+=','; }
            variants+=R"({"name":"Variant)"+id+R"("})";
            choices+=R"({"material":)"+id+R"(,"variants":[)"+std::to_string(i-1)+"]}";
        }
        auto doc=change(model(),R"("scene":0,)",R"("scene":0,
            "extensionsUsed":["KHR_materials_variants","KHR_materials_specular","KHR_texture_transform","COSMIC_material_maps"],
            "extensions":{"KHR_materials_variants":{"variants":[)"+variants+"]}},");
        doc=change(doc,std::string(firstPart)+","+secondPart,R"({"attributes":{"POSITION":0,"TEXCOORD_0":1},
            "indices":2,"material":0,"extensions":{"KHR_materials_variants":{"mappings":[)"+choices+"]}}}");
        write(f.original,change(doc,R"("materials":[)",R"("materials":[)"+materials));
        const auto source=f.create();
        const auto verify=[&](const auto& assets) {
            const auto& geo=*assets.meshes().front().data;
            const auto& native=assets.materials().back().data->native;
            const auto sampler=program ? native.expressions.steps.at(1).sampling() : native.factors.physical.samplers.front();
            check(assets.materials().size()==count && geo.uvStride()==count-2 && native.factors.transforms.empty() &&
                  sampler.coordinate()==count-1 && geo.additionalUV.at(count-3)==glm::vec2(float(count-1)/32,1),
                  "The last variant lost its baked texture coordinates");
        };
        verify(*source);
        const auto index=f.root/"Game.cindex";
        cc::StreamPack::saveNew(*source,f.pack,index);
        const auto expected=count==25 ? 25 : program ? 21 : 13;
        check(uint8_t(read(f.pack).at(7))==expected,"Unexpected baked variant pack version");
        verify(*cc::Library::open(f.pack));
        auto stream=cc::StreamPack::open(f.pack,index,source->stats().payloadBytes);
        verify(*stream.prepare(cosmic::scene::Document::load(f.scene)));
    }
}

void namedFinishes() {
    Fixture f;
    write(f.root/"Variant.png",image(red));
    auto doc=change(model(),R"("scene":0,)",R"("scene":0,
        "extensionsUsed":["KHR_materials_variants","KHR_texture_transform"],
        "extensionsRequired":["KHR_materials_variants"],
        "extensions":{"KHR_materials_variants":{"variants":[{"name":"Forest"},{"name":"Soft snow"}]}},)");
    doc=change(doc,firstPart,R"({"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":2,"material":0,
        "extensions":{"KHR_materials_variants":{"mappings":[{"material":2,"variants":[0]},
                                                               {"material":3,"variants":[1]}]}}})");
    doc=change(doc,secondPart,R"({"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":3,"material":1,
        "extensions":{"KHR_materials_variants":{"mappings":[{"material":2,"variants":[0]}]}}})");
    doc=change(doc,R"("roughnessFactor":0.45}})",R"("roughnessFactor":0.45}},
        {"name":"Moss","pbrMetallicRoughness":{"baseColorTexture":{"index":3,
          "extensions":{"KHR_texture_transform":{"offset":[0.125,0.25]}}}}},
        {"name":"White"})");
    doc=change(doc,R"({"source":2}])",R"({"source":2},{"source":3}])");
    doc=change(doc,R"("images":[)",R"("images":[{"uri":"Variant.png"},)");
    doc=change(doc,R"({"source":0},{"source":1},{"source":2},{"source":3})",
                   R"({"source":1},{"source":2},{"source":3},{"source":0})");
    write(f.original,doc);
    const auto modelSet=f.create();
    const auto verify=[](const cc::Library& lib) {
        const auto& mesh=*lib.mesh(1);
        const auto& asset=lib.catalog().entries().front();
        check(asset.variantGroup==mesh.id && asset.variants.size()==2 && lib.materials().size()==4 &&
              mesh.materials==std::vector<cosmic::scene::AssetId>{1,2},"Variant changed default bindings");
        const auto& forest=asset.variants.at(0);
        const auto& snow=asset.variants.at(1);
        using Choices=std::vector<cosmic::scene::MaterialChoice>;
        check(forest.index==0 && forest.name=="Forest" && forest.choices==Choices{{0,1,3},{1,2,3}} &&
              snow.index==1 && snow.name=="Soft snow" && snow.choices==Choices{{0,1,4}},
              "Named finish lost its partial overrides");
        const auto& vertex=mesh.data->vertices.front();
        check(vertex.uv==glm::vec2(0,1) && vertex.uv1==glm::vec2(.125f,1.25f) &&
              lib.material(1)->data->sampling.color.coordinate()==0 &&
              lib.material(3)->data->sampling.color.coordinate()==1 &&
              !lib.material(3)->data->native.maps[0].encoded.empty(),
              "Variant changed original UVs or lost its own texture transform");
    };
    verify(*modelSet);
    check(read(f.source/"Variant.png")==read(f.root/"Variant.png"),"Missing variant-only image");
    modelSet->saveNew(f.pack);
    verify(*cc::Library::open(f.pack));
    cc::Loader reader;
    modelSet->saveCacheNew(f.recipe,f.root/"Cache");
    const auto warm=reader.openCached(f.recipe,f.root/"Cache");
    check(warm->stats().cache.state==cc::CacheState::Hit,"Variant metadata caused a cold cache");
    verify(*warm);
    const auto path=f.source/"Panel.gltf";
    write(path,change(doc,R"("extensionsRequired":["KHR_materials_variants"],)",""));
    verify(*reader.open(f.recipe,warm));
    auto reindexed=change(doc,R"("material":2,"variants":[0])",R"("material":2,"variants":[1])");
    write(path,reindexed);
    reject([&]{reader.open(f.recipe,warm);});
    for (auto invalid:{"[2]","[-1]","[0,0]","[false]","[]"}) {
        write(path,change(doc,R"("variants":[0])",std::string("\"variants\":")+invalid));
        reject([&]{reader.open(f.recipe,warm);});
    }
    write(path,doc);
    write(f.source/"NewPanel.gltf",doc);
    const auto added=reader.addSource(f.recipe,"Source/NewPanel.gltf",f.directory/"Combined.json",{},warm);
    const auto& second=added->catalog().entries()[1];
    check(second.variantGroup==2 && second.variants.size()==2 &&
          second.variants[0].choices[0].material==7 && second.variants[1].choices[0].original==5,
          "Appended variant used another model's material IDs");
    check(added->mesh(1)->data==added->mesh(2)->data,"Equivalent variant geometry failed to share");

    // Geometry alone cannot identify two copies of the same triangle.
    // Distinguish them by a finish label, by their default labels, or
    // by different material declarations on a shared default slot.
    for (int basis=0;basis<4;++basis) {
        Fixture tied;
        tied.options.chartDensity=0;
        const std::string left=R"({"attributes":{"POSITION":0},"indices":2,"material":0,
            "extensions":{"KHR_materials_variants":{"mappings":[{"material":1,"variants":[0]},
                                                                 {"material":2,"variants":[1]}]}}})";
        auto right=change(left,R"("material":1)",R"("material":4)");
        right=change(right,R"("material":2)",R"("material":5)");
        if (basis!=2) right=change(right,R"("material":0)",R"("material":3)");
        auto shapeDoc=change(model(),R"("scene":0,)",R"("scene":0,"extensionsUsed":["KHR_materials_variants"],
            "extensions":{"KHR_materials_variants":{"variants":[{"name":"Summer"},{"name":"Winter"}]}},)");
        if (basis==3) shapeDoc=change(shapeDoc,"Winter","Summer");
        std::string paints;
        for (int i=0;i<6;++i) {
            if (i) paints+=',';
            if (basis==0 && i==1) paints+=R"({"name":"Indigo"})";
            else if (basis==1 && i==0) paints+=R"({"name":"Lining"})";
            else if (basis>=2 && i==4)
                paints+=R"({"name":"Same","pbrMetallicRoughness":{"baseColorFactor":[1,1,0,1]}})";
            else paints+=R"({"name":"Same"})";
        }
        const auto start=shapeDoc.find(R"("materials":[)");
        shapeDoc.replace(start,shapeDoc.find(R"("textures":[)")-start,R"("materials":[)"+paints+"],");
        const auto pair=std::string(firstPart)+","+secondPart;
        write(tied.original,change(shapeDoc,pair,left+","+right));
        const auto before=tied.create();
        const auto& expected=before->catalog().entries().front().variants;
        check(expected.size()==2 && expected[0].choices.size()==2 && expected[1].choices.size()==2,
              "Incomplete variant roles in repeated default fixture");
        auto reordered=change(shapeDoc,pair,right+","+left);
        write(tied.source/"Panel.gltf",reordered);
        const auto after=reader.open(tied.recipe,before);
        check(after->catalog().entries().front().variants==expected &&
              after->mesh(1)->materials==before->mesh(1)->materials,
              "Primitive reorder exchanged finishes between identical defaults");
        if (basis>=2) {
            auto revisedRoles=expected;
            if (basis==3) {
                // Both display labels and target slots agree. Reverse
                // the declarations as well and edit only one finish.
                const auto swapVariants=[](std::string part) {
                    part=change(part,R"("variants":[0])",R"("variants":[2])");
                    part=change(part,R"("variants":[1])",R"("variants":[0])");
                    return change(part,R"("variants":[2])",R"("variants":[1])");
                };
                reordered=change(shapeDoc,pair,swapVariants(right)+","+swapVariants(left));
                std::swap(revisedRoles[0].choices,revisedRoles[1].choices);
            }
            write(tied.source/"Panel.gltf",change(reordered,"[1,1,0,1]","[0.35,1,0.3,1]"));
            const auto revised=reader.open(tied.recipe);
            const auto unchanged=expected[0].choices[0].material;
            const auto changed=expected[0].choices[1].material;
            check(revised->catalog().entries().front().variants==revisedRoles &&
                  revised->material(unchanged)->data->color==before->material(unchanged)->data->color &&
                  revised->material(changed)->data->color!=before->material(changed)->data->color,
                  "Cold reimport moved or discarded an edited finish");
        }
    }
}

void sharedPixelBudget() {
    // At 1024 square, 257 layers are over 2 GiB of logical pixels. This
    // asset actually requires only one 8 MiB immutable pixel stream.
    constexpr uint32_t count=257;
    Fixture f;
    f.options.textureSize=1024;
    f.options.chartDensity=0;
    f.options.workers=4;
    std::string parts, materials;
    for (uint32_t i=0; i<count; ++i) {
        if (i) { parts+=','; materials+=','; }
        parts+=R"({"attributes":{"POSITION":0},"indices":2,"material":)"+std::to_string(i)+"}";
        materials+=R"({"name":"Paint)"+std::to_string(i)+R"(","doubleSided":true})";
    }
    auto doc=change(model(),std::string(firstPart)+","+secondPart,parts);
    doc.replace(doc.find("\"materials\":["),doc.find("\"textures\":[")-doc.find("\"materials\":["),
                "\"materials\":["+materials+"],");
    write(f.original,doc);
    auto created=f.create();
    const auto verify=[&](const cc::Library& lib) {
        check(std::ranges::none_of(lib.warnings(),[](const auto& text){return text.contains("double-sided");}),
              "Supported double-sided materials generated a loss warning");
        check(lib.materials().size()==count && lib.stats().pixelStreams==1 &&
              lib.material(1)->data==lib.material(count)->data && lib.stats().cookedBytes>(2ull<<30) &&
              lib.stats().payloadBytes<(9ull<<20) && lib.stats().resourceBytes==lib.stats().payloadBytes,
              "Material aliases counted or allocated as independent layers");
    };
    verify(*created);
    created->saveNew(f.pack);
    check(fs::file_size(f.pack)<(9ull<<20),"Pack duplicated immutable material data");
    verify(*cc::Library::open(f.pack));
    cc::Loader reader;
    created->saveCacheNew(f.recipe,f.root/"Cache");
    const auto cached=reader.openCached(f.recipe,f.root/"Cache");
    verify(*cached);
    check(cached->stats().cache.state==cc::CacheState::Hit,"An alias-heavy cache exceeded the physical limit");
    write(f.source/"Panel.gltf",change(doc,R"("Paint0")",R"("Paint0","alphaMode":"MASK")"));
    const auto split=reader.open(f.recipe,cached);
    check(split->stats().pixelStreams==2 && split->material(1)->data!=split->material(2)->data &&
          split->material(count)->data==cached->material(count)->data &&
          split->stats().payloadBytes==cached->stats().payloadBytes+(8ull<<20),
          "Detaching one material charged the wrong stream count or changed an alias");
    write(f.source/"Panel.gltf",doc);
    verify(*reader.open(f.recipe,split));
}

void instanceAttributes() {
    namespace sc=cosmic::scene;
    Fixture f;
    std::string bin;
    for (unsigned i:{0u,1u}) {
        append(bin,0xf0000010u+i);
        append(bin,float(i)*3); append(bin,-2.f); append(bin,1.f);
        append(bin,int8_t(-128)); append(bin,int8_t(-1)); append(bin,int8_t(i)); append(bin,int8_t(127));
        append(bin,1.25f+float(i));
    }
    auto doc=change(model(),R"("asset":)",R"("extensionsUsed":["EXT_mesh_gpu_instancing"],
        "extensionsRequired":["EXT_mesh_gpu_instancing"],"asset":)");
    doc=change(doc,R"("mesh":0,)",R"("mesh":0,"extensions":{"EXT_mesh_gpu_instancing":{
        "attributes":{"_ID":4,"TRANSLATION":5,"_MASK":6,"_WEIGHT":7}}},)");
    doc=change(doc,R"("byteLength":76}])",R"("byteLength":76},{"uri":"Actors.bin","byteLength":48}])");
    doc=change(doc,R"("byteLength":12}])",R"("byteLength":12},{"buffer":1,"byteLength":48,"byteStride":24}])");
    doc=change(doc,R"("byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"}])",R"(
        "byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"},
        {"bufferView":2,"count":2,"componentType":5125,"type":"SCALAR"},
        {"bufferView":2,"byteOffset":4,"count":2,"componentType":5126,"type":"VEC3"},
        {"bufferView":2,"byteOffset":16,"count":2,"componentType":5120,"normalized":true,"type":"VEC4"},
        {"bufferView":2,"byteOffset":20,"count":2,"componentType":5126,"type":"SCALAR"}])");
    write(f.root/"Actors.bin",bin);
    write(f.original,doc);
    f.options.selection.model=sc::PrefabInfo{{std::byte{1}}, {std::byte{2}}, "Group"};
    auto first=f.create();
    cc::Loader reader;
    const auto model=reader.readModel(f.recipe,*first,0);
    const auto checkRows=[](const auto& objects,uint32_t offset=0) {
        uint32_t i{};
        for (const auto& row:objects) if (row.mesh) {
            const auto& fields=row.mesh->attributes;
            const auto* id=fields.find("_ID");
            const auto* mask=fields.find("_MASK");
            const auto* weight=fields.find("_WEIGHT");
            check(fields.all().size()==3 && id && mask && weight &&
                  id->component(0)==0xf0000010u+i+(i ? 0u : offset) && weight->component(0)==1.25+i &&
                  mask->component(0)==-1 && mask->component(1)==-1./127 && mask->component(2)==i/127. &&
                  mask->component(3)==1 && row.transform.local[3].x==3.f*float(i),
                  "Instance metadata, precision or alignment changed");
            ++i;
        }
        check(i==2,"Custom instance expansion lost a placement");
    };
    check(!first->approximate(),"Application semantics required a manual approval");
    checkRows(model.objects());
    const auto json=model.encode();
    checkRows(sc::Prefab::decode(json).objects());
    reject([&]{sc::Prefab::decode(change(json,R"("cosmicPrefab":6)",R"("cosmicPrefab":5)"));});
    reject([&]{sc::Prefab::decode(change(json,"4026531856","4294967296"));});
    f.options.selection.model.reset();
    cc::createProject(f.original,f.root/"Stage",f.options);
    const auto stage=sc::Document::load(f.root/"Stage"/"Game.scene.json");
    checkRows(sc::Document::decode(stage.encode()).objects);
    bin[0]=char(0x13);
    write(f.source/"Actors.bin",bin);
    reject([&]{reader.readModel(f.recipe,*first,0);});
    const auto changed=reader.open(f.recipe,first);
    check(first->mesh(1)->data==changed->mesh(1)->data,"An instance-only edit needlessly rebuilt the mesh");
    checkRows(reader.readModel(f.recipe,*changed,0).objects(),3);
}

void instancing() {
    Fixture f;
    std::string bin;
    for (float x : {1.f,4.f}) {
        append(bin,x); append(bin,2.f); append(bin,3.f);
        append(bin,x==1.f ? 0x7f000000u : 0x007f0000u);
        append(bin,2.f); append(bin,3.f); append(bin,4.f);
    }
    auto doc=change(model(),R"("asset":)",R"("extensionsRequired":["EXT_mesh_gpu_instancing"],"asset":)");
    doc=change(doc,R"("mesh":0,)",R"("mesh":0,"extensions":{"EXT_mesh_gpu_instancing":{
        "attributes":{"TRANSLATION":4,"ROTATION":5,"SCALE":6}}},)");
    doc=change(doc,R"("byteLength":76}])",R"("byteLength":76},{"uri":"Group.bin","byteLength":56}])");
    doc=change(doc,R"("byteLength":12}])",R"("byteLength":12},{"buffer":1,"byteLength":56,"byteStride":28}])");
    doc=change(doc,R"("byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"}])",R"(
        "byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"},
        {"bufferView":2,"count":2,"componentType":5126,"type":"VEC3"},
        {"bufferView":2,"byteOffset":12,"count":2,"componentType":5120,"normalized":true,"type":"VEC4"},
        {"bufferView":2,"byteOffset":16,"count":2,"componentType":5126,"type":"VEC3"}])");
    write(f.root/"Group.bin",bin);
    write(f.original,doc);
    f.options.selection.model=cosmic::scene::PrefabInfo{{std::byte{1}}, {std::byte{2}}, "Group"};
    auto first=f.create();
    cc::Loader reader;
    const auto model=reader.readModel(f.recipe,*first,0);
    const auto objects=model.objects();
    check(objects.size()==5 && !objects[2].mesh && objects[3].mesh && objects[4].mesh &&
          objects[3].mesh->asset==1 && objects[4].mesh->asset==1 &&
          objects[3].transform.parent==objects[2].transform.id &&
          objects[3].transform.local[3]==glm::vec4(1,2,3,1) && objects[4].transform.local[3]==glm::vec4(4,2,3,1) &&
          objects[4].transform.local[0]==glm::vec4(-2,0,0,0),"Instance TRS or placement hierarchy was lost");
    check(first->mesh(1)->origin.files.size()==3 && read(f.recipe).contains("\"Group.bin\"") &&
          reader.open(f.recipe)->digest()==first->digest(),"Missing or inconsistent instance sidecar provenance");
    const auto edited=change(bin,std::string_view(bin).substr(0,4),std::string_view(bin).substr(28,4));
    write(f.source/"Group.bin",edited);
    reject([&]{reader.readModel(f.recipe,*first,0);});
    const auto refreshed=reader.open(f.recipe,first);
    check(refreshed->mesh(1)->data==first->mesh(1)->data &&
          reader.readModel(f.recipe,*refreshed,0).objects()[3].transform.local[3].x==4,
          "Transform reload did not preserve shared geometry or refresh its placement");
    write(f.source/"Group.bin",std::string(56,'\0'));
    reject([&]{reader.open(f.recipe);});
    f.options.selection.model.reset();
    f.options.selection.scene=0;
    auto simple=cc::createProject(f.original,f.root/"NoPlacement",f.options);
    auto cold=reader.open(f.root/"NoPlacement"/"Game.library.json");
    check(simple->digest()==cold->digest() && cold->mesh(1)->origin.files.size()==3,
          "Instance sidecar disappeared on ordinary project reopen");
}

void nativeMaterialPack() {
    Fixture f;
    f.options.textureSize=8;
    write(f.root/f.texture,image(maskPink));
    auto doc=change(model(),R"("asset":)",R"(
        "extensionsUsed":["KHR_materials_clearcoat","KHR_materials_transmission","KHR_materials_ior"],
        "extensionsRequired":["KHR_materials_clearcoat","KHR_materials_transmission","KHR_materials_ior"],
        "asset":)");
    doc=change(doc,R"("name":"Gold",)",R"("name":"Gold","extensions":{
        "KHR_materials_clearcoat":{"clearcoatFactor":0.65,"clearcoatRoughnessFactor":0.8,
          "clearcoatTexture":{"index":1},"clearcoatNormalTexture":{"index":2,"scale":0.6},
          "clearcoatRoughnessTexture":{"index":0}},
        "KHR_materials_transmission":{"transmissionFactor":0.58,"transmissionTexture":{"index":1}},
        "KHR_materials_ior":{"ior":1.33}},)");
    write(f.original,doc);
    const auto source=f.create();
    const auto& base=source->material(1)->data->native;
    const auto& gold=source->material(2)->data->native;
    const auto& film=gold.factors.film;
    check(!source->approximate() && base.maps[0].width==16 && base.maps[0].height==16 &&
          base.factors.color[1]==.5f && base.factors.color[3]==.75f &&
          image(base.maps[0].encoded)==image(maskPink),"Working layer replaced the source image");
    check(film.coat==.65f && film.roughness==.8f && film.normalScale==.6f &&
          film.transmission==.58f && film.ior==1.33f &&
          gold.maps[5].width==1 && gold.maps[6].width==16 && gold.maps[7].width==1 &&
          gold.maps[8].width==1,"Missing optical texture or factor");
    const auto index=f.root/"Game.cindex";
    cc::StreamPack::saveNew(*source,f.pack,index);
    auto packed=cc::Library::open(f.pack);
    check(read(f.pack)[7]==11 && packed->stats().payloadBytes==source->stats().payloadBytes &&
          packed->material(1)->data->native==base && packed->material(2)->data->native==gold,
          "Native texture data did not survive a self-contained pack");
    auto stream=cc::StreamPack::open(f.pack,index,source->stats().payloadBytes);
    auto selected=stream.prepare(cosmic::scene::Document::load(f.scene));
    check(stream.activeBytes()==source->stats().payloadBytes && selected->materials()[0].data->native==base &&
          selected->materials()[1].data->native==gold,"Native texture data or charge changed on indexed read");
    const auto changed=change(doc,"0.58","0.45");
    write(f.source/"Panel.gltf",changed);
    auto next=cc::Library::open(f.recipe,source);
    check(next->material(2)->data->native.factors.film.transmission==.45f &&
          next->material(1)->data==source->material(1)->data &&
          source->material(2)->data->native.factors.film.transmission==.58f &&
          next->stats().payloadBytes==source->stats().payloadBytes,"A factor edit replaced an unrelated image");
    write(f.source/"Panel.gltf",change(doc,"0.58","1.01"));
    reject([&]{ cc::Library::open(f.recipe,source); });
}

void opticalMaterials() {
    Fixture f;
    f.options.textureSize=8;
    const auto flags=R"(["KHR_materials_specular","KHR_materials_sheen","KHR_materials_anisotropy",
        "KHR_materials_iridescence","KHR_materials_diffuse_transmission","KHR_materials_dispersion",
        "KHR_materials_volume","KHR_materials_transmission","KHR_texture_transform"])";
    auto doc=change(model(),R"("asset":)",std::string(R"("extensionsUsed":)")+flags+
        R"(,"extensionsRequired":)"+flags+R"(,"asset":)");
    doc=change(doc,R"("name":"Gold",)",R"("name":"Gold","extensions":{
        "KHR_materials_specular":{"specularColorFactor":[1.25,0.125,0.25],"specularFactor":0.65,
            "specularTexture":{"index":0},"specularColorTexture":{"index":1}},
        "KHR_materials_transmission":{"transmissionFactor":0.25},
        "KHR_materials_volume":{"thicknessFactor":0.1,"thicknessTexture":{"index":0},
            "attenuationDistance":25,"attenuationColor":[0.05,0.25,0.6]},
        "KHR_materials_sheen":{"sheenColorFactor":[0.1,0.3,1],"sheenRoughnessFactor":0.125,
            "sheenColorTexture":{"index":1},"sheenRoughnessTexture":{"index":2}},
        "KHR_materials_anisotropy":{"anisotropyStrength":0.5,"anisotropyRotation":-1.25,
            "anisotropyTexture":{"index":2}},
        "KHR_materials_iridescence":{"iridescenceFactor":0.75,"iridescenceIor":1.55,
            "iridescenceThicknessMinimum":360,"iridescenceThicknessMaximum":220,
            "iridescenceTexture":{"index":0},"iridescenceThicknessTexture":{"index":2}},
        "KHR_materials_diffuse_transmission":{"diffuseTransmissionFactor":0.55,
            "diffuseTransmissionColorFactor":[1,0.2,0.075],"diffuseTransmissionTexture":{"index":2},
            "diffuseTransmissionColorTexture":{"index":1,
                "extensions":{"KHR_texture_transform":{"offset":[0.125,0.25]}}}},
        "KHR_materials_dispersion":{"dispersion":1.25}},"normalTexture":{"index":2},)");
    write(f.original,doc);
    const auto source=f.create();
    const auto& original=source->material(2)->data->native;
    const auto& props=original.factors.physical;
    using Quad=std::array<float,4>;
    check(!source->approximate() && props.mask==127 && props.valid() &&
        props.specular==Quad{1.25f,.125f,.25f,.65f} && props.absorption==Quad{.05f,.25f,.6f,25} &&
        props.sheen==Quad{.1f,.3f,1,.125f} && props.surface==Quad{.5f,-1.25f,.1f,1.25f} &&
        props.iridescence==Quad{1.55f,360,220,.75f} && props.diffuse==Quad{1,.2f,.075f,.55f},
        "Authored physical layer parameters were dropped");
    const auto& tile=source->material(1)->data->native;
    constexpr std::array<size_t,10> inputs{0,1,0,1,2,2,0,2,2,1};
    for (size_t i=0;i<inputs.size();++i)
        check(original.maps[cosmic::baseMapCount+i]==tile.maps[inputs[i]] &&
              props.samplers[i].coordinate()==uint32_t(i==9),"A physical texture was rebound");
    const auto index=f.root/"Game.cindex";
    cc::StreamPack::saveNew(*source,f.pack,index);
    auto packed=cc::Library::open(f.pack);
    check(read(f.pack)[7]==13 && packed->stats().payloadBytes==source->stats().payloadBytes &&
          packed->material(2)->data->native==original,"A physical layer changed on pack round trip");
    auto stream=cc::StreamPack::open(f.pack,index,source->stats().payloadBytes);
    auto selected=stream.prepare(cosmic::scene::Document::load(f.scene));
    check(stream.activeBytes()==source->stats().payloadBytes && selected->materials()[1].data->native==original,
          "Indexed optics changed or tracked the same texture twice");
    write(f.source/"Panel.gltf",change(doc,"-1.25","-0.125"));
    auto next=cc::Library::open(f.recipe,source);
    check(next->material(2)->data->native.factors.physical.surface[1]==-.125f &&
          next->material(2)->origin.inputs!=source->material(2)->origin.inputs &&
          next->material(1)->data==source->material(1)->data,"Cached stale anisotropy after a factor edit");
    auto invalid=[&](const char* before,const char* after) {
        write(f.source/"Panel.gltf",change(doc,before,after));
        reject([&]{ cc::Library::open(f.recipe,source); });
    };
    invalid("0.65","1.01");
    invalid("[1.25,0.125,0.25]","[0.1,0.2]");
    invalid(R"("attenuationDistance":25)",R"("attenuationDistance":0)");
    invalid(R"("dispersion":1.25)",R"("dispersion":-1)");
    invalid(R"("anisotropyRotation":-1.25)",R"("anisotropyRotation":"bad")");
    invalid(R"("sheenRoughnessTexture":{"index":2})",R"("sheenRoughnessTexture":{})");

    Fixture simple;
    write(simple.original,change(model(),R"("name":"Gold",)",
        R"("name":"Gold","extensions":{"KHR_materials_sheen":{},"KHR_materials_anisotropy":{}},)"));
    const auto defaults=simple.create();
    const auto& neutral=defaults->material(2)->data->native;
    check(neutral.factors.physical.mask==12 && defaults->warnings().empty(),
        "Neutral, untextured extensions were rejected or incorrectly reported as lossy");
    const auto simpleIndex=simple.root/"Game.cindex";
    cc::StreamPack::saveNew(*defaults,simple.pack,simpleIndex);
    auto neutralPack=cc::Library::open(simple.pack);
    auto streamed=cc::StreamPack::open(simple.pack,simpleIndex,defaults->stats().payloadBytes);
    check(read(simple.pack)[7]==12 && neutralPack->material(2)->data->native==neutral &&
        streamed.prepare(cosmic::scene::Document::load(simple.scene))->materials()[1].data->native==neutral,
        "An inline pack lost untextured extensions");
    // Move one distinct image into the last optical binding. No image
    // aliases are needed, so this must exercise inline v12, including a
    // transformed UV stream, a thick sheet and an IOR above FP16 range.
    auto inlineDoc=change(model(),R"("normalTexture":{"index":2},)",R"("doubleSided":true,"extensions":{
        "KHR_materials_volume":{"thicknessFactor":0.25},
        "KHR_materials_diffuse_transmission":{"diffuseTransmissionFactor":0.5,
            "diffuseTransmissionColorTexture":{"index":2,
                "extensions":{"KHR_texture_transform":{"offset":[0.25,0.125]}}}},
        "KHR_materials_iridescence":{"iridescenceFactor":0.5,"iridescenceIor":65536}},)");
    inlineDoc=change(inlineDoc,R"("asset":)",R"("extensionsUsed":["KHR_materials_volume",
        "KHR_materials_diffuse_transmission","KHR_materials_iridescence","KHR_texture_transform"],"asset":)");
    write(simple.source/"Panel.gltf",inlineDoc);
    auto updated=cc::Library::open(simple.recipe,defaults);
    const auto inlinePack=simple.root/"Inline.cpack",inlineIndex=simple.root/"Inline.cindex";
    cc::StreamPack::saveNew(*updated,inlinePack,inlineIndex);
    const auto& input=updated->material(1)->data->native;
    check(read(inlinePack)[7]==12 && input.maps[23]==defaults->material(1)->data->native.maps[2] &&
          input.factors.physical.samplers[9].coordinate()==1 && input.factors.physical.iridescence[0]==65536,
          "An optical input changed during reassignment");
    auto checkInline=[&](const auto& value) {
        const auto& sheet=*value.materials().front().data;
        check(sheet.native==input && !sheet.frontOnly && sheet.renderFrontOnly() &&
              value.meshes().front().data->vertices[0].uv1==glm::vec2(.25f,1.125f),
              "Inline material, winding or transformed UVs changed");
    };
    checkInline(*cc::Library::open(inlinePack));
    auto inlineStream=cc::StreamPack::open(inlinePack,inlineIndex,updated->stats().payloadBytes);
    checkInline(*inlineStream.prepare(cosmic::scene::Document::load(simple.scene)));
    std::cout << "Physical material maps, factors, reimport and both pack layouts passed\n";
}

void localCoordinates() {
    // All indexed positions are beyond the old artificial AABB sentinel.
    // The node maps this square back into a two-metre world-space region.
    Fixture f;
    constexpr float u=67108864.f;
    auto vertex=[](std::string& data,float x,float y) {
        for (auto v:{x,y,0.f,x,y}) append(data,v);
    };
    std::string bin;
    vertex(bin,2*u,-4*u);
    vertex(bin,4*u,-4*u);
    vertex(bin,4*u,-2*u);
    vertex(bin,2*u,-2*u);
    for (auto v:{0,1,2,2,3,0}) append(bin,uint16_t(v));
    write(f.root/"Shape.bin",bin);
    write(f.original,R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
        "nodes":[{"mesh":0,"scale":[1.490116119384765625e-8,1.490116119384765625e-8,1.490116119384765625e-8]}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1,"TEXCOORD_1":1,"TEXCOORD_2":1},
           "indices":2,"material":0}]}],
        "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0,"texCoord":0},
                      "metallicRoughnessTexture":{"index":0,"texCoord":1}},
                      "occlusionTexture":{"index":0,"texCoord":2}}],
        "textures":[{"source":0}],"images":[{"uri":"Tex%20%C3%A9.png"}],
        "buffers":[{"uri":"Shape.bin","byteLength":92}],
        "bufferViews":[{"buffer":0,"byteLength":80,"byteStride":20},
                       {"buffer":0,"byteOffset":80,"byteLength":12}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3",
                      "min":[134217728,-268435456,0],"max":[268435456,-134217728,0]},
                     {"bufferView":0,"byteOffset":12,"componentType":5126,"count":4,"type":"VEC2"},
                     {"bufferView":1,"componentType":5123,"count":6,"type":"SCALAR"}]})");
    const auto source=f.create();
    const auto verify=[&](const cc::Library& lib) {
        const auto& mesh=*lib.mesh(1);
        const auto& shape=*mesh.data;
        check(mesh.bounds.lower==glm::vec3(2*u,-4*u,0) && mesh.bounds.upper==glm::vec3(4*u,-2*u,0),
              "Local mesh bounds included a sentinel");
        check(shape.uvStride()==1 && shape.additionalUV.size()==shape.vertices.size(),
              "Additional source UV stream was lost");
        for (size_t i=0;i<shape.vertices.size();++i) {
            const auto& v=shape.vertices[i];
            const glm::vec2 uv(v.position);
            check(v.uv==uv && v.uv1==uv && shape.additionalUV[i]==uv,
                  "Large finite texture coordinates changed");
        }
    };
    verify(*source);
    verify(*cc::Library::open(f.recipe));
    const auto index=f.root/"Game.cindex";
    cc::StreamPack::saveNew(*source,f.pack,index);
    verify(*cc::Library::open(f.pack));
    for (size_t byte:{0u,12u}) for (auto v:{std::numeric_limits<float>::quiet_NaN(),
                                           std::numeric_limits<float>::infinity()}) {
        auto invalid=bin;
        invalid.replace(byte,sizeof(v),reinterpret_cast<const char*>(&v),sizeof(v));
        write(f.source/"Shape.bin",invalid);
        reject([&]{ cc::Library::open(f.recipe); });
    }
}

void retroreflectiveMaterials() {
    using Optics=cosmic::MaterialOptics;
    constexpr auto slot=uint32_t(cosmic::MaterialMap::Retroreflection);
    for (bool textured:{false,true}) {
        Fixture f;
        const auto texture=textured ? R"(,"retroreflectionTexture":{"index":2.0,
            "extensions":{"KHR_texture_transform":{"offset":[0.375,0],"rotation":0.23}}})" : "";
        auto doc=change(model(),R"("asset":)",R"("extensionsRequired":["KHR_materials_retroreflection"],
            "extensionsUsed":["KHR_materials_retroreflection","KHR_materials_specular",
                              "KHR_texture_transform"],"asset":)");
        doc=change(doc,R"("name":"Gold",)",std::string(R"("name":"Gold","extensions":{
            "KHR_materials_specular":{"specularColorFactor":[4,4,4]},
            "KHR_materials_retroreflection":{"retroreflectionFactor":0.625)")+texture+"}},");
        if (textured) doc=change(doc,R"("baseColorFactor":[0.85,0.62,0.07,1])",
                                R"("baseColorTexture":{"index":0},"baseColorFactor":[0.85,0.62,0.07,1])");
        write(f.original,doc);
        const auto source=f.create();
        const auto& original=source->material(2)->data->native;
        const auto& p=original.factors.physical;
        check(!source->approximate() && p.valid() && p.mask==(Optics::retroreflectionBit|Optics::specularBit) &&
              p.specular[0]==4.f && p.retroreflection==.625f,"Retroreflection or HDR specular color changed");
        if (textured) {
            const auto& other=source->material(1)->data->native;
            check(original.maps[slot]==other.maps[2] && original.maps[0]==other.maps[0] &&
                  p.samplers[slot-cosmic::baseMapCount].coordinate()==1,
                  "Retroreflection image or independent transform changed");
            const auto& mesh=*source->mesh(1)->data;
            const auto& section=mesh.sections.at(1);
            for (size_t j=0;j<3;++j) {
                const auto& v=mesh.vertices.at(mesh.indices.at(section.firstIndex+j));
                const auto expected=glm::vec2(.375f+std::cos(.23f)*v.uv.x-std::sin(.23f)*v.uv.y,
                                              std::sin(.23f)*v.uv.x+std::cos(.23f)*v.uv.y);
                check(glm::length(v.uv1-expected)<1e-6f,"Retroreflection transform changed the sampled location");
            }
        }
        const auto index=f.root/"Game.cindex";
        cc::StreamPack::saveNew(*source,f.pack,index);
        const auto packed=cc::Library::open(f.pack);
        auto stream=cc::StreamPack::open(f.pack,index,source->stats().payloadBytes);
        auto selected=stream.prepare(cosmic::scene::Document::load(f.scene));
        check(read(f.pack).at(7)==(textured ? 25 : 24) &&
              packed->material(2)->data->native==original && selected->materials()[1].data->native==original &&
              stream.activeBytes()==source->stats().payloadBytes,
              "Retroreflection changed in packed or indexed playback");
        write(f.source/"Panel.gltf",change(doc,"0.625","0.125"));
        const auto fresh=cc::Library::open(f.recipe,source);
        check(fresh->material(2)->data->native.factors.physical.retroreflection==.125f &&
              fresh->material(2)->origin.inputs!=source->material(2)->origin.inputs &&
              fresh->material(1)->data==source->material(1)->data,"A reflection edit reused stale data");
        for (auto value:{"-0.01","1.00000001","null"}) {
            write(f.source/"Panel.gltf",change(doc,"0.625",value));
            reject([&]{ cc::Library::open(f.recipe,source); });
        }
    }
}

void scatteringMaterials() {
    using Optics=cosmic::MaterialOptics;
    for (bool textured:{false,true}) {
        Fixture f;
        const auto maps=textured ? R"(,"scatterStrengthTexture":{"index":2},
              "multiscatterColorTexture":{"index":0,"extensions":{"KHR_texture_transform":{"offset":[0.125,0]}}})" : "";
        const auto volume=textured ? R"("KHR_materials_volume":{"thicknessFactor":0.2,"attenuationDistance":1.5,
              "attenuationColor":[0.75,0.5,0.25]},)" : "";
        auto doc=change(model(),R"("asset":)",R"("extensionsRequired":["KHR_materials_scatter"],
            "extensionsUsed":["KHR_materials_scatter","KHR_materials_transmission",
                              "KHR_materials_volume","KHR_texture_transform"],"asset":)");
        doc=change(doc,R"("name":"Gold",)",std::string(R"("name":"Gold","extensions":{
            "KHR_materials_transmission":{"transmissionFactor":0.625},)")+volume+
            R"("KHR_materials_scatter":{"scatterStrengthFactor":0.875,
                 "multiscatterColorFactor":[1,0.5,0.125],"scatterAnisotropy":-0.375)"+maps+"}},");
        write(f.original,doc);
        const auto source=f.create();
        const auto& original=source->material(2)->data->native;
        const auto& p=original.factors.physical;
        check(!source->approximate() && p.valid() &&
              p.mask==(Optics::scatterBit|(textured ? Optics::volumeBit : 0u)) &&
              p.diffuse==std::array{1.f,.5f,.125f,.875f} && p.scatterAnisotropy==-.375f &&
              original.factors.film.transmission==.625f,"Scattering lost an authored setting");
        if (textured) {
            const auto& previous=source->material(1)->data->native;
            check(original.maps[22]==previous.maps[2] && original.maps[23]==previous.maps[0] &&
                  p.samplers[8].coordinate()!=p.samplers[9].coordinate(),
                  "Scattering merged independent color and strength coordinates");
        }
        const auto index=f.root/"Game.cindex";
        cc::StreamPack::saveNew(*source,f.pack,index);
        const auto packed=cc::Library::open(f.pack);
        auto stream=cc::StreamPack::open(f.pack,index,source->stats().payloadBytes);
        auto selected=stream.prepare(cosmic::scene::Document::load(f.scene));
        check(read(f.pack).at(7)==(textured ? 23 : 22) &&
              packed->material(2)->data->native==original && selected->materials()[1].data->native==original &&
              stream.activeBytes()==source->stats().payloadBytes,"Scattering changed in packed or indexed playback");
        // glTF permits integral decimal indices, extras, and optional
        // extensions alongside or instead of a texture transform.
        if (textured) {
            auto metadata=change(doc,R"("scatterStrengthTexture":{"index":2})",
                R"("scatterStrengthTexture":{"index":2.0,"texCoord":0e0,"extensions":{"VENDOR_info":{}}})");
            metadata=change(metadata,R"("KHR_texture_transform":{"offset":[0.125,0]})",
                R"("VENDOR_info":{},"KHR_texture_transform":{"texCoord":0.0,
                    "extras":{"label":"preserve me"},"offset":[0.125,0]})");
            metadata=change(metadata,R"("extensionsUsed":[)",R"("extensionsUsed":["VENDOR_info",)");
            write(f.source/"Panel.gltf",metadata);
            const auto annotated=cc::Library::open(f.recipe,source);
            check(annotated->material(2)->data->native==original,
                  "Optional texture properties changed the sampled surface");
            write(f.source/"Panel.gltf",change(metadata,R"("extensionsRequired":[)",
                R"("extensionsRequired":["VENDOR_info",)"));
            reject([&]{ cc::Library::open(f.recipe,source); });
        }
        // Verify the domain before binary32 rounding. A valid number
        // very close to a pole uses the nearest representable interior value.
        for (auto number:{"-0.999999999","0.999999999"}) {
            write(f.source/"Panel.gltf",change(doc,"-0.375",number));
            const auto extreme=cc::Library::open(f.recipe,source);
            const auto phase=extreme->material(2)->data->native.factors.physical.scatterAnisotropy;
            check(phase==std::nextafter(*number=='-' ? -1.f : 1.f,0.f),
                  "A valid phase was rounded outside its domain");
        }
        write(f.source/"Panel.gltf",change(doc,"-0.375","0.625"));
        const auto fresh=cc::Library::open(f.recipe,source);
        check(fresh->material(2)->data->native.factors.physical.scatterAnisotropy==.625f &&
              fresh->material(2)->origin.inputs!=source->material(2)->origin.inputs &&
              fresh->material(1)->data==source->material(1)->data,"A phase edit reused stale material data");
        const auto invalid=[&](const char* before,const char* after) {
            write(f.source/"Panel.gltf",change(doc,before,after));
            reject([&]{ cc::Library::open(f.recipe,source); });
        };
        invalid("-0.375","-1");
        invalid("-0.375","1");
        invalid("0.875","1.01");
        invalid("0.875","1.00000001");
        invalid("[1,0.5,0.125]","[1,1.00000001,0]");
        if (textured) {
            invalid(R"("scatterStrengthTexture":{"index":2})",R"("scatterStrengthTexture":{"index":1.5})");
            invalid(R"("offset":[0.125,0])",R"("texCoord":0.5)");
        }
        invalid("[1,0.5,0.125]","[1,0.5]");
        invalid(R"("scatterStrengthFactor":0.875)",R"("scatterStrengthFactor":"wrong")");
        invalid(R"("KHR_materials_scatter":{)",R"("KHR_materials_diffuse_transmission":{},"KHR_materials_scatter":{)");
        invalid(R"("KHR_materials_scatter":{)",R"("KHR_materials_unlit":{},"KHR_materials_scatter":{)");
    }
}

// Reusable materials target the vertex streams of whichever mesh they
// are assigned to. Reordering properties or dropping the first texture
// must not implicitly renumber the remaining streams.
void sparseMaterialBindings() {
    Fixture f;
    const auto first=f.create();
    auto recipe=read(f.recipe);
    const auto list=recipe.find('[',recipe.find("\"sources\""));
    check(list!=recipe.npos,"Missing fixture sources");
    recipe.insert(list+1,R"({"file":"Source/Finish.gltf","meshes":[],
        "materials":[{"id":"3","name":"Sparse","select":"Sparse"}]},)");
    const auto file=f.source/"Finish.gltf";
    const std::string doc=R"({
        "asset":{"version":"2.0"},"extensionsUsed":["KHR_materials_sheen","KHR_texture_transform"],
        "images":[{"uri":"Tex%20%C3%A9.png"}],
        "samplers":[{"magFilter":9728,"wrapS":33071,"wrapT":33648}],
        "textures":[{"source":0},{"source":0,"sampler":0}],
        "materials":[{"name":"Sparse","pbrMetallicRoughness":{
            "baseColorTexture":{"index":1,"texCoord":13},"metallicRoughnessTexture":{"index":0,"texCoord":9}},
            "normalTexture":{"index":0,"texCoord":4,"extensions":{"KHR_texture_transform":{"texCoord":7}}},
            "extensions":{"KHR_materials_sheen":{
              "sheenColorTexture":{"index":0,"texCoord":23},"sheenRoughnessTexture":{"index":1,"texCoord":17}}}}]
    })";
    write(file,doc);
    write(f.recipe,recipe);
    const auto source=cc::Library::open(f.recipe,first);
    const auto& data=*source->material(3)->data;
    const auto& native=data.native;
    const auto& layers=native.factors.physical;
    check(data.sampling.color.bits==(13u<<8|25u) && data.sampling.surface.bits==(9u<<8) &&
          data.sampling.normal.bits==(7u<<8) && layers.samplers[3].bits==(23u<<8) &&
          layers.samplers[4].bits==(17u<<8|25u),"A standalone material's UV streams were compacted");
    const auto index=f.root/"Game.cindex";
    cc::StreamPack::saveNew(*source,f.pack,index);
    const auto eager=cc::Library::open(f.pack);
    auto stream=cc::StreamPack::open(f.pack,index,source->stats().payloadBytes);
    auto scene=cosmic::scene::Document::load(f.scene);
    scene.objects[1].mesh=cosmic::scene::Mesh{1,{3,3}};
    const auto active=stream.prepare(scene);
    check(active->materials().size()==1 && active->materials()[0].id==3,"Missing standalone material in stream pack");
    for (const auto& layer:{eager->material(3)->data,active->materials()[0].data})
        check(layer->sampling==data.sampling && layer->native==native,
              "Cooking reassigned a sparse color, surface or physical map");
    write(file,change(doc,R"("baseColorTexture":{"index":1,"texCoord":13},)",""));
    const auto edited=cc::Library::open(f.recipe,source);
    const auto& remaining=*edited->material(3)->data;
    check(remaining.native.maps[0].encoded.empty() && remaining.sampling.surface==data.sampling.surface &&
          remaining.sampling.normal==data.sampling.normal && remaining.native.factors.physical==layers,
          "Removing a texture reassigned an unrelated UV stream");
}

void conversionDiagnostics() {
    Fixture f;
    const auto rotated=change(model(),R"("scale":[1,1,1])",R"("rotation":[0,0,0.707,0.707])");
    write(f.original,rotated);
    auto strict=f.create();
    const auto pose=cosmic::scene::Document::load(f.scene).objects[1].transform.local;
    check(glm::length(pose[0]-glm::vec4(0,1,0,0))<1e-5f &&
          std::ranges::any_of(strict->warnings(),[](const auto& text){return text.contains("unit quaternions");}),
          "A rounded rotation did not produce a unit transform and a diagnostic");
    const auto path=f.source/"Panel.gltf";
    write(path,change(rotated,"0.707,0.707","0.69,0.69"));
    reject([&]{ cc::Library::open(f.recipe,strict); });

    Fixture unsupported;
    write(unsupported.original,change(model(),R"("name":"Gold",)",
        R"("name":"Gold","extensions":{"VENDOR_unknown_fabric":{},"VENDOR_unknown_brush":{}},)"));
    auto details=[](std::string_view text) {
        return text.contains("Gold") && text.contains("VENDOR_unknown_fabric") && text.contains("VENDOR_unknown_brush");
    };
    bool refused{};
    try { unsupported.create(); }
    catch (const std::invalid_argument& error) { refused=details(error.what()); }
    check(refused,"Strict material refusal did not identify every unsupported effect");
    unsupported.options.approximate=true;
    auto fallback=unsupported.create();
    check(std::ranges::any_of(fallback->warnings(),details),"An explicitly omitted material effect was not identified");
}

void defaultMaterial() {
    Fixture f;
    auto doc=change(model(),R"(,"material":0)","");
    doc.replace(doc.find(R"("materials":[)"),doc.find(R"("textures":[)")-doc.find(R"("materials":[)"),
                R"("materials":[{"doubleSided":true},{}],)");
    write(f.original,doc);
    const auto current=f.create();
    const auto verify=[](const auto& assets) {
        const auto entries=assets.materials();
        check(entries.size()==2,"Implicit and empty glTF materials need distinct logical slots");
        const auto& a=*entries[0].data;
        const auto& b=*entries[1].data;
        check(a.frontOnly && b.frontOnly && a.renderFrontOnly() && b.renderFrontOnly() &&
              !a.blend && !b.blend && !a.cutoff && !b.cutoff &&
              a.color==b.color && a.surface==b.surface && a.native.factors==b.native.factors &&
              std::ranges::all_of(a.color,[](auto x){return x==255;}) &&
              a.surface.size()>=4 && a.surface[2]==255 && a.surface[3]==255,
              "Implicit glTF material differs from white metallic rough single-sided defaults");
    };
    verify(*current);
    verify(*cc::Library::open(f.recipe));
    const auto index=f.root/"Default.cindex";
    cc::StreamPack::saveNew(*current,f.pack,index);
    verify(*cc::Library::open(f.pack));
    auto store=cc::StreamPack::open(f.pack,index,current->stats().payloadBytes);
    verify(*store.prepare(cosmic::scene::Document::load(f.scene)));
}

void staticDiagnostics() {
    Fixture f;
    auto doc=change(model(),R"("asset":)",R"(
        "cameras":[{"type":"perspective","perspective":{"yfov":1,"znear":0.1}}],
        "animations":[{"samplers":[{"input":4,"output":0}],
            "channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}]}],"asset":)");
    doc=change(doc,R"("name":"Anchor")",R"("name":"Anchor","camera":0)");
    doc=change(doc,R"("name":"Tile")",R"("name":"Tile","doubleSided":true)");
    doc=change(doc,R"("POSITION":0)",R"("POSITION":0,"TANGENT":5)");
    doc=change(doc,R"("byteLength":76}])",R"("byteLength":76},{"uri":"Animation.bin","byteLength":80}])");
    doc=change(doc,R"("byteLength":12}])",R"("byteLength":12},
        {"buffer":1,"byteLength":16},{"buffer":1,"byteOffset":16,"byteLength":64}])");
    doc=change(doc,R"("byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"}])",R"(
        "byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"},
        {"bufferView":2,"count":4,"componentType":5126,"type":"SCALAR","min":[0],"max":[3]},
        {"bufferView":3,"count":4,"componentType":5126,"type":"VEC4"}])");
    std::string bin;
    for (float v : {0.f,1.f,2.f,3.f}) append(bin,v);
    for (int i=0;i<4;++i) for (float v : {1.f,0.f,0.f,1.f}) append(bin,v);
    // A vertex stream with byteStride cannot double as an animation
    // output. Full-scene imports now decode it instead of discarding it.
    write(f.root/"Animation.bin",bin);
    write(f.original,doc);
    reject([&]{ f.create(); });
    check(!fs::exists(f.directory),"Invalid animated source left a partial project");
    doc=change(doc,R"("output":0)",R"("output":6)");
    doc=change(doc,R"("node":0,"path":"translation")",R"("node":1,"path":"translation")");
    doc=change(doc,R"("Animation.bin","byteLength":80)",R"("Animation.bin","byteLength":128)");
    doc=change(doc,R"("byteLength":64}])",R"("byteLength":64},{"buffer":1,"byteOffset":80,"byteLength":48}])");
    doc=change(doc,R"("type":"VEC4"}])",R"("type":"VEC4"},
        {"bufferView":4,"count":4,"componentType":5126,"type":"VEC3"}])");
    for (float x:{0.f,2.f,4.f,6.f}) for (float v:{x,0.f,0.f}) append(bin,v);
    write(f.root/"Animation.bin",bin);
    write(f.original,doc);
    auto current=f.create();
    const auto verifyAttributes=[](const auto& library) {
        const auto& shape=*library.meshes()[0].data;
        check(!library.materials()[0].data->frontOnly && library.materials()[1].data->frontOnly &&
              shape.tangents.size()==shape.vertices.size() &&
              shape.tangents[0]==glm::vec4(1,0,0,1) && shape.tangents.back()==glm::vec4(0),
              "Authored handedness, mixed tangent streams or sidedness were lost");
    };
    verifyAttributes(*current);
    const auto index=f.root/"Static.cindex";
    cc::StreamPack::saveNew(*current,f.pack,index);
    verifyAttributes(*cc::Library::open(f.pack));
    auto store=cc::StreamPack::open(f.pack,index,current->stats().payloadBytes);
    verifyAttributes(*store.prepare(cosmic::scene::Document::load(f.scene)));
    for (const auto& assets:{current,cc::Library::open(f.recipe)}) {
        auto actor=cc::Character::fromLibrary(assets);
        check(actor && actor->parts().size()==1 && actor->rig().clips().size()==1 &&
              actor->parts()[0].node==1 && actor->bounds().lower.x==-.875f &&
              actor->bounds({0,1.5}).lower.x==2.125f,
              "A full import discarded a rigid animation or applied an ancestor twice");
        check(std::ranges::none_of(assets->warnings(),[](const auto& text){return text.contains("omits");}),
              "A retained animation is reported missing");
    }
    const auto scene=cosmic::scene::Document::load(f.scene);
    check(scene.objects.size()==2 && scene.objects.front().camera &&
          scene.objects.front().camera->verticalFovRadians==1 &&
          scene.objects.front().camera->projection.nearClip==.1f &&
          scene.objects.front().transform.local[3].x==.125f,
          "A generated preview replaced an authored perspective camera");
    const auto standalone=change(doc,R"("name":"Anchor","camera":0)",R"("name":"Anchor")");
    auto other=change(standalone,R"("children":[1])",R"("children":[1,2])");
    other=change(other,R"("scale":[1,1,1]})",R"("scale":[1,1,1]},
        {"name":"Shot","camera":0,"translation":[0,1,4]})");
    write(f.original,change(other,R"("znear":0.1)",R"("znear":0.125,"zfar":780,"aspectRatio":1.5)"));
    const auto full=f.root/"WithShot";
    cc::createProject(f.original,full,f.options);
    const auto graph=cosmic::scene::Document::load(full/"Game.scene.json");
    const auto camera=std::ranges::find_if(graph.objects,[](const auto& o){return o.camera.has_value();});
    check(camera!=graph.objects.end(),"Lost the camera-only node");
    const auto& shot=*camera;
    check(graph.objects.size()==3 && shot.name=="Shot" &&
          shot.camera->projection==cosmic::CameraProjection{.125f,780,0,1.5f} &&
          shot.transform.parent==graph.objects[0].transform.id && shot.transform.local[3].z==4,
          "Lost a camera-only node or its parent transform");
    const auto subset=f.root/"Named";
    f.options.selection.meshes={"Panel"};
    auto named=cc::createProject(f.original,subset,f.options);
    check(!named->motion(),"Named mesh extraction unexpectedly imported the stage rig");
    for (const auto* expected:{"camera","animation"})
        check(std::ranges::any_of(named->warnings(),[&](const auto& warning){return warning.contains(expected);}),
              "Missing static import fidelity diagnostic");
    check(std::ranges::equal(named->warnings(),cc::Library::open(subset/"Game.library.json")->warnings()),
          "Static fidelity diagnostics changed on reopen");
    check(cosmic::scene::Document::load(subset/"Game.scene.json").objects.back().name=="Preview camera",
          "Named extraction unexpectedly imported the stage camera");
    f.options.selection.meshes.clear();
    write(f.original,change(doc,R"("type":"perspective","perspective":{"yfov":1,"znear":0.1})",
        R"("type":"orthographic","orthographic":{"xmag":1,"ymag":1,"znear":0,"zfar":10})"));
    const auto ortho=f.root/"Ortho";
    cc::createProject(f.original,ortho,f.options);
    const auto parallel=cosmic::scene::Document::load(ortho/"Game.scene.json");
    check(parallel.objects.size()==2 && parallel.objects.front().camera &&
          parallel.objects.front().camera->projection==cosmic::CameraProjection{0,10,2,1},
          "An authored orthographic camera was dropped or altered");
    for (bool large:{false,true}) {
        const auto path=f.root/(large ? "Large" : "Tiny");
        write(f.original,change(model(),R"("scale":[1,1,1])",
            large ? R"("scale":[2000,2000,2000])" : R"("scale":[0.001,0.001,0.001])"));
        cc::createProject(f.original,path,f.options);
        const auto stage=cosmic::scene::Document::load(path/"Game.scene.json");
        const auto& preview=stage.objects.back();
        check(preview.camera && (large ? preview.camera->projection.farClip>2000 :
                                         preview.camera->projection.nearClip<.001f),
              "Preview projection ignored the world-space bounds");
    }
    for (const auto& invalid : {change(doc,R"("yfov":1)",R"("yfov":false)"),
                                change(doc,R"("znear":0.1)",R"("znear":-1)")}) {
        write(f.source/"Panel.gltf",invalid);
        reject([&]{ cc::Library::open(f.recipe); });
    }
}

void collapsedFaces() {
    // Triangle lists can interleave zero-area faces and visible geometry.
    // Keep source corner order and all sections, including an independently
    // shaded face too small for a float squared-length calculation.
    for (bool small:{false,true}) {
        Fixture f;
        auto bin=shape().substr(0,64);
        if (small) {
            bin.clear();
            for (auto v:std::array{glm::vec3(0),glm::vec3(1e-16f,0,0),glm::vec3(0,0,1e-16f),glm::vec3(-1,1,0)}) {
                append(bin,v.x);append(bin,v.y);append(bin,v.z);
                append(bin,uint32_t(0));
            }
            write(f.original,change(model(),R"("min":[-1,-1,0],"max":[1,1,0])",
                R"("min":[-1,0,0],"max":[1e-16,1,1e-16])"));
            f.options.chartDensity=0;
        }
        for (auto index:{0,small ? 1 : 0,2,2,3,0}) append(bin,uint16_t(index));
        write(f.root/"Shape.bin",bin);
        auto imported=f.create();
        auto verify=[&](const cc::Geometry& data) {
            check(data.sections.size()==2 && data.indices.size()==6 && data.vertices.size()==6 &&
                  std::ranges::all_of(data.vertices,[](const auto& v){
                      return std::abs(glm::length(v.normal)-1.f)<1e-5f;
                  }),"A collapsed face changed the triangle layout or generated non-finite normals");
            if (small) check(data.vertices.front().normal.y==-1,"Underflow destroyed the original winding");
            else check(data.vertices.back().normal.z==1,"A collapsed face affected a neighboring material");
        };
        verify(*imported->mesh(1)->data);
        imported->saveNew(f.pack);
        verify(*cc::Library::open(f.pack)->mesh(1)->data);
    }
}

void topology() {
    // A material range may contain only connector triangles. Retain its
    // full corner ordering and attributes alongside a visible point cloud.
    for (unsigned mode : {5u,6u}) {
        Fixture f;
        const auto parts=std::string(firstPart)+","+secondPart;
        auto doc=change(model(),parts,
            R"({"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":1,"mode":0},)"
            R"({"attributes":{"POSITION":0,"_CONTROL":1},"indices":2,"material":1,"mode":)"+
            std::to_string(mode)+"}");
        doc=change(doc,R"("bufferView":1,"count":3)",R"("bufferView":1,"count":4)");
        auto bytes=shape().substr(0,64);
        for (auto index : {1,1,1,2,0,0}) append(bytes,uint16_t(index));
        write(f.root/"Shape.bin",bytes);
        write(f.original,doc);
        const auto verify=[](const cc::Library& source) {
            const auto& g=*source.mesh(1)->data;
            const auto channel=g.channels.find(1,"_CONTROL").value();
            check(g.topology(0)==cosmic::MeshTopology::UnlitPoints &&
                  g.topology(1)==cosmic::MeshTopology::Triangles && g.vertices.size()==10 &&
                  g.indices==std::vector<uint32_t>{0,1,2,3,4,5,6,7,8,9},
                  "Degenerate strip or fan dropped a material section");
            for (uint32_t corner=4;corner<10;++corner) {
                const auto& authored=g.vertices[corner==9 ? 2 : 1];
                check(g.vertices[corner].position==authored.position &&
                      channel.component(corner,0)==authored.uv.x && channel.component(corner,1)==authored.uv.y,
                      "Connector triangle lost a repeated position or control attribute");
            }
        };
        auto source=f.create();
        verify(*source);
        source->saveNew(f.pack);
        verify(*cc::Library::open(f.pack));
        source->saveCacheNew(f.recipe,f.root/"Cache");
        cc::Loader reader;
        const auto warm=reader.openCached(f.recipe,f.root/"Cache");
        check(warm->stats().cache.state==cc::CacheState::Hit,"Degenerate strip or fan lost its cache");
        verify(*warm);
    }
    for (bool strip : {false,true}) {
        Fixture f;
        const auto parts=std::string(firstPart)+","+secondPart;
        auto doc=change(model(),parts,strip ?
            R"({"attributes":{"POSITION":0,"TEXCOORD_1":1},"indices":2,"material":1,"mode":5})" :
            R"({"attributes":{"POSITION":0,"TEXCOORD_1":1},"material":1,"mode":6})");
        doc=change(doc,R"("asset":)",R"("extensionsRequired":["KHR_texture_transform"],"asset":)");
        doc=change(doc,R"("name":"Gold","pbrMetallicRoughness":{)",R"("name":"Gold","pbrMetallicRoughness":{
            "baseColorTexture":{"index":0,"extensions":{"KHR_texture_transform":{"texCoord":1,
                "rotation":1.570796327,"offset":[0.25,0.5],"scale":[2,3]}}},)");
        if (strip) {
            doc=change(doc,R"("bufferView":1,"count":3)",R"("bufferView":1,"count":6)");
            auto data=shape().substr(0,64);
            for (auto index : {0,1,2,2,0,3}) append(data,uint16_t(index));
            write(f.root/"Shape.bin",data);
        }
        write(f.original,doc);
        auto first=f.create();
        const auto& mesh=*first->mesh(1)->data;
        const auto count=strip ? 12u : 6u;
        check(mesh.indices.size()==count && mesh.vertices.size()==count && mesh.sections[0].indexCount==count &&
              std::ranges::all_of(mesh.vertices,[](const auto& v){ return v.normal.z==1; }),
              "Strip restart parity or triangle fan expansion failed");
        const std::array<glm::vec3,4> controls{{{-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0}}};
        const std::array<unsigned,12> source=strip ? std::array<unsigned,12>{0,1,2, 2,1,2, 2,2,0, 0,2,3}
                                                   : std::array<unsigned,12>{0,1,2, 0,2,3};
        for (unsigned i=0;i<count;++i)
            check(mesh.vertices[mesh.indices[i]].position==controls[source[i]],
                  "Strip restart or fan winding changed a source corner");
        check(glm::length(mesh.vertices[0].uv-glm::vec2(-2.75f,.5f))<1e-5f &&
              glm::length(mesh.vertices[1].uv-glm::vec2(-2.75f,2.5f))<1e-5f,
              "Wrong texture set or offset, rotation and scale order");
        const auto path=f.source/"Panel.gltf";
        write(path,change(doc,"[0.25,0.5]","[0.5,0.5]"));
        auto edit=cc::Library::open(f.recipe,first);
        check(edit->mesh(1)->data!=first->mesh(1)->data && edit->material(1)->data==first->material(1)->data,
              "UV transform edit retained stale vertices or rebuilt pixels");
        write(path,change(doc,strip ? R"("mode":5)" : R"("mode":6)",R"("mode":1)"));
        const auto lines=cc::Library::open(f.recipe,edit);
        const auto& segments=*lines->mesh(1)->data;
        check(segments.topology(0)==cosmic::MeshTopology::UnlitLines &&
              segments.indices.size()==(strip ? 6u : 4u) && !segments.triangleCount(),
              "A valid line stream was treated as a collection of triangles");
        for (auto invalid : {change(doc,R"("texCoord":1)",R"("texCoord":2)"),
                 change(doc,"[0.25,0.5]","[0.25]"),
                 change(doc,R"("name":"Gold",)",R"("name":"Gold","normalTexture":{"index":2},)"),
                 change(doc,strip ? R"("mode":5)" : R"("mode":6)",R"("mode":7)")}) {
            write(path,invalid);
            reject([&]{ cc::Library::open(f.recipe,edit); });
        }
    }
}

void quantization() {
    Fixture f;
    std::string bin;
    for (const auto& v:std::array{std::array{-128,-127},std::array{127,-127},std::array{127,127}}) {
        append(bin,int8_t(v[0])); append(bin,int8_t(v[1])); append(bin,uint16_t(0));
        append(bin,uint32_t(0x007f0000));
        append(bin,int16_t(v[0])); append(bin,int16_t(v[1]));
    }
    const std::string doc=R"({"asset":{"version":"2.0"},"extensionsRequired":["KHR_mesh_quantization"],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2}}]}],
        "buffers":[{"uri":"Shape.bin","byteLength":36}],
        "bufferViews":[{"buffer":0,"byteLength":36,"byteStride":12}],
        "accessors":[{"bufferView":0,"count":3,"componentType":5120,"normalized":true,"type":"VEC3"},
                     {"bufferView":0,"byteOffset":4,"count":3,"componentType":5120,"normalized":true,"type":"VEC3"},
                     {"bufferView":0,"byteOffset":8,"count":3,"componentType":5122,"type":"VEC2"}]})";
    write(f.root/"Shape.bin",bin);
    write(f.original,doc);
    auto first=f.create();
    const auto& vertex=first->mesh(1)->data->vertices[0];
    check(vertex.position==glm::vec3(-1,-1,0) && vertex.normal==glm::vec3(0,0,1) &&
          vertex.uv==glm::vec2(-128,-127),"Quantized signed or unnormalized attribute conversion failed");
    const auto path=f.source/"Panel.gltf";
    write(path,change(doc,R"("componentType":5122)",R"("componentType":5122,"normalized":true)"));
    auto edit=cc::Library::open(f.recipe,first);
    check(edit->mesh(1)->data->vertices[0].uv.x==-128.f/32767,"Normalization absent from the mesh digest");
    write(path,change(doc,R"("extensionsRequired":["KHR_mesh_quantization"],)",""));
    reject([&]{ cc::Library::open(f.recipe); });
}

// Two differently sized meshes and two authored material cutoffs, with
// no unique resource names. The two tables can change order independently.
std::string paired(bool duplicate, bool reverseMeshes, bool reversePaint) {
    const std::string label = duplicate ? R"("name":"Shared",)" : "";
    auto mesh=[&](int position) {
        return "{"+label+R"("primitives":[{"attributes":{"POSITION":)"+std::to_string(position)+
            R"(},"indices":2,"material":)"+(reversePaint?"1":"0")+
            R"(},{"attributes":{"POSITION":)"+std::to_string(position)+
            R"(},"indices":3,"material":)"+(reversePaint?"0":"1")+"}]}";
    };
    auto material=[&](bool high) {
        return "{"+label+R"("alphaMode":"MASK","alphaCutoff":)"+(high?"0.8":"0.2")+"}";
    };
    return std::string(R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0,1]}],"nodes":)")+
        (reverseMeshes ? R"([{"mesh":1},{"mesh":0}])" : R"([{"mesh":0},{"mesh":1}])")+
        R"(,"meshes":[)"+mesh(reverseMeshes?1:0)+","+mesh(reverseMeshes?0:1)+
        R"(],"materials":[)"+material(reversePaint)+","+material(!reversePaint)+R"(],
        "buffers":[{"uri":"Small.bin","byteLength":76},{"uri":"Large.bin","byteLength":76}],
        "bufferViews":[{"buffer":0,"byteLength":64,"byteStride":16},
                       {"buffer":1,"byteLength":64,"byteStride":16},
                       {"buffer":0,"byteOffset":64,"byteLength":12}],
        "accessors":[{"bufferView":0,"count":4,"componentType":5126,"type":"VEC3"},
                     {"bufferView":1,"count":4,"componentType":5126,"type":"VEC3"},
                     {"bufferView":2,"count":3,"componentType":5123,"type":"SCALAR"},
                     {"bufferView":2,"byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"}]})";
}

void identities() {
    for (bool duplicate : {false,true}) {
        Fixture f;
        auto small=shape(0);
        small.replace(48,4,4,'\0'); // Both left corners at x=0.
        write(f.root/"Small.bin",small);
        write(f.root/"Large.bin",shape(-6));
        write(f.original,paired(duplicate,false,false));
        f.options.selection.model=cosmic::scene::PrefabInfo{{std::byte{1}}, {std::byte{2}}, "Pair"};
        cc::Loader reader;
        const auto first=f.create();
        const auto recipe=read(f.recipe);
        const auto prefab=reader.readModel(f.recipe,*first,0).encode();
        check(recipe.contains("\"binding\""),"Numeric discovery did not persist bindings");
        const auto path=f.source/"Panel.gltf";
        const auto verify=[&](const cc::LibraryPtr& current) {
            check(current->mesh(1)->bounds.lower.x==0 && current->mesh(2)->bounds.lower.x==-6 &&
                  current->material(1)->data->cutoff==.2f && current->material(2)->data->cutoff==.8f &&
                  current->mesh(1)->materials==first->mesh(1)->materials &&
                  current->mesh(1)->data->indices==first->mesh(1)->data->indices &&
                  reader.readModel(f.recipe,*current,0).encode()==prefab && read(f.recipe)==recipe,
                  "Reordering glTF tables reassigned an ID, primitive or placement");
        };
        for (bool meshes : {false,true}) for (bool materials : {false,true}) {
            write(path,paired(duplicate,meshes,materials));
            verify(reader.open(f.recipe));
            const auto reused=reader.open(f.recipe,first);
            verify(reused);
            check(reused->stats().meshesReused==2 && reused->stats().materialsReused==2,
                  "Reordered tables changed conversion inputs");
        }
        // Reverse both tables and the underlying accessor declarations
        // in one export. Numeric primitive references alone would now
        // describe the wrong geometry even if the labels stayed equal.
        auto reordered=paired(duplicate,true,true);
        const auto swap=[&](std::string_view a,std::string_view b) {
            std::string mark="__pending__";
            while (reordered.contains(a)) reordered=change(reordered,a,mark);
            while (reordered.contains(b)) reordered=change(reordered,b,a);
            while (reordered.contains(mark)) reordered=change(reordered,mark,b);
        };
        swap(R"("POSITION":1)",R"("POSITION":0)");
        swap(R"("bufferView":1)",R"("bufferView":0)");
        write(path,reordered);
        verify(reader.open(f.recipe));
        swap(R"("buffer":1)",R"("buffer":0)");
        swap("Small.bin","Large.bin");
        write(path,reordered);
        verify(reader.open(f.recipe,first));
        write(path,change(paired(duplicate,true,true),"0.2","0.3"));
        check(reader.open(f.recipe)->material(1)->data->cutoff==.3f,
              "Changing a material in place broke the graph binding");
        write(path,change(paired(duplicate,true,true),R"("POSITION":1)",R"("POSITION":0)"));
        reject([&]{reader.open(f.recipe,first);});
        check(first->mesh(1)->bounds.lower.x==0,"A rejected remap changed the accepted library");
        write(path,paired(duplicate,false,false));
        auto legacy=recipe;
        while (true) {
            const auto key=legacy.find("\"binding\": \"");
            if (key==legacy.npos) break;
            const auto begin=legacy.rfind(',',key);
            legacy.erase(begin,key+std::string_view("\"binding\": \"").size()+65-begin);
        }
        write(f.recipe,legacy);
        const auto old=reader.open(f.recipe);
        check(old->mesh(1)->bounds.lower.x==0 && old->warnings().size()==1 &&
              old->warnings()[0].find("numeric selectors")!=std::string::npos,
              "A bare numeric selector changed meaning or lost its positional warning");
        write(f.recipe,change(recipe,R"("binding": ")",R"("binding": "x)"));
        reject([&]{reader.open(f.recipe);});
    }
}

void equivalentMeshes() {
    for (bool named:{false,true}) {
        Fixture f;
        const auto row=std::string(named ? R"({"name":"Copy",)" : "{")+
            R"("primitives":[)"+firstPart+","+secondPart+"]}";
        const auto unused=change(row,R"("primitives":)",R"("extras":{"spare":true},"primitives":)");
        const auto make=[&](bool reverse,const std::string& second) {
            std::string doc=model();
            const auto replace=doc.find(R"("scenes":)");
            const auto resources=doc.find(R"("materials":)");
            auto graph=std::string(R"("scenes":[{"nodes":[0,2]},{"nodes":[2]}],
                "nodes":[{"translation":[-4,0,0],"children":[1]},{"mesh":)")+(reverse ? "2" : "0")+
                R"(},{"translation":[8,0,0],"children":[3]},{"mesh":1}],
                "meshes":[)"+(reverse ? unused : row)+","+second+","+(reverse ? row : unused)+"],";
            doc.replace(replace,resources-replace,graph);
            return doc;
        };
        write(f.original,make(false,row));
        f.options.selection.model=cosmic::scene::PrefabInfo{{std::byte{1}}, {std::byte{2}}, "Copies"};
        cc::Loader reader;
        const auto first=f.create();
        const auto recipe=read(f.recipe);
        const auto prefab=reader.readModel(f.recipe,*first,0);
        auto objects=prefab.objects();
        check(first->meshes().size()==1 && first->models()[0].meshes==1 && objects.size()==5 &&
              objects[3].mesh && objects[4].mesh && objects[3].mesh->asset==1 && objects[4].mesh->asset==1 &&
              objects[3].transform.parent==objects[1].transform.id && objects[1].transform.local[3].x==-4 &&
              objects[4].transform.parent==objects[2].transform.id && objects[2].transform.local[3].x==8 &&
              recipe.contains(R"("binding": ")") &&
              !first->approximate(),"Identical source declarations did not keep separate placements of one asset");
        const auto path=f.source/"Panel.gltf";
        write(path,make(true,row));
        for (const auto& current:{reader.open(f.recipe),reader.open(f.recipe,first)})
            check(current->mesh(1)->origin.inputs==first->mesh(1)->origin.inputs &&
                  reader.readModel(f.recipe,*current,0).encode()==prefab.encode(),
                  "Reordering identical source meshes changed their placement or cooked geometry");
        // The extra field does not affect the mesh graph key. Exact source
        // equality must be verified independently on import and reopen.
        const auto divergent=make(false,unused);
        write(path,divergent);
        reject([&]{reader.open(f.recipe);});
        reject([&]{reader.open(f.recipe,first);});
        write(path,make(false,change(row,R"("indices":3)",R"("indices":2)")));
        reject([&]{reader.open(f.recipe,first);});
        check(read(f.recipe)==recipe && first->models()[0].objects==5,"A rejected split altered the old model");
        Fixture split;
        write(split.original,divergent);
        split.options.selection.model=f.options.selection.model;
        const auto distinct=split.create();
        const auto placements=reader.readModel(split.recipe,*distinct,0).encode();
        check(distinct->meshes().size()==2,"Distinct declarations were merged by their identical appearance");
        write(split.source/"Panel.gltf",make(true,unused));
        const auto reordered=reader.open(split.recipe,distinct);
        check(reader.readModel(split.recipe,*reordered,0).encode()==placements,
              "A source table permutation changed ordered mesh placements");

        write(path,make(false,row));
        auto legacy=recipe;
        const auto key=legacy.find(R"("binding": ")");
        const auto begin=legacy.rfind(',',key);
        legacy.erase(begin,key+std::string_view(R"("binding": ")").size()+65-begin);
        write(f.recipe,legacy);
        const auto old=reader.open(f.recipe);
        check(reader.readModel(f.recipe,*old,0).objects().size()==3,
              "A legacy positional selector unexpectedly expanded into an alias group");

        Fixture single;
        auto secondScene=make(false,row);
        if (named) {
            secondScene=change(secondScene,unused,change(unused,"Copy","Spare"));
            single.options.selection.meshes={"Copy"};
        }
        write(single.original,secondScene);
        single.options.selection.model=f.options.selection.model;
        single.options.selection.scene=1;
        const auto isolated=single.create();
        check(reader.readModel(single.recipe,*reader.open(single.recipe,isolated),0).objects().size()==3,
              "A selected scene containing only a later alias lost its placement");

        // Even if two equivalent declarations survive a three-way split,
        // the old shared ID cannot be assigned to that smaller group.
        Fixture triple;
        auto three=change(make(false,row),R"("nodes":[0,2])",R"("nodes":[0,2,4])");
        three=change(three,R"({"mesh":1}])",R"({"mesh":1},{"mesh":2}])");
        write(triple.original,change(three,unused,row));
        triple.options.selection.model=f.options.selection.model;
        auto group=triple.create();
        check(group->meshes().size()==1 && group->models()[0].objects==6,"Incorrect three-way mesh alias");
        write(triple.source/"Panel.gltf",change(three,unused,change(row,R"("material":0)",R"("material":1)")));
        reject([&]{reader.open(triple.recipe,group);});
    }
}

void tiedMeshes() {
    for (bool placed:{false,true}) {
        Fixture f;
        write(f.root/"Small.bin",shape());
        f.options.selection.model=cosmic::scene::PrefabInfo{{std::byte{1}}, {std::byte{2}}, "Shared"};
        const auto make=[&](bool reverse) {
            auto doc=paired(true,reverse,reverse);
            while (doc.contains(R"("POSITION":1)")) doc=change(doc,R"("POSITION":1)",R"("POSITION":0)");
            if (placed) {
                doc=change(doc,R"("nodes":[{"mesh":)",R"("nodes":[{"translation":[5,0,0],"mesh":)");
            } else {
                // Change only the first logical mesh's slot assignment.
                const auto second=doc.rfind(R"("indices":3,"material":)");
                const auto first=doc.find(R"("indices":3,"material":)");
                doc.at((reverse ? second : first)+std::string_view(R"("indices":3,"material":)").size())=
                    reverse ? '1' : '0';
            }
            return doc;
        };
        write(f.original,make(false));
        cc::Loader reader;
        const auto first=f.create();
        const auto placement=reader.readModel(f.recipe,*first,0).encode();
        write(f.source/"Panel.gltf",make(true));
        for (const auto& current:{reader.open(f.recipe),reader.open(f.recipe,first)})
            check(current->mesh(1)->materials==first->mesh(1)->materials &&
                  current->mesh(2)->materials==first->mesh(2)->materials &&
                  current->material(1)->data->cutoff==first->material(1)->data->cutoff &&
                  reader.readModel(f.recipe,*current,0).encode()==placement,
                  "Shared-accessor models lost the placement or slot evidence for an anonymous binding");
    }
}

void tiedMaterials() {
    Fixture f;
    write(f.root/"Red.png",image(red));
    auto pair=[](bool reverse) {
        auto doc=change(model(),R"("indices":3,"material":1)",R"("indices":2,"material":1)");
        const auto first=doc.find(R"("materials":[)");
        auto rows=std::string(R"("materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}},
            {"pbrMetallicRoughness":{"baseColorTexture":{"index":1}}}],
            "textures":[{"source":0},{"source":1}],"images":[)");
        rows+=reverse ? R"({"uri":"Red.png"},{"uri":"Tex%20%C3%A9.png"}],)" :
                        R"({"uri":"Tex%20%C3%A9.png"},{"uri":"Red.png"}],)";
        doc.replace(first,doc.find(R"("buffers":[)")-first,rows);
        if (reverse) {
            doc=change(doc,R"("material":1)",R"("material":2)");
            doc=change(doc,R"("material":0)",R"("material":1)");
            doc=change(doc,R"("material":2)",R"("material":0)");
        }
        return doc;
    };
    write(f.original,pair(false));
    auto before=f.create();
    const auto path=f.source/"Panel.gltf";
    write(path,pair(true));
    auto after=cc::Library::open(f.recipe);
    check(after->material(1)->data->color==before->material(1)->data->color &&
          after->material(2)->data->color==before->material(2)->data->color &&
          after->material(1)->data->color!=after->material(2)->data->color,
          "Equal primitive roles silently reassigned reordered image and material IDs");
    write(path,change(pair(true),"Red.png","Tex%20%C3%A9.png"));
    reject([&]{ cc::Library::open(f.recipe,after); });

    Fixture same;
    write(same.original,change(pair(false),"Red.png","Tex%20%C3%A9.png"));
    const auto both=same.create();
    check(both->materials().size()==2 && both->mesh(1)->materials==before->mesh(1)->materials &&
          both->material(1)->data->color==both->material(2)->data->color,
          "Identical unnamed materials lost independent slot assignments");
    write(same.source/"Red.png",image(red));
    write(same.source/"Panel.gltf",pair(true));
    for (const auto& changed:{cc::Library::open(same.recipe),cc::Library::open(same.recipe,both)})
        check(changed->mesh(1)->materials==both->mesh(1)->materials &&
              changed->material(1)->data->color==before->material(1)->data->color &&
              changed->material(2)->data->color==before->material(2)->data->color,
              "Editing a formerly identical material rebound its sibling after table reordering");
}

void dependencies() {
    Fixture f;
    write(f.original,change(model(),R"("byteLength":76}])",R"("byteLength":76},{"uri":"Unused.bin","byteLength":1}])"));
    auto imported=f.create();
    const auto recipe=read(f.recipe);
    check(recipe.contains("\"dependencies\"") && recipe.contains("\"Shape.bin\"") &&
          recipe.contains("\"Tex é.png\"") && !recipe.contains("Unused.bin"),
          "Recipe did not record exactly the selected, URI-decoded sidecars");
#if defined(_WIN32)
    const auto stamp=recipe.find("\"dependencySourceSha256\": \"");
    check(stamp!=std::string::npos,"Missing source document dependency stamp");
    const auto digest=recipe.substr(stamp+std::string_view("\"dependencySourceSha256\": \"").size(),64);
    check(digest.size()==64 && digest.find_first_not_of("0123456789abcdef")==digest.npos,"Invalid source digest");
#endif
    cc::Loader loader;
    const auto second=f.directory/"Added.json";
    write(f.source/"Other.gltf",model());
    loader.addSource(f.recipe,"Source/Other.gltf",second,{},imported);
    const auto rewritten=read(second);
    check(rewritten.find("\"dependencies\"")!=rewritten.rfind("\"dependencies\"") &&
          cc::Library::open(second)->materials().size()==4,"Lost source manifests on append");
#if defined(_WIN32)
    check(rewritten.contains(digest),"Rewriting the recipe changed the stamp for a previous source");
    write(f.recipe,change(recipe,digest,"abcd"));
    reject([&]{ cc::Library::open(f.recipe); });
#endif
    for (auto invalid : {"../../Elsewhere.bin","Tex é.png","https://example.test/shape"}) {
        write(f.recipe,change(recipe,"Shape.bin",invalid));
        reject([&]{ cc::Library::open(f.recipe); });
    }
}

std::string workflows(bool required) {
    auto doc=change(model(),R"("asset":)",required ?
        R"("extensionsRequired":["KHR_materials_pbrSpecularGlossiness"],"extensionsUsed":["KHR_materials_pbrSpecularGlossiness"],"asset":)" :
        R"("extensionsUsed":["KHR_materials_pbrSpecularGlossiness"],"asset":)");
    doc=change(doc,R"("name":"Tile",)",R"("name":"Tile",
        "extensions":{"KHR_materials_pbrSpecularGlossiness":{
            "diffuseFactor":[0,0,0,0.5],"glossinessFactor":0.5,
            "diffuseTexture":{"index":3},"specularGlossinessTexture":{"index":0}}},)");
    doc=change(doc,R"("name":"Gold",)",R"("name":"Gold",
        "extensions":{"KHR_materials_pbrSpecularGlossiness":{
            "diffuseFactor":[1,0.5,0,1],"specularFactor":[0.04,0.04,0.04],"glossinessFactor":0.75}},)");
    doc=change(doc,R"({"source":2}])",R"({"source":2},{"source":3}])");
    return change(doc,R"(Jggg=="}],)",R"(Jggg=="},{"uri":"Diffuse.png"}],)");
}

void separateWorkflowFilters() {
    using Sampler=cosmic::TextureSampler;
    const Sampler nearest{Sampler::Edge::Repeat,Sampler::Edge::Repeat,true,Sampler::Min::Nearest};
    for (bool required : {false,true}) {
        Fixture f;
        write(f.root/"Diffuse.png",image(red));
        auto mixed=change(workflows(required),R"("textures":[{"source":0})",R"(
            "samplers":[{"magFilter":9729,"minFilter":9987},{"magFilter":9728,"minFilter":9728}],
            "textures":[{"source":0,"sampler":1})");
        mixed=change(mixed,R"({"source":3})",R"({"source":3,"sampler":0})");
        write(f.original,mixed);
        auto first=f.create();
        const auto& original=*first->material(1);
        const auto& paint=*original.data;
        check(!first->approximate() && paint.sampling.color==Sampler{} && paint.sampling.surface==nearest &&
              paint.color[0]==0 && paint.color[3]==128 && paint.surface[2]==191 && paint.surface[3]==0 &&
              paint.reflectance.size()==paint.color.size() && paint.reflectance[0]==100,
              "Mixed diffuse and specular filters changed the workflow conversion");
        const auto index=f.root/"Game.cindex";
        cc::StreamPack::saveNew(*first,f.pack,index);
        auto cooked=cc::Library::open(f.pack);
        auto stream=cc::StreamPack::open(f.pack,index,first->stats().payloadBytes);
        auto selected=stream.prepare(cosmic::scene::Document::load(f.scene));
        for (const auto& layer:{cooked->material(1)->data,selected->materials()[0].data})
            check(layer->sampling==paint.sampling && layer->color==paint.color && layer->surface==paint.surface &&
                  layer->reflectance==paint.reflectance,
                  "Packed material lost independent filtering");
        const auto source=f.source/"Panel.gltf";
        write(source,change(mixed,R"({"source":0,"sampler":1})",R"({"source":0,"sampler":0})"));
        const auto edited=cc::Library::open(f.recipe,first);
        const auto& next=*edited->material(1);
        check(next.data->sampling.surface==Sampler{} && next.channels[0]!=original.channels[0] &&
              next.channels[1]!=original.channels[1],"Changed specular filter left stale cached channels");
        const auto clamp=change(mixed,R"("magFilter":9728)",R"("wrapS":33071,"magFilter":9728)");
        write(source,clamp);
        auto edges=cc::Library::open(f.recipe,edited);
        check(edges->material(1)->data->sampling.surface.s()==Sampler::Edge::Clamp &&
              edges->material(1)->data->sampling.color.s()==Sampler::Edge::Repeat,
              "Mixed wrapping was lost");
        const auto offset=change(mixed,R"("specularGlossinessTexture":{"index":0})",
            R"("specularGlossinessTexture":{"index":0,"extensions":{"KHR_texture_transform":{"offset":[0.5,0]}}})");
        write(source,offset);
        const auto shifted=cc::Library::open(f.recipe,edges);
        const auto& layer=*shifted->material(1)->data;
        const auto& v=shifted->mesh(1)->data->vertices.front();
        check(layer.sampling.surface.secondary() && !layer.sampling.color.secondary() &&
              !layer.sampling.normal.secondary() && v.uv1.x==v.uv.x+.5f && layer.reflectance==paint.reflectance,
              "Independent specular transform did not reach geometry");
    }
}

void specGloss() {
    for (bool required : {false,true}) {
        Fixture f;
        const auto doc=workflows(required);
        write(f.root/"Diffuse.png",image(red));
        write(f.original,doc);
        auto first=f.create();
        const auto& metal=*first->material(1)->data;
        const auto& diffuse=*first->material(2)->data;
        check(metal.reflectance.size()==metal.color.size() && metal.color[0]==0 && metal.color[3]==128 &&
              metal.reflectance[0]==100 && metal.reflectance[1]==180 && metal.reflectance[2]==200 &&
              metal.surface[2]==191 && metal.surface[3]==0 && metal.cutoff==.2f,
              "Incorrect specular texture channels, alpha, glossiness or material fallback");
        check(diffuse.color[0]==255 && diffuse.color[1]==188 && diffuse.color[2]==0 &&
              diffuse.reflectance.size()==diffuse.color.size() && diffuse.reflectance[1]==56 &&
              diffuse.surface[2]==64 && diffuse.surface[3]==0,"Incorrect dielectric conversion");
        check(!first->approximate() && first->warnings().size()==2 &&
              first->warnings()[0].find("specular-glossiness")!=std::string::npos,
              "Missing workflow conversion disclosure");
        check(first->material(1)->origin.files.size()==3 && first->stats().imagesDecoded==3,
              "Missed a workflow dependency or decoded the unused fallback");
        first->saveNew(f.pack);
        auto packed=cc::Library::open(f.pack);
        check(packed->material(1)->data->reflectance==metal.reflectance &&
              packed->material(1)->data->color==metal.color && packed->material(1)->data->surface==metal.surface &&
              packed->warnings().size()==first->warnings().size(),"Lost material conversion during cook");
        write(f.source/f.texture,image(red));
        const auto edit=cc::Library::open(f.recipe,first);
        const auto& layer=*edit->material(1);
        check(layer.data->reflectance[0]==212 && layer.data->surface[2]==128 && layer.data->surface[0]==metal.surface[0] &&
              layer.channels[0]!=first->material(1)->channels[0] && layer.channels[1]!=first->material(1)->channels[1] &&
              layer.channels[2]==first->material(1)->channels[2],"Specular edit left stale color or surface data");
        write(f.source/"Diffuse.png",image(blue));
        auto alpha=cc::Library::open(f.recipe,edit);
        check(alpha->material(1)->data->color[3]==64 && alpha->material(1)->channels[1]!=layer.channels[1],
              "Diffuse edit did not refresh both workflow channels");
        for (auto invalid : {change(doc,"[0.04,0.04,0.04]","[0.04,0.04]"),
                 change(doc,"[0.04,0.04,0.04]","[0.04,1.01,0.04]"),
                 change(doc,R"("glossinessFactor":0.5)",R"("glossinessFactor":false)"),
                 change(doc,R"("index":3)",R"("index":1234)")}) {
            write(f.source/"Panel.gltf",invalid);
            reject([&]{ cc::Library::open(f.recipe,alpha); });
        }
    }
}
} // namespace

void compressedMeshes();
void contentWorkflows() {
    snapshotStorage();
    dependencies();
    unlitMaterials();
    surfaceLighting();
    imageBasedLighting();
    imageLightWithoutGeometry();
    projectedLightAndSky();
    texturePrograms();
    independentMaps();
    vertexPaint();
    staticMorphs();
    compressedFallbacks();
    compressedMeshes();
    sharedGeometryBudget();
    sharedPixelBudget();
    primitiveLists();
    namedVertexChannels();
    namedFinishes();
    bakedVariantCoordinates();
    instancing();
    instanceAttributes();
    nativeMaterialPack();
    opticalMaterials();
    localCoordinates();
    retroreflectiveMaterials();
    scatteringMaterials();
    sparseMaterialBindings();
    conversionDiagnostics();
    defaultMaterial();
    staticDiagnostics();
    topology();
    collapsedFaces();
    quantization();
    identities();
    equivalentMeshes();
    tiedMeshes();
    tiedMaterials();
    specGloss();
    separateWorkflowFilters();
    std::cout << "Specular-glossiness conversions and reimport passed\n";
}
