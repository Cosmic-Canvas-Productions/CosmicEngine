#include "MotionJson.h"

#include <glm/geometric.hpp>
#include <utility>

namespace cosmic::scene {
namespace {
constexpr size_t maxBytes=1u<<20, maxPins=65536, maxContacts=256;

bool finite(glm::vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

constexpr std::pair<const char*,float MeshMotion::*> numbers[]{
    {"anchored",&MeshMotion::anchored},{"gust",&MeshMotion::gust},{"frequency",&MeshMotion::frequency},
    {"wavelength",&MeshMotion::wavelength},{"flexibility",&MeshMotion::flexibility},{"exponent",&MeshMotion::exponent},
    {"massPerArea",&MeshMotion::massPerArea},{"stretch",&MeshMotion::stretch},{"bending",&MeshMotion::bending},
    {"damping",&MeshMotion::damping},{"pressure",&MeshMotion::pressure},{"skinFriction",&MeshMotion::skinFriction}
};

glm::vec3 readVector(yyjson_val* value) {
    json::require(yyjson_arr_size(value)==3,"Expected a three-component motion vector");
    return {json::scalar(yyjson_arr_get(value,0)),json::scalar(yyjson_arr_get(value,1)),json::scalar(yyjson_arr_get(value,2))};
}

void put(yyjson_mut_doc* doc,yyjson_mut_val* item,const char* key,glm::vec3 v) {
    auto* out=json::allocated(yyjson_mut_obj_add_arr(doc,item,key));
    for (float n:{v.x,v.y,v.z}) json::allocated(yyjson_mut_arr_add_float(doc,out,n));
}
} // namespace

MotionComponent::MotionComponent(MeshMotion settings) {
    settings.validate();
    data=std::make_shared<const MeshMotion>(std::move(settings));
}

size_t MeshMotion::storageBytes() const noexcept {
    return sizeof(MeshMotion)+pins.capacity()*sizeof(uint32_t)+contacts.capacity()*sizeof(FabricContact);
}

void MeshMotion::validate() const {
    using json::require;
    require(kind==Kind::Cloth || kind==Kind::Wind,"Unknown mesh motion");
    require(finite(axis) && glm::length(axis)>1e-6f && std::isfinite(glm::length(axis)),"Select a nonzero anchor axis");
    require((anchored>=0 && anchored<1) || (anchored==-1 && !pins.empty()),"Select an anchored fraction below one or explicit pins");
    require(pins.size()<=maxPins && std::ranges::is_sorted(pins) &&
            std::ranges::adjacent_find(pins)==pins.end(),"Mesh pins must be unique and in increasing order");
    require(finite(wind) && finite(gravity) && glm::length(wind)<=1000 && glm::length(gravity)<=1000,
            "Invalid world wind or gravity");
    require(gust>=0 && gust<=1 && frequency>=0 && frequency<=120 && wavelength>0 && std::isfinite(wavelength),
            "Invalid wind modulation");
    require(flexibility>=0 && std::isfinite(flexibility) && exponent>0 && std::isfinite(exponent),
            "Invalid wind bending response");
    for (float v : {massPerArea,stretch,bending,damping,pressure,skinFriction})
        require(std::isfinite(v) && v>=0,"Expected finite nonnegative physical cloth settings");
    require(massPerArea>0 && stretch>0,"Cloth needs positive mass per area and stiffness");
    require(contacts.size()<=maxContacts && (contacts.empty() || kind==Kind::Cloth),"Expected up to 256 cloth contacts");
    for (const auto& c:contacts) {
        require(c.friction>=0 && std::isfinite(c.friction) && std::isfinite(c.radius) && c.radius>=0 &&
                finite(c.center) && finite(c.normal) && std::isfinite(c.offset),"Invalid cloth contact");
        if (!c.radius) require(std::abs(glm::length(c.normal)-1.f)<.00004f,"Cloth plane normal must have unit length");
        const FabricContact defaults;
        require(c.radius ? c.normal==defaults.normal && c.offset==0 : c.center==defaults.center,"Ambiguous cloth contact shape");
    }
}

MeshMotion json::readMotion(yyjson_val* source) {
    fields(source,{"kind","axis","anchored","pins","wind","sceneWind","weld","gust","frequency","wavelength",
                   "flexibility","exponent","gravity","massPerArea","stretch","bending","damping","pressure",
                   "skinFriction","contacts"});
    MeshMotion result;
    const auto kind=text(yyjson_obj_get(source,"kind"));
    require(kind=="wind" || kind=="cloth","Expected wind or cloth mesh motion");
    if (kind=="cloth") result.kind=MeshMotion::Kind::Cloth;
    if (auto* v=yyjson_obj_get(source,"axis")) result.axis=readVector(v);
    if (auto* v=yyjson_obj_get(source,"wind")) result.wind=readVector(v);
    if (auto* v=yyjson_obj_get(source,"gravity")) result.gravity=readVector(v);
    if (auto* v=yyjson_obj_get(source,"sceneWind")) {
        require(yyjson_is_bool(v),"Expected sceneWind boolean");
        result.sceneWind=yyjson_get_bool(v);
    }
    if (auto* v=yyjson_obj_get(source,"weld")) {
        require(yyjson_is_bool(v),"Expected weld boolean");
        result.weld=yyjson_get_bool(v);
    }
    for (auto [key,field]:numbers) if (auto* v=yyjson_obj_get(source,key)) result.*field=scalar(v);
    if (auto* pins=yyjson_obj_get(source,"pins")) {
        require(yyjson_is_arr(pins) && yyjson_arr_size(pins)<=maxPins,"Too many or invalid vertex pins");
        result.pins.reserve(yyjson_arr_size(pins));
        size_t i{},count{};
        yyjson_val* pin{};
        yyjson_arr_foreach(pins,i,count,pin) {
            require(yyjson_is_uint(pin) && yyjson_get_uint(pin)<UINT32_MAX,"Invalid pinned vertex");
            result.pins.push_back(uint32_t(yyjson_get_uint(pin)));
        }
    }
    if (auto* contacts=yyjson_obj_get(source,"contacts")) {
        require(yyjson_is_arr(contacts) && yyjson_arr_size(contacts)<=maxContacts,"Too many or invalid cloth contacts");
        result.contacts.reserve(yyjson_arr_size(contacts));
        size_t i{},count{};
        yyjson_val* contact{};
        yyjson_arr_foreach(contacts,i,count,contact) {
            auto& c=result.contacts.emplace_back();
            if (auto* r=yyjson_obj_get(contact,"radius")) {
                fields(contact,{"center","radius","friction"});
                c.center=readVector(yyjson_obj_get(contact,"center"));
                c.radius=scalar(r);
                require(c.radius>0,"Expected a positive collision sphere radius");
            } else {
                fields(contact,{"normal","offset","friction"});
                c.normal=readVector(yyjson_obj_get(contact,"normal"));
                c.offset=scalar(yyjson_obj_get(contact,"offset"));
            }
            if (auto* v=yyjson_obj_get(contact,"friction")) c.friction=scalar(v);
        }
    }
    result.validate();
    return result;
}

yyjson_mut_val* json::writeMotion(yyjson_mut_doc* doc,const MeshMotion& value) {
    auto* out=allocated(yyjson_mut_obj(doc));
    allocated(yyjson_mut_obj_add_str(doc,out,"kind",value.kind==MeshMotion::Kind::Cloth ? "cloth" : "wind"));
    const MeshMotion initial;
    if (value.axis!=initial.axis) put(doc,out,"axis",value.axis);
    if (value.wind!=initial.wind) put(doc,out,"wind",value.wind);
    if (value.gravity!=initial.gravity) put(doc,out,"gravity",value.gravity);
    if (value.sceneWind) allocated(yyjson_mut_obj_add_bool(doc,out,"sceneWind",true));
    if (!value.weld) allocated(yyjson_mut_obj_add_bool(doc,out,"weld",false));
    for (auto [key,field]:numbers) if (value.*field!=initial.*field)
        allocated(yyjson_mut_obj_add_float(doc,out,key,value.*field));
    if (!value.pins.empty()) {
        auto* pins=allocated(yyjson_mut_obj_add_arr(doc,out,"pins"));
        for (auto pin:value.pins) allocated(yyjson_mut_arr_add_uint(doc,pins,pin));
    }
    if (!value.contacts.empty()) {
        auto* contacts=allocated(yyjson_mut_obj_add_arr(doc,out,"contacts"));
        for (const auto& c:value.contacts) {
            auto* contact=allocated(yyjson_mut_arr_add_obj(doc,contacts));
            if (c.radius) {
                put(doc,contact,"center",c.center);
                allocated(yyjson_mut_obj_add_float(doc,contact,"radius",c.radius));
            } else {
                put(doc,contact,"normal",c.normal);
                allocated(yyjson_mut_obj_add_float(doc,contact,"offset",c.offset));
            }
            allocated(yyjson_mut_obj_add_float(doc,contact,"friction",c.friction));
        }
    }
    return out;
}

std::string MeshMotion::encode() const {
    validate();
    std::unique_ptr<yyjson_mut_doc,decltype(&yyjson_mut_doc_free)> tree(
        json::allocated(yyjson_mut_doc_new(nullptr)),yyjson_mut_doc_free);
    yyjson_mut_doc_set_root(tree.get(),json::writeMotion(tree.get(),*this));
    return json::encode(tree.get(),pins.size(),maxBytes);
}

MeshMotion MeshMotion::decode(std::string_view bytes) {
    json::require(!bytes.empty() && bytes.size()<=maxBytes,"Invalid mesh motion size");
    std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)> tree(
        yyjson_read(bytes.data(),bytes.size(),0),yyjson_doc_free);
    json::require(bool(tree),"Malformed mesh motion");
    return json::readMotion(yyjson_doc_get_root(tree.get()));
}

} // namespace cosmic::scene
