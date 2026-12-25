#include "InstanceJson.h"
#include <Core/Utf8.h>

#include <cmath>
#include <limits>

namespace cosmic::scene {
using json::require;
using attributes::ChannelScalar;

InstanceAttributes::InstanceAttributes(std::vector<InstanceAttribute> fields,std::optional<InstancePose> pose) {
    if (fields.empty() && !pose) return;
    if (pose) {
        for (int i=0;i<4;++i) {
            for (int j=0;j<3;++j) require(std::isfinite(pose->local[i][j]),"Non-finite mesh instance placement");
            require(pose->local[i][3]==float(i==3),"Expected an affine mesh instance placement");
        }
    }
    std::ranges::sort(fields,{},&InstanceAttribute::name);
    std::string_view previous;
    for (const auto& entry:fields) {
        require(entry.name.starts_with("_") && validUtf8(entry.name) && entry.name!=previous,
                "Invalid or duplicate instance attribute name");
        require(entry.values.size()==attributes::width(entry.scalar,entry.rows,entry.columns,entry.normalized),
                "Incorrect instance attribute width");
        if (entry.scalar==ChannelScalar::Float32)
            for (uint32_t i=0;i<entry.rows*entry.columns;++i)
                require(std::isfinite(entry.component(i)),"Invalid instance attribute value");
        previous=entry.name;
    }
    data=std::make_shared<const Block>(std::move(fields),pose);
}

const InstanceAttribute* InstanceAttributes::find(std::string_view name) const {
    const auto list=all();
    const auto it=std::ranges::lower_bound(list,name,{},&InstanceAttribute::name);
    return it!=list.end() && it->name==name ? &*it : nullptr;
}

size_t InstanceAttributes::storageBytes() const noexcept {
    size_t bytes=data ? sizeof(Block) : 0;
    for (const auto& entry:all()) bytes+=sizeof(entry)+entry.name.size()+1+entry.values.size();
    return bytes;
}

bool InstanceAttributes::operator==(const InstanceAttributes& rhs) const {
    return data==rhs.data || (data && rhs.data && *data==*rhs.data);
}

namespace json {
namespace {
uint32_t readNatural(yyjson_val* v) {
    require(yyjson_is_uint(v) && yyjson_get_uint(v)<=UINT32_MAX,"Expected an unsigned attribute format field");
    return uint32_t(yyjson_get_uint(v));
}

template<class T>
void integer(uint8_t* out,const yyjson_val* v) {
    const auto number=yyjson_get_num(v);
    require(yyjson_is_int(v) && number>=std::numeric_limits<T>::lowest() && number<=std::numeric_limits<T>::max(),
            "Invalid integer instance attribute value");
    const auto value=static_cast<T>(number);
    std::memcpy(out,&value,sizeof(value));
}
} // namespace

InstanceAttributes readInstanceAttributes(yyjson_val* source,std::optional<InstancePose> pose) {
    if (!source) return InstanceAttributes({},pose);
    require(yyjson_is_arr(source) && yyjson_arr_size(source)>0,"Expected a nonempty instance attribute array");
    std::vector<InstanceAttribute> list;
    size_t i{},count{};
    yyjson_val* entry{};
    yyjson_arr_foreach(source,i,count,entry) {
        fields(entry,{"name","componentType","rows","columns","normalized","values"});
        auto& a=list.emplace_back();
        a.name=text(yyjson_obj_get(entry,"name"));
        a.scalar=ChannelScalar(readNatural(yyjson_obj_get(entry,"componentType")));
        a.rows=readNatural(yyjson_obj_get(entry,"rows"));
        a.columns=readNatural(yyjson_obj_get(entry,"columns"));
        const auto* flag=yyjson_obj_get(entry,"normalized");
        require(yyjson_is_bool(flag),"Expected a boolean instance normalization flag");
        a.normalized=yyjson_get_bool(flag);
        a.values.resize(attributes::width(a.scalar,a.rows,a.columns,a.normalized));
        auto* values=yyjson_obj_get(entry,"values");
        require(yyjson_arr_size(values)==a.rows*a.columns,"Expected one value for each instance attribute component");
        for (uint32_t j=0;j<a.rows*a.columns;++j) {
            const auto* v=yyjson_arr_get(values,j);
            auto* p=a.values.data()+j*attributes::scalarBytes(a.scalar);
            switch (a.scalar) {
            case ChannelScalar::Int8: integer<int8_t>(p,v); break;
            case ChannelScalar::UInt8: integer<uint8_t>(p,v); break;
            case ChannelScalar::Int16: integer<int16_t>(p,v); break;
            case ChannelScalar::UInt16: integer<uint16_t>(p,v); break;
            case ChannelScalar::UInt32: integer<uint32_t>(p,v); break;
            case ChannelScalar::Float32: {
                const float f=scalar(v);
                std::memcpy(p,&f,sizeof(f));
                break;
            }
            }
        }
    }
    return InstanceAttributes(std::move(list),pose);
}

yyjson_mut_val* writeInstanceAttributes(yyjson_mut_doc* doc,const InstanceAttributes& channels) {
    auto* out=allocated(yyjson_mut_arr(doc));
    for (const auto& a:channels.all()) {
        auto* entry=allocated(yyjson_mut_obj(doc));
        allocated(yyjson_mut_arr_add_val(out,entry));
        allocated(yyjson_mut_obj_add_strn(doc,entry,"name",a.name.data(),a.name.size()));
        allocated(yyjson_mut_obj_add_uint(doc,entry,"componentType",uint32_t(a.scalar)));
        allocated(yyjson_mut_obj_add_uint(doc,entry,"rows",a.rows));
        allocated(yyjson_mut_obj_add_uint(doc,entry,"columns",a.columns));
        allocated(yyjson_mut_obj_add_bool(doc,entry,"normalized",a.normalized));
        auto* values=allocated(yyjson_mut_obj_add_arr(doc,entry,"values"));
        for (uint32_t i=0;i<a.rows*a.columns;++i) {
            const auto v=attributes::component(a.values,a.scalar,false,i);
            if (a.scalar==ChannelScalar::Float32) allocated(yyjson_mut_arr_add_float(doc,values,float(v)));
            else allocated(yyjson_mut_arr_add_sint(doc,values,int64_t(v)));
        }
    }
    return out;
}
} // namespace json
} // namespace cosmic::scene
