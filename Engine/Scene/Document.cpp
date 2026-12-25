#include "Document.hpp"
#include "Level.hpp"
#include "Prefab.hpp"
#include "Placement.h"
#include <Core/Utf8.h>
#include <Core/BodyRules.hpp>
#include <Core/LightBudget.hpp>
#include <Platform/PublishFile.hpp>
#include <glm/geometric.hpp>

#include "Json.h"
#include "MotionJson.h"
#include "InstanceJson.h"
#include "LightJson.h"
#include "ParticleJson.h"
#include "BodyJson.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace cosmic::scene {
namespace {
constexpr size_t jsonFileLimit = 64*1024*1024;
constexpr size_t maxName = 1024;
constexpr size_t maxBindings = 65'536;

using json::require;

} // namespace

ActorMount::ActorMount(const ActorNode& value) {
    require(value.asset!=0 && value.kind<=ActorNode::Kind::Controller,"Missing animation owner");
    require(!value.controller() || (!value.offset && value.rest==glm::mat4(1)),"Invalid controller offset");
    for (int i=0;i<4;++i) {
        for (int j=0;j<3;++j) require(std::isfinite(value.rest[i][j]),"Invalid actor node transform");
        require(value.rest[i][3]==float(i==3),"Expected an affine actor node transform");
    }
    node=std::make_shared<const ActorNode>(value);
}

size_t Object::storageBytes() const noexcept {
    const auto materials=mesh ? mesh->materials.size() : 0;
    return sizeof(Object)+name.size()+1+scriptFields.storageBytes()+(mount ? sizeof(ActorNode) : 0)+
           body.storageBytes()+particles.storageBytes()+(materials+scripts.size())*sizeof(AssetId)+(mesh ? mesh->motion.storageBytes()+mesh->attributes.storageBytes() : 0);
}

void Object::validateName(std::string_view value) {
    require(value.size() <= maxName && validUtf8(value),"Invalid UTF-8 scene object name");
}

void Camera::validate() const {
    require(projection.valid(verticalFovRadians),"Invalid camera projection or vertical field of view");
    require(output<=CameraOutput::Disabled,"Invalid camera output");
    require(viewport.x>=0 && viewport.y>=0 && viewport.z>0 && viewport.w>0 &&
            viewport.x+viewport.z<=1 && viewport.y+viewport.w<=1,"Invalid camera viewport");
}

void Object::validateComponents() const {
    require(!(nodeFlags & ~nodeState::authored),"Unknown authored node flag");
    validateScripts(scripts);
    if (!scriptFields.empty()) scriptFields.validateAttachments(scripts);
    validateName(name);
    if (body) body.validateRoot(transform);
    if (mesh) {
        require(mesh->asset && !mesh->materials.empty() && mesh->materials.size() <= maxBindings,"Invalid scene mesh");
        require(std::ranges::all_of(mesh->materials,[](auto id) { return id != 0; }),"Zero material asset ID");
    }
    if (camera) camera->validate();
    require(!particles || !particles->origin,"Freeze particle clocks before saving a simulation");
    if (light) {
        require(LightingRange::validSource(light->range,light->radius),"Invalid point light size");
        for (int i = 0; i < 3; ++i)
            require(light->intensity[i] >= 0 && std::isfinite(light->intensity[i]),"Invalid point light intensity");
        const auto inner=light->innerRadians,outer=light->outerRadians;
        require(!light->directional || (inner==0 && outer==0 && !light->emission.cone),"A directional light cannot also be a spot");
        require(light->emission.valid(),"Unknown light emission");
        require(light->emission.shape==LightShape::Punctual ||
                (!light->directional && !inner && !outer),"An extended emitter cannot also be directional or a spot");
        if (inner!=0 || outer!=0) {
            require(inner>=0 && inner<=outer && outer<=std::numbers::pi_v<float>,
                    "Expected spotlight half angles 0 <= inner <= outer <= 180 degrees");
            // cos(inner)-cos(outer) without cancellation next to either pole.
            const auto cap=std::sin(.5*outer);
            const auto width=float(2*std::sin(.5*(double(outer)+inner))*std::sin(.5*(double(outer)-inner)));
            require(float(2*cap*cap)>0 && (inner==outer || (width>0 && std::isfinite(1.f/width))),
                    "Spotlight falloff is too narrow");
        }
    }
}

EnvironmentSettings EnvironmentSettings::imageBased(AssetId light) {
    EnvironmentSettings result;
    result.skyModel=SkyModel::ImageBased;
    result.panorama=light;
    result.skyTint=glm::vec3(1);
    result.skyLux=1;
    result.sunLux=0;
    result.metering=MeterMode::Automatic;
    result.validate();
    return result;
}

void EnvironmentSettings::validate() const {
    const auto length2=glm::dot(sunDirection,sunDirection);
    require(length2>1e-12f && std::isfinite(length2),"Expected a finite nonzero sun direction");
    for (auto color : {sunColor,skyTint}) {
        const auto luminance=glm::dot(color,glm::vec3(.2126f,.7152f,.0722f));
        require(color.x>=0 && color.y>=0 && color.z>=0 && luminance>1e-8f && std::isfinite(luminance),
                "Expected a nonnegative light tint with positive luminance");
    }
    require(sunLux>=0 && sunLux<=1e6f && skyLux>=0 && skyLux<=1e6f &&
            sunRadius>=.0001f && sunRadius<=.2f && std::isfinite(skyRotation) &&
            emissionScale>=0 && emissionScale<=1000,"Invalid environment lighting");
    require(ev100>=-10 && ev100<=30 && whiteBalance>=2000 && whiteBalance<=25000 &&
            std::abs(tint)<=1 && toneMap<=DisplayCurve::Neutral,"Invalid exposure, white balance or tone map");
    require(bloom>=0 && bloom<=1 && bloomAngle>=.01f && bloomAngle<=10 &&
            vignette>=0 && vignette<=1 && sharpness>=0 && sharpness<=1,"Invalid lens settings");
    require(skyModel<=SkyModel::ImageBased && (skyModel!=SkyModel::ImageBased || panorama) && sourceLux>=0 && sourceLux<=1e6f &&
            aerosol>=0 && aerosol<=12 && ozone>=0 && ozone<=1000,"Invalid atmospheric lighting");
    require(cloudCoverage>=0 && cloudCoverage<=1 && cloudBase>=300 && cloudBase<=12000 &&
            cloudDepth>=100 && cloudDepth<=8000 && cloudDensity>=0 && cloudDensity<=.2f &&
            std::abs(windX)<=100 && std::abs(windZ)<=100,"Invalid clouds or wind velocity");
    require(fogDensity>=0 && fogDensity<=10 && std::abs(fogBase)<=1e4f && fogFalloff>=0 && fogFalloff<=10 &&
            fogRadius>=.1f && fogRadius<=1e6f && std::abs(fogAnisotropy)<=.95f,"Invalid fog density, bounds or phase");
    for (int i=0;i<3;++i)
        require(fogColor[i]>=0 && fogColor[i]<=1 && std::abs(fogCenter[i])<=1e5f,"Invalid fog albedo or center");
    for (auto distance:{shadowDistance,indirectDistance,cloudShadowDistance,rayDistance})
        require(distance==0 || LightingRange::valid(distance),"Invalid lighting distance");
    require(textureMiB<=65536 && textureUploadKiB<=1u<<20 && residentTextureSide<=8192,
            "Invalid texture streaming budget or resident dimensions");
    require(wetness>=0 && wetness<=1 && pooling>=0 && pooling<=1,"Invalid water film");
    require(metering<=MeterMode::Automatic && std::abs(compensation)<=16 && minEV>=-10 &&
            minEV<=maxEV && maxEV<=30 && speedUp>0 && speedUp<=100 && speedDown>0 && speedDown<=100 &&
            localExposure>=0 && localExposure<=1,"Invalid camera metering or local exposure");
    require(focusDistance>=.05f && focusDistance<=10000 && apertureRadius>=0 && apertureRadius<=.1f &&
            shutter>=0 && shutter<=1,"Invalid focus distance, aperture or shutter");
}

