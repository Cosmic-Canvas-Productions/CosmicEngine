// Independently evaluate FBX attributes against the light list actually
// published to renderers. No rendering, DCC installation or network needed.
#include <Content/CharacterScene.hpp>
#include <Content/LevelAssets.hpp>
#include <Scene/Session.hpp>
#include <ufbx.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <memory>
#include <numbers>
#include <set>
#include <stdexcept>

namespace {
namespace cc=cosmic::content;
namespace sc=cosmic::scene;
namespace fs=std::filesystem;
using Scene=std::unique_ptr<ufbx_scene,decltype(&ufbx_free_scene)>;

void require(bool ok,const char* message) {
    if (!ok) throw std::runtime_error(message);
}

Scene reference(const fs::path& path) {
    std::ifstream file(path,std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(file),{}};
    require(!bytes.empty(),"Missing reference FBX");
    ufbx_load_opts options{};
    options.target_unit_meters=1;
    options.target_axes=ufbx_axes_right_handed_y_up;
    options.target_light_axes=ufbx_axes_right_handed_y_up;
    options.space_conversion=UFBX_SPACE_CONVERSION_ADJUST_TRANSFORMS;
    Scene result(ufbx_load_memory(bytes.data(),bytes.size(),&options,nullptr),ufbx_free_scene);
    require(result && result->anim_stacks.count==1,"Missing light animation");
    return result;
}

void compare(const ufbx_scene& source,const sc::Session& session,cc::CharacterScene& cast,
             const std::vector<cc::CharacterFrame>& rest) {
    using namespace cosmic;
    constexpr double radians=std::numbers::pi/360;
    const auto* take=source.anim_stacks.data[0]->anim;
    const auto geometry=cast.geometry();
    const auto hasProjection=std::ranges::any_of(session.document().objects,[](const auto& entry) {
        return entry.light && entry.light->projectionMaterial;
    });
    require(geometry.backgroundOnly && geometry.vertices.empty() && geometry.indices.empty(),
            "A projection introduced geometry into the light-only rig");
    if (hasProjection) {
        const auto& native=geometry.nativeTextures;
        require(native && native->layers.size()==1 && native->layers[0].images[0]==1 &&
                native->images.size()==1 && native->images[0].srgb,"Missing native projection upload");
        const auto& image=native->images[0];
        if (image.width==8192 && image.height==7) {
            std::vector<uint8_t> pixels(size_t(image.mipBytes()));
            image.decode(pixels);
            const auto corner=4*(8192*7-1);
            require(pixels[0]==0 && pixels[1]==216 && pixels[2]==0 && pixels[3]==255 &&
                    pixels[corner]==255 && pixels[corner+1]==0 && pixels[corner+2]==255 && pixels[corner+3]==255,
                    "Native projector upload changed bitmap orientation, detail or channels");
        }
    }
    auto frames=rest;
    std::set<ufbx_light_type> kinds;
    std::set<LightShape> areas;
    std::set<double> coneAngles;
    std::set<float> decayDistances,fogAmounts,leftAngles;
    std::set<std::array<float,3>> shadowColors;
    for (unsigned tick=0;tick<=360;++tick) {
        const double seconds=double(tick)/240;
        Scene posed(ufbx_evaluate_scene(&source,take,take->time_begin+seconds,nullptr,nullptr),ufbx_free_scene);
        require(bool(posed),"Reference light evaluation failed");
        for (auto& f:frames) {
            f.firstTick=tick;
            f.firstClip=0;
        }
        cast.sample(frames,240);
        const auto lights=cast.lights();
        const auto slots=cast.bindings().lightSlots();
        require(lights.size()==9 && lights.size()==slots.size(),"Lost a shared, disabled or static light");
        std::set<std::string> seen;
        for (size_t i=0;i<lights.size();++i) {
            const auto& name=session.document().objects[slots[i]].name;
            require(seen.insert(name).second,"Lost a distinct FBX attribute name");
            const auto* node=ufbx_find_node(posed.get(),name.c_str());
            const auto* attribute=ufbx_find_element(posed.get(),UFBX_ELEMENT_LIGHT,name.c_str());
            const auto* input=node ? node->light : attribute ? ufbx_as_light(attribute) : nullptr;
            require(input && input->instances.count,"Missing reference light");
            if (!node) node=input->instances.data[0];
            const auto& ref=*input;
            const auto& lamp=lights[i];
            const auto check=[&](const char* key,double actual,double expected) {
                if (std::abs(actual-expected)<=2e-6*std::max(1.,std::abs(expected))) return;
                std::cerr<<name<<" tick "<<tick<<" "<<key<<" expected "<<expected<<" got "<<actual<<'\n';
                throw std::runtime_error("Light property playback drifted from source");
            };
            for (int j=0;j<3;++j) check("intensity",lamp.intensity[j],ref.intensity*ref.color.v[j]);
            check("directional",lamp.directional,ref.type==UFBX_LIGHT_DIRECTIONAL);
            if (!lamp.directional || lamp.emission.falloff.decayStart>0)
                for (int j=0;j<3;++j) check("position",lamp.position[j],node->node_to_world.cols[3].v[j]);
            if (lamp.directional || lamp.spot.outer>0) {
                const auto d=ufbx_transform_direction(&node->node_to_world,ref.local_direction);
                const auto length=std::sqrt(d.x*d.x+d.y*d.y+d.z*d.z);
                for (int j=0;j<3;++j) check("direction",lamp.spot.direction[j],d.v[j]/length);
            } else require(lamp.spot.direction==SpotCone{}.direction,"Stale direction after light type change");
            if (ref.type==UFBX_LIGHT_SPOT) {
                check("beam",lamp.emission.cone,true);
                // ufbx reports zero for omitted angles. The SDK supplies a
                // 45-degree default when neither property is present.
                const auto absent=!ufbx_find_prop(&ref.props,"OuterAngle") && !ufbx_find_prop(&ref.props,"ConeAngle");
                check("inner",lamp.spot.inner,(absent ? 45. : ref.inner_angle)*radians);
                check("outer",lamp.spot.outer,(absent ? 45. : ref.outer_angle)*radians);
            } else require(!lamp.emission.cone && !lamp.spot.inner && !lamp.spot.outer,"Inactive beam leaked into light");
            const auto area=ref.area_shape==UFBX_LIGHT_AREA_SHAPE_RECTANGLE ? LightShape::Rectangle : LightShape::Sphere;
            const auto shape=ref.type==UFBX_LIGHT_AREA ? area :
                             ref.type==UFBX_LIGHT_VOLUME ? LightShape::Volume : LightShape::Punctual;
            check("shape",int(lamp.emission.shape),int(shape));
            check("radius",lamp.sourceRadius,shape==LightShape::Punctual ? 0. : .5);
            const auto& controls=lamp.emission.controls;
            check("fog",controls.fogIntensity,.01*ufbx_find_real(&ref.props,"Fog",50));
            check("volumetric",controls.volumetric,ufbx_find_int(&ref.props,"DrawVolumetricLight",1)!=0);
            check("ground",controls.groundProjection,ufbx_find_int(&ref.props,"DrawGroundProjection",1)!=0);
            check("front",controls.frontFacingVolumetric,ufbx_find_int(&ref.props,"DrawFrontFacingVolumetricLight",0)!=0);
            const auto projected=ufbx_find_string(&ref.props,"FileName",{}).length!=0;
            require(lamp.projectionMaterial==(projected ? 0u : UINT32_MAX),"Lost or misbound projection texture");
            check("doors",controls.barnDoors,ufbx_find_int(&ref.props,"EnableBarnDoor",0)!=0);
            const auto tint=ufbx_find_vec3(&ref.props,"ShadowColor",ufbx_vec3{});
            for (size_t j=0;j<3;++j) check("shadow RGB",controls.shadowColor[j],tint.v[j]);
            constexpr std::array doors{"LeftBarnDoor","RightBarnDoor","TopBarnDoor","BottomBarnDoor"};
            for (size_t j=0;j<4;++j)
                check(doors[j],controls.doorAngles[j],(2*radians)*ufbx_find_real(&ref.props,doors[j],20));
            if ((controls.barnDoors || projected) && lamp.spot.outer>0) {
                for (int c=0;c<3;++c) for (int r=0;r<3;++r)
                    check("shutter frame",lamp.frame[c][r],node->node_to_world.cols[c].v[r]);
            } else if (shape==LightShape::Punctual)
                require(lamp.frame==glm::mat3(1),"Stale extended emitter transform");
            if (name=="Panel") {
                kinds.insert(ref.type);
                fogAmounts.insert(controls.fogIntensity);
                leftAngles.insert(controls.doorAngles[0]);
                shadowColors.insert(controls.shadowColor);
                if (ref.type==UFBX_LIGHT_AREA) areas.insert(shape);
                if (ref.type==UFBX_LIGHT_SPOT) {
                    coneAngles.insert(lamp.spot.outer);
                    decayDistances.insert(lamp.emission.falloff.decayStart);
                }
            }
            constexpr std::array mode{LightDecay::Constant,LightDecay::Linear,LightDecay::Quadratic,LightDecay::Cubic};
            check("decay",int(lamp.emission.decay),int(mode.at(size_t(ref.decay))));
            check("cast",lamp.emission.enabled,ref.cast_light);
            check("shadows",lamp.emission.shadows,ref.cast_shadows);
            const auto& d=lamp.emission.falloff;
            check("near",d.nearEnabled,ufbx_find_int(&ref.props,"EnableNearAttenuation",0)!=0);
            check("far",d.farEnabled,ufbx_find_int(&ref.props,"EnableFarAttenuation",0)!=0);
            const auto metres=[&](const char* k,float value) {
                check(k,value,source.settings.unit_meters*ufbx_find_real(&ref.props,k,0));
            };
            metres("DecayStart",d.decayStart);
            metres("NearAttenuationStart",d.nearStart);
            metres("NearAttenuationEnd",d.nearEnd);
            metres("FarAttenuationStart",d.farStart);
            metres("FarAttenuationEnd",d.farEnd);
        }
    }
    require(kinds.size()==5 && areas.size()==2 && coneAngles.size()>1 && decayDistances.size()>1,
            "Missing light type transitions, beam or falloff changes");
    require(fogAmounts.size()>1 && leftAngles.size()>1 && shadowColors.size()>1,
            "Missing animated fog, barn doors or shadow tint");
    require(cast.sample(rest,240),"Restored light properties retained animation");
    const auto lamps=cast.lights();
    const auto slots=cast.bindings().lightSlots();
    require(lamps.size()==9 && lamps.size()==slots.size(),"Lost lights on return to rest");
    for (size_t i=0;i<lamps.size();++i) {
        const auto& lamp=lamps[i];
        const auto& expected=*session.document().objects[slots[i]].light;
        require(lamp.intensity==expected.intensity && lamp.directional==expected.directional &&
                lamp.sourceRadius==expected.radius && lamp.emission==expected.emission &&
                lamp.spot.inner==expected.innerRadians && lamp.spot.outer==expected.outerRadians,
                "Restored light differs from scene defaults");
    }
}

// Generate a wide non-square source image independently of the importer.
// 24-bit BMP scanlines are already aligned for this width.
void writeProjection(const fs::path& path) {
    constexpr uint32_t width=8192,height=7;
    std::vector<uint8_t> bytes(54+3*width*height);
    const auto put=[&](size_t offset,uint32_t value) {
        for (size_t i=0;i<4;++i) bytes[offset+i]=uint8_t(value>>(8*i));
    };
    bytes[0]='B'; bytes[1]='M';
    put(2,uint32_t(bytes.size())); put(10,54); put(14,40);
    put(18,width); put(22,height); put(26,1u|(24u<<16));
    for (uint32_t y=0;y<height;++y) for (uint32_t x=0;x<width;++x) {
        auto* pixel=bytes.data()+54+3*(y*width+x);
        pixel[0]=uint8_t(x); pixel[1]=uint8_t(36*y); pixel[2]=uint8_t(x>>5);
    }
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
    out.close();
    require(bool(out),"Failed to write projection fixture");
}

void verify(const fs::path& path,const fs::path& project,const fs::path& key,const fs::path& rest,
            bool checkProjection=false) {
    const auto source=reference(path);
    const auto recipe=project/"Game.library.json";
    const auto library=cc::Loader(1).open(recipe);
    const auto actor=cc::Character::fromLibrary(library);
    require(actor && actor->rig().clips().size()==1 && actor->rig().parameters().size()==44,
            "Light-only animation or shared tracks lost");
    if (!key.empty()) {
        const auto altered=[&](const fs::path& dir) {
            return cc::Character::fromLibrary(cc::Loader(1).open(dir/"Game.library.json"));
        };
        const auto otherKey=altered(key),otherRest=altered(rest);
        require(otherKey && otherRest &&
                otherKey->skeletonDigest()==actor->skeletonDigest() &&
                otherKey->sourceSkeletonDigest(0)==actor->sourceSkeletonDigest(0) &&
                otherRest->skeletonDigest()!=actor->skeletonDigest() &&
                otherRest->sourceSkeletonDigest(0)!=actor->sourceSkeletonDigest(0),
                "Light type defaults and keys are not distinguished in the rig fingerprint");
        for (const auto& other:{otherKey,otherRest})
            require(other->clipDigest(0)!=actor->clipDigest(0) &&
                    other->sourceClipDigest(0)!=actor->sourceClipDigest(0),
                    "Light type defaults or keys missing from the clip fingerprint");
    }
    auto doc=sc::Document::load(project/"Game.scene.json");
    std::vector<cc::CharacterFrame> frames;
    constexpr std::array<sc::AssetId,1> scripts{170};
    for (auto& item:doc.objects) if (item.mount && item.mount->controller()) {
        frames.push_back({item.transform.id,scripts.front()});
        item.scripts={scripts.front()};
    }
    require(frames.size()==4,"Missing independent light controllers");
    const auto test=[&](const cc::Character& asset) {
        sc::Session scene(sc::Document::decode(doc.encode()));
        cc::CharacterScene cast(asset,scene,scripts);
        require(asset.clipDigest(0)==actor->clipDigest(0) && asset.skeletonDigest()==actor->skeletonDigest(),
                "Light animation identity changed");
        compare(*source,scene,cast,frames);
    };
    test(*actor);
    test(*cc::Character::openEditable(recipe,actor->motionBytes(),1));
    const auto packed=project/"Lights";
    actor->saveNew(packed);
    test(*cc::Character::openPacked(packed));
    const auto pack=project/"Lights.cpack",index=project/"Lights.cindex";
    cc::StreamPack::saveNew(*library,pack,index);
    auto stream=cc::StreamPack::open(pack,index,64ull<<20);
    const auto motion=cc::CharacterMotion::openIndexed(stream,packed/"Motion.crig",64ull<<20);
    require(motion->clipDigest(0)==actor->clipDigest(0) && motion->skeletonDigest()==actor->skeletonDigest(),
            "Indexed light animation identity changed");
    const auto selection=stream.prepare(doc,{});
    const auto projected=std::count_if(doc.objects.begin(),doc.objects.end(),
        [](const auto& o) {return o.light && o.light->projectionMaterial;});
    if (checkProjection) {
        require(projected==2,"A static or animated light lost the shared projection");
        require(selection->materials().size()==1,"A shared projection must use one image in a light-only level");
        const auto& original=selection->materials().front().data->native.maps.front();
        require(original.width==8192 && original.height==7 && !original.encoded.empty(),
                "The projection lost its source resolution in the indexed pack");
    }
    sc::Session scene(doc);
    cc::CharacterScene cast(*motion,*selection,4,{});
    cast.publishWithControllers(scene,scripts);
    compare(*source,scene,cast,frames);
    std::cout<<"361 native samples x 9 lights passed in source, editable, packed and indexed playback\n";
}
} // namespace

#ifdef _WIN32
int wmain(int argc,wchar_t** argv) try {
#else
int main(int argc,char** argv) try {
#endif
    if (argc==3 && fs::path(argv[1])=="--write-projection") { writeProjection(argv[2]); return 0; }
    if (argc==4 && fs::path(argv[3])=="--projected") { verify(argv[1],argv[2],{},{},true); return 0; }
    require(argc==3 || argc==5,"Usage: CosmicFbxLightReference SOURCE.fbx PROJECT [KEY_EDIT REST_EDIT]");
    if (argc==5) verify(argv[1],argv[2],argv[3],argv[4]);
    else verify(argv[1],argv[2],{},{});
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
