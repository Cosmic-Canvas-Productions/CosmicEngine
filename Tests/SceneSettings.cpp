#include "SceneFixture.hpp"
#include <Scene/SceneFile.hpp>

#include <iostream>
#include <limits>
#include <string>

namespace {
using namespace scene_test;

Document read(std::string_view block, unsigned version=4) {
    return Document::decode(std::string(R"({"cosmicScene":)")+std::to_string(version)+
        R"(,"lastId":"0","physics":)"+std::string(block)+R"(,"objects":[]})");
}

void files() {
    const PhysicsSettings defaults(physicsDefaults());
    auto plain = Document{}.encode();
    std::erase(plain,' ');
    check(plain.contains(R"("cosmicScene":1)") && !plain.contains("physics"),"Implicit defaults changed legacy files");
    auto empty=read("{}");
    check(empty.physics==defaults && Document::decode(empty.encode()).physics==defaults,"Lost ownership of defaults");
    auto special = physicsDefaults();
    special.gravity={1.25f,0,-0.000125f};
    special.workers=4;
    special.steps=8;
    special.maxPairs=87654;
    special.maxConstraints=2049;
    special.maxEvents=512;
    special.scratchBytes=12345678;
    special.maxCommands=8000;
    const auto source = read(R"({"gravity":[1.25,0,-0.000125],"workers":4,"substeps":8,"maxPairs":87654,)"
                             R"("maxConstraints":2049,"maxContactEvents":512,"scratchBytes":12345678,"maxCommands":8000})");
    const auto encoded=source.encode();
    check(source.physics==PhysicsSettings(special) && Document::decode(encoded).encode()==encoded,
          "Configuration round trip failed");
    for (unsigned v=1; v<4; ++v) reject<std::exception>([&]{ (void)read("{}",v); });
    for (const char* json : {
        "null", "false", "0", "[]", R"({"extra":1})", R"({"workers":1,"workers":2})",
        R"({"gravity":null})", R"({"gravity":"0"})", R"({"gravity":[1,2]})",
        R"({"gravity":[1,2,3,4]})", R"({"gravity":[1,false,3]})", R"({"gravity":[-10001,0,0]})",
        R"({"workers":-1})", R"({"workers":1.0})", R"({"workers":0})", R"({"workers":17})",
        R"({"workers":4294967297})", R"({"substeps":null})", R"({"substeps":0})", R"({"substeps":9})",
        R"({"maxPairs":63})", R"({"maxPairs":1048577})", R"({"maxConstraints":63})",
        R"({"maxConstraints":262145})", R"({"maxContactEvents":0})", R"({"maxContactEvents":1048577})",
        R"({"scratchBytes":1023})", R"({"scratchBytes":536870913})", R"({"maxCommands":0})",
        R"({"maxCommands":524289})"
    }) reject<std::exception>([&]{ (void)read(json); });
    special.gravity.y=std::numeric_limits<float>::quiet_NaN();
    reject<std::invalid_argument>([&]{ (void)PhysicsSettings(special); });
    special.gravity.y=-std::numeric_limits<float>::infinity();
    reject<std::invalid_argument>([&]{ (void)PhysicsSettings(special); });
    (void)read(R"({"gravity":[10000,-10000,0],"workers":16,"substeps":8,"maxPairs":1048576,)"
               R"("maxConstraints":262144,"maxContactEvents":1048576,"scratchBytes":536870912,"maxCommands":524288})");
    (void)read(R"({"maxPairs":64,"maxConstraints":64,"maxContactEvents":1,"scratchBytes":1024,"maxCommands":1})");
}

void edits() {
    const auto value=read(R"({"gravity":[0,-1.62,0],"substeps":2})").physics;
    Session live(example());
    live.select(live.revision(),live.world().find(2));
    const auto saved=live.documentState();
    const auto initial=live.revision();
    const auto components=live.componentRevision();
    const auto outline=live.outlineRevision();
    live.setPhysics(initial,std::nullopt);
    check(live.revision()==initial && !live.canUndo(),"Clearing absent settings created history");
    live.setPhysics(initial,value);
    const auto committed=live.revision();
    const auto dirty=live.documentState();
    const auto cost=live.historyBytes();
    reject([&]{live.setPhysics(initial,{});});
    live.setPhysics(committed,value);
    check(live.revision()==committed && dirty!=saved && cost && cost==live.historyBytes() &&
          live.document().physics==value && live.selection()==2 && live.componentRevision()==components &&
          live.outlineRevision()==outline,"Unexpected settings edit effects");
    live.undo(live.revision());
    check(!live.document().physics && live.canRedo() && live.documentState()==saved,"Undo settings");
    live.redo(live.revision());
    check(live.document().physics==value && live.documentState()==dirty,"Redo settings");
    live.setPhysics(live.revision(),{});
    check(!live.document().physics && !live.document().encode().contains("physics"),"Remove settings");
    live.undo(live.revision());
    live.enterPlay(live.revision());
    reject([&]{live.setPhysics(live.revision(),{});});
    SceneCopy inPlay(live);
    check(inPlay.append(live) && Document::decode(inPlay.encode()).physics==value && !live.snapshot().physics,
          "Authored copy or render snapshot kept the wrong settings");
    live.leavePlay(live.revision());
    check(live.document().physics==value && live.canRedo(),"Play changed settings or history");
    live.setPhysics(live.revision(),PhysicsSettings(physicsDefaults()));
    check(!live.canRedo() && live.document().physics!=value,"History branch retained abandoned settings");
    Session tiny({},1);
    reject<std::length_error>([&]{tiny.setPhysics(tiny.revision(),value);});
    check(!tiny.document().physics && !tiny.canUndo() && tiny.historyBytes()==0,"Over-budget settings retained");
    Session blank(Document{});
    blank.setPhysics(blank.revision(),value);
    SceneCopy noObjects(blank);
    check(noObjects.complete() && Document::decode(noObjects.encode()).physics==value,"Empty scene dropped settings");
}

void lighting() {
    auto decode=[](std::string_view value,unsigned version=5) {
        return Document::decode(std::string(R"({"cosmicScene":)")+std::to_string(version)+
            R"(,"lastId":"0","environment":)"+std::string(value)+R"(,"objects":[]})");
    };
    check(!Document::decode(example().encode()).environment && decode("{}").environment==EnvironmentSettings{},
          "Legacy or explicit daylight defaults changed");
    for (unsigned v=1;v<5;++v) reject<std::invalid_argument>([&]{ (void)decode("{}",v); });
    for (const char* json : {
        "null", "false", "[]", R"({"sun":10})", R"({"ev100":9,"ev100":8})", R"({"sunDirection":[0,0,0]})",
        R"({"skyTint":[1,1]})", R"({"skyTint":[1,-0.01,0]})", R"({"sunColor":[0,0,0]})",
        R"({"sunLux":-1})", R"({"skyLux":1000001})", R"({"sunRadius":0})", R"({"skyRotation":"north"})",
        R"({"ev100":31})", R"({"whiteBalance":1})", R"({"tint":1.1})", R"({"emissionScale":-1})",
        R"({"bloom":-1})", R"({"bloomAngle":11})", R"({"vignette":2})", R"({"sharpness":2})",
        R"({"toneMap":1})", R"({"toneMap":"custom"})", R"({"skyModel":"sky"})", R"({"metering":"off"})",
        R"({"skyModel":"atmosphere","skyModel":"panorama"})", R"({"sourceLux":1000001})",
        R"({"aerosol":-1})", R"({"ozone":1001})", R"({"cloudCoverage":1.1})", R"({"cloudBase":0})",
        R"({"cloudDepth":9000})", R"({"cloudDensity":0.21})", R"({"windZ":-101})", R"({"windX":101})",
        R"({"fogDensity":11})", R"({"fogBase":10001})", R"({"fogFalloff":-1})", R"({"fogRadius":151})",
        R"({"fogAnisotropy":-0.96})", R"({"fogColor":[1,1.1,1]})", R"({"fogCenter":[0,-100001,0]})",
        R"({"wetness":-1})", R"({"pooling":2})", R"({"compensation":17})", R"({"minEV":4,"maxEV":3})",
        R"({"speedUp":0})", R"({"speedDown":101})", R"({"localExposure":1.01})", R"({"focusDistance":0})",
        R"({"apertureRadius":0.11})", R"({"shutter":-1})", R"({"shutter":0.3,"shutter":0.7})"
    }) reject<std::invalid_argument>([&]{ (void)decode(json); });
    const auto extended=decode(R"({"panorama":"18446744073709551615","framePass":"713","shadowDistance":420,)"
        R"("indirectDistance":33,"cloudShadowDistance":750,"rayDistance":950,"fogRadius":850,)"
        R"("textureMiB":170,"textureUploadKiB":512,"residentTextureSide":64})",7);
    check(extended.environment->panorama==UINT64_MAX && extended.environment->framePass==713 &&
          extended.environment->textureMiB==170 && extended.environment->fogRadius==850 &&
          Document::decode(extended.encode()).environment==extended.environment,
          "Extended environment assets, coverage and texture budgets did not round-trip");
    const auto full=decode(R"({"residentTextureSide":8192})",7);
    check(full.environment->residentTextureSide==8192 &&
          Document::decode(full.encode()).environment==full.environment,"8K resident texture setting changed");
    for (const char* json:{R"({"textureMiB":-1})",R"({"residentTextureSide":8193})",R"({"textureUploadKiB":1.5})",
            R"({"shadowDistance":-1})",R"({"panorama":1})",R"({"framePass":"abc"})"})
        reject<std::invalid_argument>([&]{ (void)decode(json,7); });
    reject<std::invalid_argument>([&]{ (void)decode(R"({"panorama":"54"})",6); });
    const auto doc=decode(R"({"sunDirection":[0.5,0.2,-1],"sunColor":[1,0.8,0.5],"skyTint":[0.6,0.7,1],)"
                          R"("sunLux":10240,"skyLux":1310,"skyRotation":0.8,"sunRadius":0.04,"emissionScale":2,)"
                          R"("ev100":10.25,"whiteBalance":5000,"tint":-0.1,"bloom":0.075,"bloomAngle":1.5,)"
                          R"("vignette":0.15,"sharpness":0.6,"toneMap":"agx","skyModel":"atmosphere",)"
                          R"("sourceLux":95000,"aerosol":2,"ozone":221,"cloudCoverage":0.62,"cloudBase":1280,)"
                          R"("cloudDepth":910,"cloudDensity":0.013,"windX":10,"windZ":-4,"fogDensity":0.003,)"
                          R"("fogBase":1,"fogFalloff":0.3,"fogRadius":41,"fogAnisotropy":0.8,)"
                          R"("fogColor":[0.7,0.9,1],"fogCenter":[3,1,-1],"wetness":0.9,"pooling":0.5,)"
                          R"("metering":"auto","compensation":-1,"minEV":2,"maxEV":14,"speedUp":5,"speedDown":2,)"
                          R"("localExposure":0.3,"focusDistance":3,"apertureRadius":0.003,"shutter":0.5})");
    const auto settings=*doc.environment;
    check(settings.toneMap==DisplayCurve::AgX && settings.ev100==10.25f && settings.sunColor.z==.5f &&
          settings.skyModel==SkyModel::Atmosphere && settings.metering==MeterMode::Automatic &&
          settings.cloudCoverage==.62f && settings.fogCenter.z==-1 && settings.shutter==.5f &&
          Document::decode(doc.encode()).environment==settings,"Lighting round trip");
    auto invalid=doc;
    invalid.environment->bloom=std::numeric_limits<float>::quiet_NaN();
    reject<std::invalid_argument>([&]{ (void)invalid.encode(); });
    Session live(example());
    live.select(live.revision(),live.world().find(2));
    const auto original=live.document().encode();
    const auto clean=live.documentState(),components=live.componentRevision(),outline=live.outlineRevision();
    const auto before=live.revision();
    live.setEnvironment(before,{});
    reject<std::invalid_argument>([&]{live.setEnvironment(before,invalid.environment);});
    check(!live.canUndo() && live.revision()==before,"Empty or rejected lighting edit changed history");
    live.setEnvironment(before,settings);
    const auto stamp=live.revision();
    const auto dirty=live.documentState();
    reject([&]{live.setEnvironment(before,{});});
    live.setEnvironment(stamp,settings);
    check(live.revision()==stamp && clean!=dirty && live.selection()==2 && live.componentRevision()==components &&
          live.outlineRevision()==outline && live.historyBytes(),"Lighting edit changed unrelated components");
    live.undo(stamp);
    check(live.document().encode()==original && live.documentState()==clean,"Undo failed to restore legacy bytes");
    live.redo(live.revision());
    check(live.document().environment==settings && live.documentState()==dirty,"Redo lost scene lighting");
    live.enterPlay(live.revision());
    reject([&]{live.setEnvironment(live.revision(),{});});
    SceneCopy inPlay(live);
    check(inPlay.append(live) && Document::decode(inPlay.encode()).environment==settings &&
          live.snapshot().environment==settings,"Play or capture dropped lighting");
    live.leavePlay(live.revision());
    live.setEnvironment(live.revision(),{});
    check(live.document().encode()==original,"Clearing lighting forced a file upgrade");
    Session tiny({},1);
    reject<std::length_error>([&]{tiny.setEnvironment(tiny.revision(),settings);});
    check(!tiny.document().environment && !tiny.canUndo(),"Over-budget lighting edit was applied");
}

void spotlights() {
    auto doc=example();
    const auto legacy=doc.encode();
    auto& lamp=*doc.objects.back().light;
    lamp.innerRadians=.18f;
    lamp.outerRadians=.47f;
    lamp.moving=true;
    const auto encoded=doc.encode();
    check(Document::decode(encoded).objects.back().light==lamp,"Spotlight profile did not round trip");
    auto stale=encoded;
    std::erase(stale,' ');
    constexpr std::string_view version=R"("cosmicScene":5)";
    const auto at=stale.find(version);
    check(at!=std::string::npos,"Spotlight file omitted the scene version");
    stale[at+version.size()-1]='4';
    reject([&]{(void)Document::decode(stale);});
    lamp.emission.cone=true;
    lamp.emission.falloff={.25f,.2f,1.f,4.f,5.f,true,false};
    for (auto [inner,outer]:{std::pair{0.f,0.f},std::pair{.2f,.2f},std::pair{.3f,1.6f},std::pair{2.f,3.f},
                           std::pair{3.1414f,3.1415f}}) {
        lamp.innerRadians=inner;
        lamp.outerRadians=outer;
        check(Document::decode(doc.encode()).objects.back().light==lamp,"Beam or light falloff changed");
    }
    lamp.emission.falloff.farEnd=-1;
    reject([&]{(void)doc.encode();});
    lamp.emission={};
    for (auto [inner,outer] : {std::pair{.01f,0.f},std::pair{.3f,.2f},
                              std::pair{-.1f,.2f},std::pair{0.f,3.15f},std::pair{0.f,1e-30f}}) {
        lamp.innerRadians=inner;
        lamp.outerRadians=outer;
        reject([&]{(void)doc.encode();});
    }
    lamp.innerRadians=lamp.outerRadians=0;
    check(Document::decode(doc.encode()).objects.back().light==lamp,"Moving sphere lost its flag");
    lamp.moving=false;
    check(doc.encode()==legacy,"Returning to a sphere rewrote a legacy scene");
}

void paging() {
    auto doc=read(R"({"gravity":[0,-0.00001,0],"workers":4,"substeps":7,"maxPairs":2048})");
    auto& env=doc.environment.emplace();
    env.sunLux=8700;
    env.skyModel=SkyModel::Atmosphere;
    env.cloudCoverage=.9f;
    env.metering=MeterMode::Automatic;
    env.fogDensity=.012f;
    doc.lastId=4099;
    for (ObjectId i=1;i<=doc.lastId;++i) doc.objects.push_back({{i,0,pose(float(i))},"Crate"});
    doc.objects[3000].body=BodyComponent(bodyDefaults(COSMIC_DYNAMIC,COSMIC_SPHERE,{.25f,0,0}));
    const auto encoded=doc.encode();
    auto again=Document::decode(encoded);
    check(again.physics==doc.physics && again.environment==doc.environment && again.encode()==encoded && again.objects[3000].body,
          "Large document omitted settings");
    Session live(std::move(again));
    SceneCopy complete(live);
    while (!complete.append(live)) {}
    SceneCopy interrupted(live);
    check(!interrupted.append(live),"Scene copy finished too early");
    live.setPhysics(live.revision(),{});
    live.setEnvironment(live.revision(),{});
    reject([&]{(void)interrupted.append(live);});
    reject([&]{(void)interrupted.encode();});
    check(complete.encode()==encoded,"Completed copy changed with owner");
    SceneLoad restore(live,live.revision());
    restore.prepare(complete.encode(),std::nullopt);
    check(!live.document().physics && restore.document().physics==doc.physics,"Preparation changed active settings");
    restore.commit(live);
    check(live.document().physics==doc.physics && live.document().environment==doc.environment &&
          live.bodyCount()==1 && !live.canUndo(),"Lost settings during load");
    SceneLoad bad(live,live.revision());
    reject<std::exception>([&]{bad.prepare(R"({"cosmicScene":4,"lastId":"0","physics":null,"objects":[]})",std::nullopt);});
    check(live.document().physics==doc.physics && live.bodyCount()==1,"Bad settings replaced valid scene");
}
} // namespace

int main() {
    try {
        files();
        edits();
        lighting();
        spotlights();
        paging();
        std::cout << "Scene lighting and physics, legacy files, ownership, paging, play, edits and history passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