namespace {
using json::fields;
using json::readId;
using json::text;

using json::scalar;

constexpr std::array curves{"aces","agx","filmic","neutral"};
constexpr std::array skies{"panorama","atmosphere","imageBased"};
constexpr std::array meters{"manual","auto"};
// Keep the names and defaults used by both sizes of the scene writer in
// sync with the reader. A missing member uses the original gallery value.
constexpr std::pair<const char*,float EnvironmentSettings::*> environmentNumbers[]={
    {"sunLux",&EnvironmentSettings::sunLux},{"skyLux",&EnvironmentSettings::skyLux},
    {"sunRadius",&EnvironmentSettings::sunRadius},{"skyRotation",&EnvironmentSettings::skyRotation},
    {"emissionScale",&EnvironmentSettings::emissionScale},{"ev100",&EnvironmentSettings::ev100},
    {"whiteBalance",&EnvironmentSettings::whiteBalance},{"tint",&EnvironmentSettings::tint},
    {"bloom",&EnvironmentSettings::bloom},{"bloomAngle",&EnvironmentSettings::bloomAngle},
    {"vignette",&EnvironmentSettings::vignette},{"sharpness",&EnvironmentSettings::sharpness},
    {"sourceLux",&EnvironmentSettings::sourceLux},{"aerosol",&EnvironmentSettings::aerosol},
    {"ozone",&EnvironmentSettings::ozone},{"cloudCoverage",&EnvironmentSettings::cloudCoverage},
    {"cloudBase",&EnvironmentSettings::cloudBase},{"cloudDepth",&EnvironmentSettings::cloudDepth},
    {"cloudDensity",&EnvironmentSettings::cloudDensity},{"windX",&EnvironmentSettings::windX},
    {"windZ",&EnvironmentSettings::windZ},{"fogDensity",&EnvironmentSettings::fogDensity},
    {"fogBase",&EnvironmentSettings::fogBase},{"fogFalloff",&EnvironmentSettings::fogFalloff},
    {"fogRadius",&EnvironmentSettings::fogRadius},{"fogAnisotropy",&EnvironmentSettings::fogAnisotropy},
    {"wetness",&EnvironmentSettings::wetness},{"pooling",&EnvironmentSettings::pooling},
    {"compensation",&EnvironmentSettings::compensation},{"minEV",&EnvironmentSettings::minEV},
    {"maxEV",&EnvironmentSettings::maxEV},{"speedUp",&EnvironmentSettings::speedUp},
    {"speedDown",&EnvironmentSettings::speedDown},{"localExposure",&EnvironmentSettings::localExposure},
    {"focusDistance",&EnvironmentSettings::focusDistance},{"apertureRadius",&EnvironmentSettings::apertureRadius},
    {"shutter",&EnvironmentSettings::shutter}
};
constexpr std::pair<const char*,float EnvironmentSettings::*> lightingDistances[]={
    {"shadowDistance",&EnvironmentSettings::shadowDistance},{"indirectDistance",&EnvironmentSettings::indirectDistance},
    {"cloudShadowDistance",&EnvironmentSettings::cloudShadowDistance},{"rayDistance",&EnvironmentSettings::rayDistance}
};
constexpr std::pair<const char*,uint32_t EnvironmentSettings::*> textureBudgets[]={
    {"textureMiB",&EnvironmentSettings::textureMiB},{"textureUploadKiB",&EnvironmentSettings::textureUploadKiB},
    {"residentTextureSide",&EnvironmentSettings::residentTextureSide}
};
constexpr std::pair<const char*,glm::vec3 EnvironmentSettings::*> environmentVectors[]={
    {"sunDirection",&EnvironmentSettings::sunDirection},{"sunColor",&EnvironmentSettings::sunColor},
    {"skyTint",&EnvironmentSettings::skyTint},{"fogColor",&EnvironmentSettings::fogColor},
    {"fogCenter",&EnvironmentSettings::fogCenter}
};

EnvironmentSettings readEnvironment(yyjson_val* source,uint64_t version) {
    require(yyjson_is_obj(source),"Expected a lighting object");
    // Visit each supported name once. Even a duplicate of a supported key
    // leaves a member unaccounted for, just like an unrecognized name.
    size_t read{};
    const auto member=[&](const char* key) {
        auto* value=yyjson_obj_get(source,key);
        if (value) ++read;
        return value;
    };
    EnvironmentSettings result;
    for (auto [key,field] : environmentNumbers)
        if (auto* value=member(key)) result.*field=scalar(value);
    for (auto [key,field] : environmentVectors) {
        auto* value=member(key);
        if (!value) continue;
        require(yyjson_is_arr(value) && yyjson_arr_size(value)==3,"Expected a three-component lighting vector");
        for (int i=0;i<3;++i) (result.*field)[i]=scalar(yyjson_arr_get(value,i));
    }
    const auto choice=[&]<typename T>(const char* key,const auto& names,T& field) {
        if (auto* value=member(key)) {
            const auto it=std::ranges::find(names,text(value));
            require(it!=names.end(),"Unknown lighting mode");
            field=T(it-names.begin());
        }
    };
    choice("toneMap",curves,result.toneMap);
    choice("skyModel",skies,result.skyModel);
    choice("metering",meters,result.metering);
    if (version>=7) {
        if (auto* value=member("panorama")) result.panorama=readId(value);
        if (auto* value=member("framePass")) result.framePass=readId(value);
        for (auto [key,field]:lightingDistances)
            if (auto* value=member(key)) result.*field=scalar(value);
        for (auto [key,field]:textureBudgets) {
            if (auto* value=member(key)) {
                require(yyjson_is_uint(value) && yyjson_get_uint(value)<=UINT32_MAX,"Expected an unsigned texture budget");
                result.*field=uint32_t(yyjson_get_uint(value));
            }
        }
    } else require(!result.extended(),"Extended lighting requires scene version 7 or later");
    require(read==yyjson_obj_size(source),"Unknown or duplicate lighting field");
    result.validate();
    return result;
}

FieldValue readFieldValue(std::string_view type, yyjson_val* value) {
    if (type == "bool") {
        require(yyjson_is_bool(value),"Expected a boolean field");
        return yyjson_get_bool(value);
    }
    if (type == "int") {
        require((yyjson_is_uint(value) && yyjson_get_uint(value) <= INT32_MAX) ||
                (yyjson_is_sint(value) && yyjson_get_sint(value) >= INT32_MIN && yyjson_get_sint(value) <= INT32_MAX),
                "Expected a 32-bit integer field");
        return int32_t(yyjson_get_sint(value));
    }
    if (type == "float") return scalar(value);
    if (type == "vector3") {
        require(yyjson_arr_size(value) == 3,"Expected a three-component vector field");
        return glm::vec3{scalar(yyjson_arr_get(value,0)),scalar(yyjson_arr_get(value,1)),scalar(yyjson_arr_get(value,2))};
    }
    if (type == "object") return ObjectReference{readId(value)};
    if (type == "text") {
        const auto string = text(value);
        require(string.size() <= ScriptFields::maxTextBytes,"Script text too long");
        return std::string(string);
    }
    throw std::invalid_argument("Unknown script field type");
}

using json::physicsVector;

void readPhysicsCount(yyjson_val* source,const char* key,uint32_t& result) {
    if (auto* value = yyjson_obj_get(source,key)) {
        require(yyjson_is_uint(value) && yyjson_get_uint(value)<=UINT32_MAX,"Expected an unsigned physics count");
        result = uint32_t(yyjson_get_uint(value));
    }
}

PhysicsSettings readPhysics(yyjson_val* source) {
    fields(source,{"gravity","workers","substeps","maxPairs","maxConstraints",
                   "maxContactEvents","scratchBytes","maxCommands"});
    auto cfg = physicsDefaults();
    if (auto* value = yyjson_obj_get(source,"gravity")) cfg.gravity = physicsVector(value);
    readPhysicsCount(source,"workers",cfg.workers);
    readPhysicsCount(source,"substeps",cfg.steps);
    readPhysicsCount(source,"maxPairs",cfg.maxPairs);
    readPhysicsCount(source,"maxConstraints",cfg.maxConstraints);
    readPhysicsCount(source,"maxContactEvents",cfg.maxEvents);
    readPhysicsCount(source,"scratchBytes",cfg.scratchBytes);
    readPhysicsCount(source,"maxCommands",cfg.maxCommands);
    return PhysicsSettings(cfg);
}

bool extendedBody(const CosmicRigidBody& settings) {
    constexpr uint32_t swept=COSMIC_SENSOR|COSMIC_CONTINUOUS;
    return settings.geometry || settings.layer>7 || settings.mask>255 || (settings.flags&swept)==swept;
}

BodyComponent readBody(yyjson_val* source,uint64_t version) {
    fields(source,{"motion","collider","layer","mask","sensor","continuous","neverSleep","lockRotation","startSuspended",
                   "mass","friction","restitution","linearDamping","angularDamping","gravityFactor",
                   "linearVelocity","angularVelocity","joints"});
    const auto motionName = text(yyjson_obj_get(source,"motion"));
    const auto motion = motionName=="dynamic" ? COSMIC_DYNAMIC :
                        motionName=="kinematic" ? COSMIC_KINEMATIC :
                        motionName=="static" ? COSMIC_STATIC : throw std::invalid_argument("Invalid body motion");
    json::BodyReader reader;
    auto b=reader.read(source,motion,version);
    const auto bit=[&](const char* key,uint32_t mask) {
        if (auto* value = yyjson_obj_get(source,key)) {
            require(yyjson_is_bool(value),"Expected a boolean physics flag");
            if (yyjson_get_bool(value)) b.flags |= mask;
        }
    };
    bit("sensor",COSMIC_SENSOR);
    bit("continuous",COSMIC_CONTINUOUS);
    bit("neverSleep",COSMIC_NO_SLEEP);
    bit("lockRotation",COSMIC_LOCK_ROTATION);
    bit("startSuspended",COSMIC_START_SUSPENDED);
    readPhysicsCount(source,"layer",b.layer);
    readPhysicsCount(source,"mask",b.mask);
    require(version>=7 || !extendedBody(b),
            "Extended collision layers and continuous sensors require scene version 7 or later");
    const auto number=[&](const char* key,float& result) {
        if (auto* value = yyjson_obj_get(source,key)) result = scalar(value);
    };
    number("mass",b.mass);
    number("friction",b.friction);
    number("restitution",b.restitution);
    number("linearDamping",b.linearDamping);
    number("angularDamping",b.angularDamping);
    number("gravityFactor",b.gravityFactor);
    if (auto* value = yyjson_obj_get(source,"linearVelocity")) b.linear = physicsVector(value);
    if (auto* value = yyjson_obj_get(source,"angularVelocity")) b.angular = physicsVector(value);
    return reader.finish(b);
}

bool needsVersionTen(const Object& object) {
    return object.mount || (object.mesh && object.mesh->attributes.pose()) ||
           (object.light && (object.light->emission!=LightEmission{} || object.light->projectionMaterial));
}

bool needsVersionNine(const Object& object) {
    return (object.mesh && !object.mesh->attributes.empty()) ||
           (object.light && (object.light->directional ||
                !LightingRange::legacySource(object.light->range,object.light->radius)));
}

bool needsVersionSeven(const Object& object) {
    return object.body && extendedBody(*object.body.get());
}

bool needsVersionSix(const Object& object) {
    return (object.mesh && object.mesh->motion) ||
           (object.camera && *object.camera!=Camera{object.camera->verticalFovRadians});
}

constexpr const char* cameraOutputs[]{"automatic","primary","overlay","disabled"};

bool needsLightProfile(const Object& object) {
    return object.light && (object.light->outerRadians>0 || object.light->moving);
}

struct NodeProperty { const char* key; uint8_t bit; };
constexpr NodeProperty nodeProperties[]{
    {"visible",Object::hidden},{"selectable",Object::unselectable},{"hoverable",Object::unhoverable},
    {"inheritVisibility",Object::independentVisibility}
};

void readNodeProperties(yyjson_val* item,uint64_t version,Object& object) {
    for (const auto& [key,bit]:nodeProperties) {
        if (auto* property=yyjson_obj_get(item,key)) {
            require(version>=11 && yyjson_is_bool(property),"Expected a boolean node property in scene version 11 or later");
            if (!yyjson_get_bool(property)) object.nodeFlags|=bit;
        }
    }
    if (auto* link=yyjson_obj_get(item,"actorMount")) {
        require(version>=10,"An actor mount needs scene version 10 or later");
        fields(link,{"mesh","track","controller","offset","rest"});
        ActorNode mount;
        auto* mesh=yyjson_obj_get(link,"mesh");
        auto* track=yyjson_obj_get(link,"track");
        auto* controller=yyjson_obj_get(link,"controller");
        require(int(mesh!=nullptr)+int(track!=nullptr)+int(controller!=nullptr)==1,"Expected one actor binding");
        mount.asset=readId(mesh ? mesh : track ? track : controller);
        mount.kind=mesh ? ActorNode::Kind::Mesh : track ? ActorNode::Kind::Track : ActorNode::Kind::Controller;
        const auto* offset=yyjson_obj_get(link,"offset");
        require((yyjson_is_uint(offset) && yyjson_get_uint(offset)<=INT32_MAX) ||
                (yyjson_is_sint(offset) && yyjson_get_sint(offset)>=INT32_MIN && yyjson_get_sint(offset)<=INT32_MAX),
                "Invalid actor node offset");
        mount.offset=int32_t(yyjson_get_sint(offset));
        auto* values=yyjson_obj_get(link,"rest");
        require(yyjson_arr_size(values)==16,"Expected an actor node rest transform");
        size_t index{}, length{};
        yyjson_val* componentValue{};
        yyjson_arr_foreach(values,index,length,componentValue)
            mount.rest[int(index/4)][int(index%4)]=scalar(componentValue);
        object.mount=ActorMount(mount);
    }
}

void readMeshProperties(yyjson_val* mesh,Mesh& m) {
    std::optional<InstancePose> pose;
    if (auto* sample=yyjson_obj_get(mesh,"instancePose")) {
        fields(sample,{"local","followNode"});
        auto* values=yyjson_obj_get(sample,"local");
        auto* follow=yyjson_obj_get(sample,"followNode");
        require(yyjson_arr_size(values)==16 && yyjson_is_bool(follow),"Invalid animated instance");
        auto& binding=pose.emplace();
        binding.followNode=yyjson_get_bool(follow);
        size_t index{}, length{};
        yyjson_val* componentValue{};
        yyjson_arr_foreach(values,index,length,componentValue)
            binding.local[int(index/4)][int(index%4)]=scalar(componentValue);
    }
    m.attributes=json::readInstanceAttributes(yyjson_obj_get(mesh,"instanceAttributes"),pose);
    if (auto* value=yyjson_obj_get(mesh,"motion")) m.motion=MotionComponent(json::readMotion(value));
}

PointLight readLamp(yyjson_val* light,uint64_t version) {
    fields(light,{"intensity","range","radius","spot","moving","directional","emission","projectionMaterial"});
    PointLight component;
    const auto* rgb = yyjson_obj_get(light,"intensity");
    require(yyjson_arr_size(rgb) == 3,"Expected an RGB light intensity");
    for (int n = 0; n < 3; ++n) component.intensity[n] = scalar(yyjson_arr_get(rgb,size_t(n)));
    component.range = scalar(yyjson_obj_get(light,"range"));
    component.radius = scalar(yyjson_obj_get(light,"radius"));
    require(version>=9 || LightingRange::legacySource(component.range,component.radius),
            "Extended light range and radius require scene version 9 or later");
    if (auto* spot=yyjson_obj_get(light,"spot")) {
        require(version>=5,"Spotlights require scene version 5 or later");
        fields(spot,{"innerRadians","outerRadians"});
        component.innerRadians=json::number(yyjson_obj_get(spot,"innerRadians"));
        component.outerRadians=json::number(yyjson_obj_get(spot,"outerRadians"));
        require(component.outerRadians>0,"Expected a positive spotlight outer angle");
    }
    if (auto* parallel=yyjson_obj_get(light,"directional")) {
        require(version>=9 && yyjson_is_bool(parallel),"Expected a boolean directional flag in scene version 9 or later");
        component.directional=yyjson_get_bool(parallel);
    }
    if (auto* value=yyjson_obj_get(light,"emission")) {
        require(version>=10,"Extended emitters require scene version 10 or later");
        component.emission=json::readEmission(value);
    }
    if (auto* value=yyjson_obj_get(light,"projectionMaterial")) {
        require(version>=10,"Projected lights require scene version 10 or later");
        component.projectionMaterial=readId(value);
    }
    if (auto* moving=yyjson_obj_get(light,"moving")) {
        require(version>=5 && yyjson_is_bool(moving),"Expected a boolean moving flag in scene version 5 or later");
        component.moving=yyjson_get_bool(moving);
    }
    return component;
}

Object readObject(yyjson_val* item, uint64_t version) {
    fields(item,{"id","parent","name","local","mesh","camera","light","scripts","scriptFields","body","particles","actorMount",
                 "visible","selectable","hoverable","inheritVisibility"});
    Object object;
    readNodeProperties(item,version,object);
    auto& t = object.transform;
    t.id = readId(yyjson_obj_get(item,"id"));
    t.parent = readId(yyjson_obj_get(item,"parent"));
    const auto name = text(yyjson_obj_get(item,"name"));
    require(name.size() <= maxName,"Scene object name too long");
    object.name = name;
    auto* local = yyjson_obj_get(item,"local");
    require(yyjson_arr_size(local) == 16,"Expected a column-major matrix");
    size_t index{}, length{};
    yyjson_val* componentValue{};
    yyjson_arr_foreach(local,index,length,componentValue)
        t.local[int(index/4)][int(index%4)] = scalar(componentValue);
    if (auto* mesh = yyjson_obj_get(item,"mesh")) {
        if (version<6) fields(mesh,{"asset","materials"});
        else if (version<9) fields(mesh,{"asset","materials","motion"});
        else if (version<10) fields(mesh,{"asset","materials","motion","instanceAttributes"});
        else fields(mesh,{"asset","materials","motion","instanceAttributes","instancePose"});
        auto& m = object.mesh.emplace();
        m.asset = readId(yyjson_obj_get(mesh,"asset"));
        readMeshProperties(mesh,m);
        auto* slots = yyjson_obj_get(mesh,"materials");
        const auto size = yyjson_arr_size(slots);
        require(size && size <= maxBindings,"Invalid scene material count");
        m.materials.reserve(size);
        yyjson_val* material{};
        size_t i{}, count{};
        yyjson_arr_foreach(slots,i,count,material) m.materials.push_back(readId(material));
    }
    if (auto* camera = yyjson_obj_get(item,"camera")) {
        if (version<6) fields(camera,{"verticalFovRadians"});
        else fields(camera,{"verticalFovRadians","nearClip","farClip","orthographicHeight","aspectRatio",
                            "output","priority","viewport"});
        auto& component=object.camera.emplace();
        component.verticalFovRadians=scalar(yyjson_obj_get(camera,"verticalFovRadians"));
        auto& projection=component.projection;
        if (auto* value=yyjson_obj_get(camera,"nearClip")) projection.nearClip=scalar(value);
        if (auto* value=yyjson_obj_get(camera,"farClip")) projection.farClip=scalar(value);
        if (auto* value=yyjson_obj_get(camera,"orthographicHeight")) projection.orthographicHeight=scalar(value);
        if (auto* value=yyjson_obj_get(camera,"aspectRatio")) projection.aspectRatio=scalar(value);
        if (auto* value=yyjson_obj_get(camera,"output")) {
            const auto outputName=text(value);
            auto it=std::ranges::find(cameraOutputs,outputName);
            require(it!=std::end(cameraOutputs),"Unknown camera output");
            component.output=CameraOutput(it-std::begin(cameraOutputs));
        }
        if (auto* value=yyjson_obj_get(camera,"priority")) {
            require(yyjson_is_uint(value) && yyjson_get_uint(value)<=UINT32_MAX,"Invalid camera priority");
            component.priority=uint32_t(yyjson_get_uint(value));
        }
        if (auto* value=yyjson_obj_get(camera,"viewport")) {
            require(yyjson_arr_size(value)==4,"Expected camera viewport [x,y,width,height]");
            for (int n=0;n<4;++n) component.viewport[n]=scalar(yyjson_arr_get(value,size_t(n)));
        }
    }
    if (auto* light=yyjson_obj_get(item,"light")) object.light=readLamp(light,version);
    if (auto* part=yyjson_obj_get(item,"particles")) {
        require(version>=8,"Particle emitters require scene version 8 or later");
        object.particles=json::readParticles(part);
    }
    if (auto* part = yyjson_obj_get(item,"body")) {
        require(version>=3,"Rigid bodies require scene version 3 or later");
        object.body = readBody(part,version);
    }
    if (auto* scripts = yyjson_obj_get(item,"scripts")) {
        require(yyjson_is_arr(scripts) && yyjson_arr_size(scripts) <= 64,"Invalid script list");
        size_t i{}, count{};
        object.scripts.reserve(yyjson_arr_size(scripts));
        yyjson_val* script{};
        yyjson_arr_foreach(scripts,i,count,script) object.scripts.push_back(readId(script));
    }
    if (auto* values = yyjson_obj_get(item,"scriptFields")) {
        require(version >= 2,"Script fields require scene version 2 or later");
        require(yyjson_is_arr(values) && yyjson_arr_size(values) <= ScriptFields::maxPerObject,"Invalid field list");
        std::vector<ScriptField> result;
        result.reserve(yyjson_arr_size(values));
        size_t i{}, count{};
        yyjson_val* record{};
        yyjson_arr_foreach(values,i,count,record) {
            fields(record,{"script","id","type","value"});
            auto* id = yyjson_obj_get(record,"id");
            require(yyjson_is_uint(id) && yyjson_get_uint(id) <= UINT32_MAX,"Invalid field ID");
            result.push_back({readId(yyjson_obj_get(record,"script")),uint32_t(yyjson_get_uint(id)),
                              readFieldValue(text(yyjson_obj_get(record,"type")),yyjson_obj_get(record,"value"))});
        }
        object.scriptFields = ScriptFields(std::move(result));
    }
    return object;
}

using json::allocated;
using json::addId;
using json::addUuid;

void writeField(yyjson_mut_doc* doc, yyjson_mut_val* array, const ScriptField& field) {
    auto* entry = allocated(yyjson_mut_arr_add_obj(doc,array));
    addId(doc,entry,"script",field.script);
    allocated(yyjson_mut_obj_add_uint(doc,entry,"id",field.id));
    const auto type = [&](const char* name) { allocated(yyjson_mut_obj_add_str(doc,entry,"type",name)); };
    std::visit([&]<typename T>(const T& value) {
        if constexpr (std::is_same_v<T,bool>) {
            type("bool");
            allocated(yyjson_mut_obj_add_bool(doc,entry,"value",value));
        } else if constexpr (std::is_same_v<T,int32_t>) {
            type("int");
            allocated(yyjson_mut_obj_add_sint(doc,entry,"value",value));
        } else if constexpr (std::is_same_v<T,float>) {
            type("float");
            allocated(yyjson_mut_obj_add_float(doc,entry,"value",value));
        } else if constexpr (std::is_same_v<T,glm::vec3>) {
            type("vector3");
            auto* vector = allocated(yyjson_mut_obj_add_arr(doc,entry,"value"));
            for (int i = 0; i < 3; ++i) allocated(yyjson_mut_arr_add_float(doc,vector,value[i]));
        } else if constexpr (std::is_same_v<T,ObjectReference>) {
            type("object");
            addId(doc,entry,"value",value.id);
        } else {
            type("text");
            allocated(yyjson_mut_obj_add_strn(doc,entry,"value",value.data(),value.size()));
        }
    },field.value);
}

using json::writeVector;

yyjson_mut_val* writePhysics(yyjson_mut_doc* doc,const PhysicsSettings& settings) {
    auto* item = allocated(yyjson_mut_obj(doc));
    const auto& cfg = settings.get();
    constexpr auto initial = physicsDefaults();
    if (cfg.gravity.x!=initial.gravity.x || cfg.gravity.y!=initial.gravity.y || cfg.gravity.z!=initial.gravity.z)
        writeVector(doc,item,"gravity",cfg.gravity);
    const auto number=[&](const char* key,uint32_t value,uint32_t normal) {
        if (value!=normal) allocated(yyjson_mut_obj_add_uint(doc,item,key,value));
    };
    number("workers",cfg.workers,initial.workers);
    number("substeps",cfg.steps,initial.steps);
    number("maxPairs",cfg.maxPairs,initial.maxPairs);
    number("maxConstraints",cfg.maxConstraints,initial.maxConstraints);
    number("maxContactEvents",cfg.maxEvents,initial.maxEvents);
    number("scratchBytes",cfg.scratchBytes,initial.scratchBytes);
    number("maxCommands",cfg.maxCommands,initial.maxCommands);
    return item;
}

yyjson_mut_val* writeEnvironment(yyjson_mut_doc* doc,const EnvironmentSettings& settings) {
    auto* item=allocated(yyjson_mut_obj(doc));
    const EnvironmentSettings initial;
    for (auto [key,field] : environmentVectors) {
        const auto v=settings.*field;
        if (v!=initial.*field) writeVector(doc,item,key,{v.x,v.y,v.z});
    }
    for (auto [key,field] : environmentNumbers)
        if (settings.*field!=initial.*field) allocated(yyjson_mut_obj_add_float(doc,item,key,settings.*field));
    if (settings.toneMap!=initial.toneMap)
        allocated(yyjson_mut_obj_add_str(doc,item,"toneMap",curves.at(size_t(settings.toneMap))));
    if (settings.skyModel!=initial.skyModel)
        allocated(yyjson_mut_obj_add_str(doc,item,"skyModel",skies.at(size_t(settings.skyModel))));
    if (settings.panorama) addId(doc,item,"panorama",settings.panorama);
    if (settings.framePass) addId(doc,item,"framePass",settings.framePass);
    for (auto [key,field]:lightingDistances)
        if (settings.*field) allocated(yyjson_mut_obj_add_float(doc,item,key,settings.*field));
    for (auto [key,field]:textureBudgets)
        if (settings.*field) allocated(yyjson_mut_obj_add_uint(doc,item,key,settings.*field));
    if (settings.metering!=initial.metering)
        allocated(yyjson_mut_obj_add_str(doc,item,"metering",meters.at(size_t(settings.metering))));
    return item;
}

void writeBody(yyjson_mut_doc* doc, yyjson_mut_val* item, const CosmicRigidBody& b) {
    auto* part = allocated(yyjson_mut_obj_add_obj(doc,item,"body"));
    const char* motion = b.motion==COSMIC_DYNAMIC ? "dynamic" : b.motion==COSMIC_KINEMATIC ? "kinematic" : "static";
    allocated(yyjson_mut_obj_add_str(doc,part,"motion",motion));
    json::writeCollider(doc,part,b);
    const auto initial = bodyDefaults(CosmicMotion(b.motion),CosmicShape(b.shape),b.size);
    if (b.layer!=initial.layer) allocated(yyjson_mut_obj_add_uint(doc,part,"layer",b.layer));
    if (b.mask!=initial.mask) allocated(yyjson_mut_obj_add_uint(doc,part,"mask",b.mask));
    const auto bit=[&](const char* key,uint32_t flag) {
        if (b.flags&flag) allocated(yyjson_mut_obj_add_bool(doc,part,key,true));
    };
    bit("sensor",COSMIC_SENSOR);
    bit("continuous",COSMIC_CONTINUOUS);
    bit("neverSleep",COSMIC_NO_SLEEP);
    bit("lockRotation",COSMIC_LOCK_ROTATION);
    bit("startSuspended",COSMIC_START_SUSPENDED);
    const auto number=[&](const char* key,float value,float normal) {
        if (value!=normal) allocated(yyjson_mut_obj_add_float(doc,part,key,value));
    };
    number("mass",b.mass,initial.mass);
    number("friction",b.friction,initial.friction);
    number("restitution",b.restitution,initial.restitution);
    number("linearDamping",b.linearDamping,initial.linearDamping);
    number("angularDamping",b.angularDamping,initial.angularDamping);
    number("gravityFactor",b.gravityFactor,initial.gravityFactor);
    if (b.linear.x || b.linear.y || b.linear.z) writeVector(doc,part,"linearVelocity",b.linear);
    if (b.angular.x || b.angular.y || b.angular.z) writeVector(doc,part,"angularVelocity",b.angular);
}

void writeNodeProperties(yyjson_mut_doc* doc,yyjson_mut_val* item,const Object& object) {
    if (object.nodeFlags) {
        for (const auto& [key,bit]:nodeProperties)
            if (object.nodeFlags & bit) allocated(yyjson_mut_obj_add_bool(doc,item,key,false));
    }
    if (object.mount) {
        auto* link=allocated(yyjson_mut_obj_add_obj(doc,item,"actorMount"));
        const auto key=object.mount->controller() ? "controller" :
            object.mount->kind==ActorNode::Kind::Track ? "track" : "mesh";
        addId(doc,link,key,object.mount->asset);
        allocated(yyjson_mut_obj_add_sint(doc,link,"offset",object.mount->offset));
        auto* values=allocated(yyjson_mut_obj_add_arr(doc,link,"rest"));
        for (int n=0;n<16;++n)
            allocated(yyjson_mut_arr_add_float(doc,values,object.mount->rest[n/4][n%4]));
    }
}

void writeMeshProperties(yyjson_mut_doc* doc,yyjson_mut_val* mesh,const Mesh& m) {
    if (const auto* placement=m.attributes.pose()) {
        auto* pose=allocated(yyjson_mut_obj_add_obj(doc,mesh,"instancePose"));
        allocated(yyjson_mut_obj_add_bool(doc,pose,"followNode",placement->followNode));
        auto* values=allocated(yyjson_mut_obj_add_arr(doc,pose,"local"));
        for (int n=0;n<16;++n)
            allocated(yyjson_mut_arr_add_float(doc,values,placement->local[n/4][n%4]));
    }
    if (!m.attributes.all().empty())
        allocated(yyjson_mut_obj_add_val(doc,mesh,"instanceAttributes",json::writeInstanceAttributes(doc,m.attributes)));
    if (m.motion) allocated(yyjson_mut_obj_add_val(doc,mesh,"motion",json::writeMotion(doc,*m.motion)));
}

void writeLamp(yyjson_mut_doc* doc,yyjson_mut_val* item,const PointLight& component) {
    auto* light = allocated(yyjson_mut_obj_add_obj(doc,item,"light"));
    auto* rgb = allocated(yyjson_mut_obj_add_arr(doc,light,"intensity"));
    for (int n = 0; n < 3; ++n) allocated(yyjson_mut_arr_add_float(doc,rgb,component.intensity[n]));
    allocated(yyjson_mut_obj_add_float(doc,light,"range",component.range));
    allocated(yyjson_mut_obj_add_float(doc,light,"radius",component.radius));
    if (component.outerRadians>0) {
        auto* spot=allocated(yyjson_mut_obj_add_obj(doc,light,"spot"));
        allocated(yyjson_mut_obj_add_real(doc,spot,"innerRadians",component.innerRadians));
        allocated(yyjson_mut_obj_add_real(doc,spot,"outerRadians",component.outerRadians));
    }
    if (component.projectionMaterial) addId(doc,light,"projectionMaterial",component.projectionMaterial);
    if (component.emission!=LightEmission{})
        json::writeEmission(doc,allocated(yyjson_mut_obj_add_obj(doc,light,"emission")),component.emission);
    if (component.moving) allocated(yyjson_mut_obj_add_bool(doc,light,"moving",true));
    if (component.directional) allocated(yyjson_mut_obj_add_bool(doc,light,"directional",true));
}

yyjson_mut_val* writeObject(yyjson_mut_doc* doc, const Object& object) {
    auto* item = allocated(yyjson_mut_obj(doc));
    const auto& t = object.transform;
    addId(doc,item,"id",t.id);
    addId(doc,item,"parent",t.parent);
    allocated(yyjson_mut_obj_add_strn(doc,item,"name",object.name.data(),object.name.size()));
    auto* local = allocated(yyjson_mut_obj_add_arr(doc,item,"local"));
    // Emit the shortest representation of the actual component type.
    // Widening to double here can make a loaded scene too large to save.
    for (int n = 0; n < 16; ++n) {
        const auto value = t.local[n/4][n%4];
        constexpr float integerLimit = float(1u << std::numeric_limits<float>::digits);
        if (std::abs(value) <= integerLimit && value == float(int32_t(value)) &&
            (value != 0 || !std::signbit(value)))
            allocated(yyjson_mut_arr_add_sint(doc,local,int32_t(value)));
        else allocated(yyjson_mut_arr_add_float(doc,local,value));
    }
    writeNodeProperties(doc,item,object);
    if (object.mesh) {
        auto* mesh = allocated(yyjson_mut_obj_add_obj(doc,item,"mesh"));
        addId(doc,mesh,"asset",object.mesh->asset);
        auto* materials = allocated(yyjson_mut_obj_add_arr(doc,mesh,"materials"));
        for (auto id : object.mesh->materials) addId(doc,materials,nullptr,id);
        writeMeshProperties(doc,mesh,*object.mesh);
    }
    if (object.camera) {
        auto* camera = allocated(yyjson_mut_obj_add_obj(doc,item,"camera"));
        const auto& component=*object.camera;
        allocated(yyjson_mut_obj_add_float(doc,camera,"verticalFovRadians",component.verticalFovRadians));
        const auto& p=component.projection;
        if (p.nearClip!=CameraProjection{}.nearClip) allocated(yyjson_mut_obj_add_float(doc,camera,"nearClip",p.nearClip));
        if (p.farClip!=CameraProjection{}.farClip) allocated(yyjson_mut_obj_add_float(doc,camera,"farClip",p.farClip));
        if (p.orthographicHeight) allocated(yyjson_mut_obj_add_float(doc,camera,"orthographicHeight",p.orthographicHeight));
        if (p.aspectRatio) allocated(yyjson_mut_obj_add_float(doc,camera,"aspectRatio",p.aspectRatio));
        if (component.output!=CameraOutput::Automatic)
            allocated(yyjson_mut_obj_add_str(doc,camera,"output",cameraOutputs[uint32_t(component.output)]));
        if (component.priority) allocated(yyjson_mut_obj_add_uint(doc,camera,"priority",component.priority));
        if (component.viewport!=Camera{}.viewport) {
            auto* values=allocated(yyjson_mut_obj_add_arr(doc,camera,"viewport"));
            for (int n=0;n<4;++n) allocated(yyjson_mut_arr_add_float(doc,values,component.viewport[n]));
        }
    }
    if (object.light) writeLamp(doc,item,*object.light);
    if (object.particles) json::writeParticles(doc,item,*object.particles);
    if (object.body) writeBody(doc,item,*object.body);
    if (!object.scripts.empty()) {
        auto* scripts = allocated(yyjson_mut_obj_add_arr(doc,item,"scripts"));
        for (auto id : object.scripts) addId(doc,scripts,nullptr,id);
    }
    if (!object.scriptFields.empty()) {
        auto* values = allocated(yyjson_mut_obj_add_arr(doc,item,"scriptFields"));
        for (const auto& field : object.scriptFields.all()) writeField(doc,values,field);
    }
    return item;
}

size_t bindings(const Object& object) {
    return object.scripts.size()+object.scriptFields.all().size()*12+(object.particles ? 64 : 0)+(object.body ? 48+body::geometryBytes(object.body.get()->geometry)/4 : 0)+
           (object.mesh ? object.mesh->materials.size()+(object.mesh->motion.storageBytes()+object.mesh->attributes.storageBytes())/4 : 0);
}

bool largeScene(std::span<const Object> objects) {
    if (objects.size() > 4096) return true;
    size_t count{};
    for (const auto& object : objects) {
        count += bindings(object);
        if (count > maxBindings) return true;
    }
    return false;
}

// Keep one bounded batch of JSON nodes alive at a time. Material-heavy
// scenes can otherwise need hundreds of MiB of nodes for a compact file.
// yyjson writes each complete object, including all strings and components.
std::string appendRows(std::string result,std::span<const Object> objects,std::string_view suffix,auto write) {
    constexpr size_t batchSize = 128;
    bool newlines = true;
    char buffer[2048];
    for (size_t first = 0; first < objects.size();) {
        std::unique_ptr<yyjson_mut_doc,decltype(&yyjson_mut_doc_free)> tree(
            allocated(yyjson_mut_doc_new(nullptr)),yyjson_mut_doc_free);
        auto* doc = tree.get();
        const auto limit = std::min(first+batchSize,objects.size());
        // Each transform object needs 25 values (object, four fields,
        // their keys and sixteen matrix entries) and two decimal IDs.
        allocated(yyjson_mut_doc_set_val_pool_size(doc,(limit-first)*25));
        allocated(yyjson_mut_doc_set_str_pool_size(doc,(limit-first)*42));
        size_t count{};
        do {
            if (first) result.push_back(',');
            const auto& object = objects[first++];
            const auto* item = write(doc,object);
            count += bindings(object);
            // A common transform needs no output allocation. Larger
            // material lists and escaped names use the growable writer.
            auto length = yyjson_mut_val_write_buf(buffer,sizeof(buffer),item,YYJSON_WRITE_NOFLAG,nullptr);
            std::unique_ptr<char,decltype(&std::free)> large(nullptr,std::free);
            if (!length) large.reset(allocated(yyjson_mut_val_write(item,YYJSON_WRITE_NOFLAG,&length)));
            // Put each record on its own line for source control. The
            // writer escapes every newline in a string. Only the whitespace
            // we insert here can be removed to stay within the file limit.
            if (newlines && result.size()+length+suffix.size()+1 > jsonFileLimit) {
                std::erase(result,'\n');
                newlines = false;
            }
            if (newlines) result.push_back('\n');
            require(result.size()+length+suffix.size() <= jsonFileLimit,"JSON exceeds file size limit");
            result.append(large ? large.get() : buffer,length);
        } while (first < limit && count < maxBindings);
    }
    result += suffix;
    return result;
}

std::string appendObjects(std::string result, std::span<const Object> objects) {
    result += R"(,"objects":[)";
    return appendRows(std::move(result),objects,"]}",writeObject);
}

std::string encodeLarge(const Document& scene, unsigned version) {
    std::string result;
    result.reserve(scene.objects.size()*(jsonFileLimit/Document::maxObjects));
    result += R"({"cosmicScene":)";
    result += std::to_string(version);
    result += R"(,"lastId":")";
    result += std::to_string(scene.lastId);
    result.push_back('"');
    auto block=[&](const char* key,const auto& settings,auto write) {
        result += key;
        std::unique_ptr<yyjson_mut_doc,decltype(&yyjson_mut_doc_free)> header(
            allocated(yyjson_mut_doc_new(nullptr)),yyjson_mut_doc_free);
        const auto* value = write(header.get(),settings);
        size_t length{};
        std::unique_ptr<char,decltype(&std::free)> data(
            allocated(yyjson_mut_val_write(value,YYJSON_WRITE_NOFLAG,&length)),std::free);
        result.append(data.get(),length);
    };
    if (scene.physics) block(R"(,"physics":)",*scene.physics,writePhysics);
    if (scene.environment) block(R"(,"environment":)",*scene.environment,writeEnvironment);
    return appendObjects(std::move(result),scene.objects);
}
} // namespace

void validateScripts(std::span<const AssetId> scripts) {
    require(scripts.size() <= 64,"Too many scripts on an object");
    for (size_t i = 0; i < scripts.size(); ++i)
        require(scripts[i] && !std::ranges::contains(scripts.first(i),scripts[i]),"Invalid or duplicate script asset ID");
}

std::unique_ptr<TransformGraph> Document::compile(std::pmr::memory_resource* memory, uint32_t reserveSlots) const {
    require(objects.size() <= maxObjects,"Too many scene objects");
    if (environment) environment->validate();
    std::vector<Transform> transforms;
    transforms.reserve(objects.size());
    bool hasFields = false;
    size_t bodyCount{};
    ParticleBudget particleBudget;
    for (const auto& object : objects) {
        require(object.transform.id <= lastId,"Scene ID exceeds high water mark");
        object.validateComponents();
        particleBudget.reserve(object.particles.capacity());
        if (object.body) require(++bodyCount<=body::maxCount,"Physics body limit exceeded");
        hasFields |= !object.scriptFields.empty();
        transforms.push_back(object.transform);
    }
    auto graph = std::make_unique<TransformGraph>(transforms,memory,reserveSlots);
    if (hasFields || bodyCount)
        for (const auto& object : objects) {
            if (!object.scriptFields.empty()) object.scriptFields.validateReferences(*graph);
            if (object.body) object.body.validateReferences(object.transform.id,[&](ObjectId id) {
                const auto peer=graph->find(id);
                return peer && objects[peer.slot].body;
            });
        }
    return graph;
}

std::string Document::encode() const {
    (void)compile();
    return encodeValidated();
}

std::string Document::encodeValidated() const {
    unsigned version = environment ? (environment->extended() ? 7 : 5) : physics ? 4 : 1;
    for (const auto& object : objects) {
        if (object.nodeFlags) { version=11; break; }
        if (version<10 && needsVersionTen(object)) version=10;
        if (version<9 && needsVersionNine(object)) version=9;
        if (version<8 && object.particles) version=8;
        if (version<7 && needsVersionSeven(object)) version=7;
        if (version<6 && needsVersionSix(object)) version=6;
        if (version<5 && needsLightProfile(object)) version=5;
        if (version<3 && object.body) version=3;
        if (version<2 && !object.scriptFields.empty()) version=2;
    }
    if (largeScene(objects)) return encodeLarge(*this,version);
    std::unique_ptr<yyjson_mut_doc,decltype(&yyjson_mut_doc_free)> tree(
        allocated(yyjson_mut_doc_new(nullptr)),yyjson_mut_doc_free);
    auto* doc = tree.get();
    auto* root = allocated(yyjson_mut_obj(doc));
    yyjson_mut_doc_set_root(doc,root);
    allocated(yyjson_mut_obj_add_uint(doc,root,"cosmicScene",version));
    addId(doc,root,"lastId",lastId);
    if (physics) allocated(yyjson_mut_obj_add_val(doc,root,"physics",writePhysics(doc,*physics)));
    if (environment) allocated(yyjson_mut_obj_add_val(doc,root,"environment",writeEnvironment(doc,*environment)));
    auto* array = allocated(yyjson_mut_obj_add_arr(doc,root,"objects"));
    for (const auto& object : objects) allocated(yyjson_mut_arr_add_val(array,writeObject(doc,object)));
    return json::encode(doc,objects.size(),jsonFileLimit);
}

namespace {
Document parse(yyjson_doc* input,const LevelLimits* limits=nullptr,
               LevelCost* usage=nullptr,std::stop_token cancel={}) {
    std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> tree(input,yyjson_doc_free);
    require(bool(tree),"Malformed scene JSON");
    auto* root = yyjson_doc_get_root(tree.get());
    fields(root,{"cosmicScene","lastId","physics","environment","objects"});
    const auto* version = yyjson_obj_get(root,"cosmicScene");
    const auto format = yyjson_get_uint(version);
    require(yyjson_is_uint(version) && (format >= 1 && format <= 11),"Unsupported scene version");
    Document document;
    document.lastId = readId(yyjson_obj_get(root,"lastId"));
    if (auto* value = yyjson_obj_get(root,"physics")) {
        require(format>=4,"Scene physics settings require scene version 4 or later");
        document.physics = readPhysics(value);
    }
    if (auto* value=yyjson_obj_get(root,"environment")) {
        require(format>=5,"Scene lighting requires scene version 5 or later");
        document.environment=readEnvironment(value,format);
    }
    auto* items = yyjson_obj_get(root,"objects");
    require(yyjson_is_arr(items) && yyjson_arr_size(items) <= Document::maxObjects,"Invalid scene object array");
    const auto objectCount=yyjson_arr_size(items);
    if (limits) {
        if (cancel.stop_requested()) throw std::runtime_error("Level preparation cancelled");
        if (objectCount>limits->objects || objectCount>limits->documentBytes/sizeof(Object))
            throw std::length_error("Scene exceeds level capacity");
        usage->authored=uint32_t(objectCount);
    }
    document.objects.reserve(objectCount);
    size_t i{}, count{};
    yyjson_val* item{};
    yyjson_arr_foreach(items,i,count,item) {
        if (limits && !(i&255) && cancel.stop_requested())
            throw std::runtime_error("Level preparation cancelled");
        document.objects.push_back(readObject(item,format));
        if (limits) {
            const size_t charge=document.objects.back().storageBytes();
            if (charge>limits->documentBytes-usage->documentBytes)
                throw std::length_error("Scene exceeds level document budget");
            usage->documentBytes+=charge;
        }
    }
    return document;
}
} // namespace

namespace {
// Bound yyjson's data copy and value arrays independently of the object
// budget. These C callbacks must never throw. The reader grows its token
// array with realloc and retains the other blocks until the tree is ready.
struct ReaderBudget {
    size_t limit, used{}, peak{};
    static void* resize(void* context,void* pointer,size_t old,size_t bytes) noexcept {
        auto& b=*static_cast<ReaderBudget*>(context);
        if (old>b.used || bytes>b.limit-(b.used-old)) return nullptr;
        auto* p=std::realloc(pointer,bytes);
        if (p) {
            b.used=b.used-old+bytes;
            b.peak=std::max(b.peak,b.used);
        }
        return p;
    }
    static void* allocate(void* context,size_t bytes) noexcept { return resize(context,nullptr,0,bytes); }
};
} // namespace

Document Document::parseLevel(std::string_view input,const LevelLimits& limits,
                              LevelCost& usage,std::stop_token cancel) {
    require(!input.empty() && input.size()<=limits.inputBytes,"Invalid level file size");
    usage.inputBytes=input.size();
    ReaderBudget budget{limits.parserBytes};
    yyjson_alc allocator{ReaderBudget::allocate,ReaderBudget::resize,
                         [](void*,void* p) { std::free(p); },&budget};
    // Non-insitu reads leave caller storage unchanged. Keep both the
    // incremental parser and the decoded tree inside the allocator scope.
    auto* data=const_cast<char*>(input.data());
    constexpr size_t step=256*1024;
    yyjson_doc* tree{};
    yyjson_read_err error{};
    if (input.size()<=step) {
        tree=yyjson_read_opts(data,input.size(),0,&allocator,&error);
    } else {
        std::unique_ptr<yyjson_incr_state,decltype(&yyjson_incr_free)> state(
            yyjson_incr_new(data,input.size(),0,&allocator),yyjson_incr_free);
        if (!state) throw std::bad_alloc();
        for (size_t end=step;;end=std::min(end+step,input.size())) {
            if (cancel.stop_requested()) throw std::runtime_error("Level preparation cancelled");
            tree=yyjson_incr_read(state.get(),end,&error);
            if (tree || end==input.size() || error.code!=YYJSON_READ_ERROR_MORE) break;
        }
    }
    if (!tree && error.code==YYJSON_READ_ERROR_MEMORY_ALLOCATION) throw std::bad_alloc();
    usage.parserPeak=budget.peak;
    return parse(tree,&limits,&usage,cancel);
}

Document Document::parseBytes(std::string_view json) {
    require(!json.empty() && json.size() <= jsonFileLimit,"Invalid scene file size");
    return parse(yyjson_read(json.data(),json.size(),0));
}

Document Document::decode(std::string_view json) {
    auto document = parseBytes(json);
    (void)document.compile();
    return document;
}

Document Document::parseFile(const std::filesystem::path& path) {
    // The string owns the padding as well as the bytes. The parser can
    // unescape strings in place until parse() copies them into Objects.
    auto bytes = json::readFile(path,jsonFileLimit,YYJSON_PADDING_SIZE);
    return parse(yyjson_read_opts(bytes.data(),bytes.size()-YYJSON_PADDING_SIZE,
                                  YYJSON_READ_INSITU,nullptr,nullptr));
}

Document Document::load(const std::filesystem::path& path) {
    auto document = parseFile(path);
    (void)document.compile();
    return document;
}

void Document::saveNew(const std::filesystem::path& path) const {
    platform::writeNew(path,encode());
}

namespace {
// Placement rows carry the public float profile separately. Store the
// native lamp only when that projection would lose authored settings.
PointLight publicLamp(PointLight lamp) {
    lamp.innerRadians=float(lamp.innerRadians);
    lamp.outerRadians=float(lamp.outerRadians);
    lamp.emission.controls={};
    lamp.emission.falloff={};
    lamp.projectionMaterial=0;
    return lamp;
}
}

std::string detail::placementData(const Prefab& prefab) {
    const auto branch=prefab.objects();
    const auto meshData=[](const Object& row) {
        return row.mesh && (row.mesh->motion || !row.mesh->attributes.empty());
    };
    const auto lightData=[](const Object& row) {
        return row.light && publicLamp(*row.light)!=*row.light;
    };
    const auto hasData=[&](const Object& row) { return row.nodeFlags || row.mount || meshData(row) || lightData(row); };
    if (std::ranges::none_of(branch,hasData)) return {};
    return appendRows("[",branch,"]",[&](yyjson_mut_doc* doc,const Object& row) {
        if (!hasData(row)) return allocated(yyjson_mut_null(doc));
        auto* item=allocated(yyjson_mut_obj(doc));
        writeNodeProperties(doc,item,row);
        if (lightData(row)) writeLamp(doc,item,*row.light);
        if (meshData(row)) {
            auto* mesh=allocated(yyjson_mut_obj_add_obj(doc,item,"mesh"));
            addId(doc,mesh,"asset",row.mesh->asset);
            writeMeshProperties(doc,mesh,*row.mesh);
        }
        return item;
    });
}

void detail::restorePlacementData(std::span<Creation> objects,std::string_view bytes,PlacementPart part) {
    json::require(bytes.size()<=Prefab::maxBytes,"Placement data exceeds the scene budget");
    std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> tree(
        yyjson_read(bytes.data(),bytes.size(),0),yyjson_doc_free);
    json::require(bool(tree),"Malformed placement data");
    auto* rows=yyjson_doc_get_root(tree.get());
    json::require(yyjson_is_arr(rows) && yyjson_arr_size(rows)==objects.size(),"Expected one placement row per object");
    size_t i{},count{};
    yyjson_val* item{};
    yyjson_arr_foreach(rows,i,count,item) {
        if (yyjson_is_null(item)) continue;
        fields(item,{"visible","selectable","hoverable","inheritVisibility","actorMount","mesh","light"});
        auto& row=objects[i].object;
        if (part==PlacementPart::All) readNodeProperties(item,11,row);
        if (auto* light=yyjson_obj_get(item,"light"); light && part!=PlacementPart::Mesh) {
            auto lamp=readLamp(light,11);
            json::require(row.light && *row.light==publicLamp(lamp),"Placement light changed");
            row.light=lamp;
        }
        if (auto* mesh=yyjson_obj_get(item,"mesh"); mesh && part!=PlacementPart::Light) {
            fields(mesh,{"asset","instanceAttributes","instancePose","motion"});
            json::require(row.mesh && row.mesh->asset==readId(yyjson_obj_get(mesh,"asset")),"Placement mesh changed");
            readMeshProperties(mesh,*row.mesh);
        }
    }
}

bool detail::matchesLightDetails(const PointLight& current,std::string_view bytes) {
    const auto visible=publicLamp(current);
    if (bytes.empty()) return visible==current;
    std::array<Creation,1> drafts{};
    drafts.front().object.light=visible;
    restorePlacementData(drafts,bytes,PlacementPart::Light);
    return drafts.front().object.light==current;
}

std::string Prefab::encode() const {
    static_assert(Prefab::maxBytes==jsonFileLimit);
    require(!branch.empty(),"Empty prefab");
    std::unique_ptr<yyjson_mut_doc,decltype(&yyjson_mut_doc_free)> tree(
        allocated(yyjson_mut_doc_new(nullptr)),yyjson_mut_doc_free);
    auto* doc=tree.get();
    auto* root=allocated(yyjson_mut_obj(doc));
    yyjson_mut_doc_set_root(doc,root);
    const auto version=std::ranges::any_of(branch,[](const auto& item){return item.nodeFlags!=0;}) ? 8u :
                       std::ranges::any_of(branch,needsVersionTen) ? 7u :
                       std::ranges::any_of(branch,needsVersionNine) ? 6u :
                       std::ranges::any_of(branch,[](const auto& item){return bool(item.particles);}) ? 5u :
                       std::ranges::any_of(branch,needsVersionSeven) ? 4u :
                       std::ranges::any_of(branch,needsVersionSix) ? 3u :
                       std::ranges::any_of(branch,needsLightProfile) ? 2u : 1u;
    allocated(yyjson_mut_obj_add_uint(doc,root,"cosmicPrefab",version));
    addUuid(doc,root,"project",identity.project);
    addUuid(doc,root,"id",identity.id);
    allocated(yyjson_mut_obj_add_strn(doc,root,"name",identity.name.data(),identity.name.size()));
    auto* inputs=allocated(yyjson_mut_obj_add_arr(doc,root,"inputs"));
    for (size_t i=0; i<labels.size(); ++i) {
        auto* input=allocated(yyjson_mut_arr_add_obj(doc,inputs));
        addId(doc,input,"id",branch.size()+1+i);
        allocated(yyjson_mut_obj_add_strn(doc,input,"name",labels[i].data(),labels[i].size()));
    }
    if (labels.size()>4096 || largeScene(branch)) {
        // Append a bounded sequence of the same serialized object records
        // used for large scenes. Release the header tree before the first batch.
        size_t length{};
        std::unique_ptr<char,decltype(&std::free)> data(
            allocated(yyjson_mut_write(doc,YYJSON_WRITE_NOFLAG,&length)),std::free);
        require(length && length<=maxBytes && data.get()[length-1]=='}',"Invalid prefab header size");
        std::string header(data.get(),length-1);
        tree.reset();
        data.reset();
        return appendObjects(std::move(header),branch);
    }
    auto* array=allocated(yyjson_mut_obj_add_arr(doc,root,"objects"));
    for (const auto& object : branch) allocated(yyjson_mut_arr_add_val(array,writeObject(doc,object)));
    return json::encode(doc,branch.size(),maxBytes);
}

Prefab Prefab::decode(std::string_view bytes) {
    require(!bytes.empty() && bytes.size()<=maxBytes,"Invalid prefab file size");
    std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> tree(
        yyjson_read(bytes.data(),bytes.size(),0),yyjson_doc_free);
    require(bool(tree),"Malformed prefab JSON");
    auto* root=yyjson_doc_get_root(tree.get());
    fields(root,{"cosmicPrefab","project","id","name","inputs","objects"});
    const auto* version=yyjson_obj_get(root,"cosmicPrefab");
    const auto format=yyjson_get_uint(version);
    require(yyjson_is_uint(version) && (format>=1 && format<=8),"Unsupported prefab version");
    const auto name=text(yyjson_obj_get(root,"name"));
    require(name.size()<=maxNameBytes,"Prefab name too long");
    PrefabInfo info{PrefabInfo::parseId(text(yyjson_obj_get(root,"project"))),
                    PrefabInfo::parseId(text(yyjson_obj_get(root,"id"))),std::string(name)};
    auto* rows=yyjson_obj_get(root,"objects");
    auto* links=yyjson_obj_get(root,"inputs");
    const auto count=yyjson_arr_size(rows);
    require(count && count<=Document::maxObjects,"Invalid prefab object count");
    require(yyjson_is_arr(links) && yyjson_arr_size(links)<=Document::maxObjects-count,"Invalid prefab inputs");
    std::vector<std::string> names;
    names.reserve(yyjson_arr_size(links));
    size_t i{}, size{};
    yyjson_val* item{};
    yyjson_arr_foreach(links,i,size,item) {
        fields(item,{"id","name"});
        require(readId(yyjson_obj_get(item,"id"))==count+1+i,"Unexpected prefab input ID");
        const auto label=text(yyjson_obj_get(item,"name"));
        Object::validateName(label);
        names.emplace_back(label);
    }
    std::vector<Object> objects;
    objects.reserve(count);
    yyjson_arr_foreach(rows,i,size,item) objects.push_back(readObject(item,format+3));
    tree.reset();
    return Prefab(std::move(info),std::move(objects),std::move(names));
}

Prefab Prefab::load(const std::filesystem::path& path) {
    return decode(json::readFile(path,maxBytes));
}

void Prefab::saveNew(const std::filesystem::path& path) const {
    platform::writeNew(path,encode());
}

} // namespace cosmic::scene
