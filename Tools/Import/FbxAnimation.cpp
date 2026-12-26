#include "FbxAnimation.hpp"
#include "SourceDocument.hpp"
#include <Animation/Rig.hpp>
#include <Animation/WeightCurves.hpp>
#include <Content/Detail.h>
#include <Scene/LightJson.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <set>
#include <stdexcept>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cosmic::authoring {
namespace {
using namespace content::detail;
using Val=yyjson_mut_val;
constexpr auto geometricTranslation="GeometricTranslation";
constexpr auto geometricRotation="GeometricRotation";
constexpr auto geometricScaling="GeometricScaling";

std::string str(ufbx_string value) {return value.length ? std::string(value.data,value.length) : std::string{};}
float real(double value) {
    require(std::isfinite(value) && std::abs(value)<=std::numeric_limits<float>::max(),"Nonfinite FBX animation value");
    return float(value);
}

struct Interval { double start,end,rate; };

// All nodes and shapes in a take share a time origin. Negative source
// times are common for pre-roll. Shift by the take's origin only when
// emitting relative seconds. Keep absolute times in the curve payloads.
Interval interval(const ufbx_anim& anim,double rate) {
    Interval result{anim.time_begin,anim.time_end,rate};
    if (result.end>result.start) return result;
    result.end=result.start;
    bool found=false;
    for (auto* layer:anim.layers)
        for (const auto& property:layer->anim_props) {
            if (!property.anim_value) continue;
            for (auto* axis:property.anim_value->curves) {
                if (!axis || !axis->keyframes.count) continue;
                const auto first=axis->keyframes.data[0].time;
                const auto last=axis->keyframes.data[axis->keyframes.count-1].time;
                result.start=found ? std::min(result.start,first) : first;
                result.end=found ? std::max(result.end,last) : last;
                found=true;
            }
        }
    return result;
}

using AppliedProperties=std::set<std::pair<uint32_t,std::string>>;

animation::ScalarCurve scalarCurve(const ufbx_anim_value& value,uint32_t& remaining,int axis=0,double unit=.01) {
    using namespace animation;
    ScalarCurve result;
    result.constant=value.default_value.v[axis]*unit;
    const auto* curve=value.curves[axis];
    if (!curve) return result;
    const auto extension=[](ufbx_extrapolation end) -> CurveEnd {
        switch (end.mode) {
        case UFBX_EXTRAPOLATION_CONSTANT: return {CurveOutside::Constant,end.repeat_count};
        case UFBX_EXTRAPOLATION_REPEAT: return {CurveOutside::Repeat,end.repeat_count};
        case UFBX_EXTRAPOLATION_MIRROR: return {CurveOutside::Mirror,end.repeat_count};
        case UFBX_EXTRAPOLATION_SLOPE: return {CurveOutside::Slope,end.repeat_count};
        case UFBX_EXTRAPOLATION_REPEAT_RELATIVE: return {CurveOutside::Relative,end.repeat_count};
        default: throw std::invalid_argument("Unknown FBX curve extrapolation");
        }
    };
    result.before=extension(curve->pre_extrapolation);
    result.after=extension(curve->post_extrapolation);
    require(curve->keyframes.count<=remaining,"Too many FBX animation keys");
    remaining-=uint32_t(curve->keyframes.count);
    result.keys.reserve(curve->keyframes.count);
    for (const auto& k:curve->keyframes) {
        auto& dst=result.keys.emplace_back();
        dst.time=k.time;
        dst.value=k.value*unit;
        dst.left={k.left.dx,k.left.dy*unit};
        dst.right={k.right.dx,k.right.dy*unit};
        switch (k.interpolation) {
        case UFBX_INTERPOLATION_CONSTANT_PREV: dst.mode=CurveMode::Hold; break;
        case UFBX_INTERPOLATION_CONSTANT_NEXT: dst.mode=CurveMode::Next; break;
        case UFBX_INTERPOLATION_LINEAR: dst.mode=CurveMode::Linear; break;
        case UFBX_INTERPOLATION_CUBIC: dst.mode=CurveMode::Bezier; break;
        default: throw std::invalid_argument("Unknown FBX curve interpolation");
        }
    }
    return result;
}

// Source property connections take precedence over local keys. If there
// is no terminal driver, ufbx evaluates the original property's own keys.
std::pair<const ufbx_element*,std::string> driverProperty(const ufbx_element& source,const char* key,
                                                        AppliedProperties& applied) {
    const auto* initial=ufbx_find_prop(&source.props,key);
    if (!initial || !(initial->flags&UFBX_PROP_FLAG_CONNECTED)) return {&source,key};
    std::string name=key;
    const auto* element=&source;
    AppliedProperties links;
    for (;;) {
        const auto* p=ufbx_find_prop(&element->props,name.c_str());
        if (!p || !(p->flags&UFBX_PROP_FLAG_CONNECTED)) break;
        const auto& incoming=element->connections_dst;
        const auto found=std::ranges::find_if(incoming,[&](const auto& link) {
            return link.src_prop.length && str(link.dst_prop)==name;
        });
        if (found==incoming.end() || !found->src) break;
        if (links.size()>1000 || !links.emplace(element->element_id,name).second)
            return {&source,key};
        name=str(found->src_prop);
        element=found->src;
    }
    applied.merge(links);
    return {element,name};
}

// A duplicated property can own a separate curve in the FBX file.
// Only count it as consumed if its entire authored track agrees.
bool sameScalar(const ufbx_anim_value& a,const ufbx_anim_value& b) {
    const auto* x=a.curves[0];
    const auto* y=b.curves[0];
    if (!x || !y || !x->keyframes.count || !y->keyframes.count)
        return (!x || !x->keyframes.count) && (!y || !y->keyframes.count) && a.default_value.x==b.default_value.x;
    if (x==y) return true;
    const auto same=[](ufbx_extrapolation left,ufbx_extrapolation right) {
        return left.mode==right.mode && left.repeat_count==right.repeat_count;
    };
    if (x->keyframes.count!=y->keyframes.count || !same(x->pre_extrapolation,y->pre_extrapolation) ||
        !same(x->post_extrapolation,y->post_extrapolation)) return false;
    for (size_t i=0;i<x->keyframes.count;++i) {
        const auto& p=x->keyframes.data[i];
        const auto& q=y->keyframes.data[i];
        if (p.time!=q.time || p.value!=q.value || p.interpolation!=q.interpolation ||
            p.left.dx!=q.left.dx || p.left.dy!=q.left.dy || p.right.dx!=q.right.dx || p.right.dy!=q.right.dy)
            return false;
    }
    return true;
}

template<class Layer>
void blend(Layer& target,const ufbx_anim_layer& layer,size_t index,uint32_t& keys,AppliedProperties& applied) {
    if (!index || !layer.blended) return;
    target.op=layer.additive ? animation::CurveOperation::Add : animation::CurveOperation::Blend;
    target.weight.constant=layer.weight;
    if (layer.weight_is_animated) {
        const auto* opacity=ufbx_find_anim_prop(&layer,&layer.element,UFBX_Weight);
        require(opacity && opacity->anim_value,"Missing FBX layer weight animation");
        target.weight=scalarCurve(*opacity->anim_value,keys);
        applied.emplace(layer.element_id,UFBX_Weight);
    }
}

animation::TransformTrack vectorTrack(const ufbx_element& element,const std::string& name,
        animation::TransformProperty property,bool nativeOrder,const ufbx_anim& anim,
        uint32_t& keys,uint32_t& layers,AppliedProperties& applied) {
    using namespace animation;
    using P=TransformProperty;
    const bool scale=property==P::Scaling || property==P::InheritedTranslation || property==P::ScaleFactor;
    const double base=name==UFBX_Lcl_Scaling || name==geometricScaling || name=="Scaling" ? 1 : 0;
    const ufbx_vec3 fallback{base,base,base};
    const auto value=ufbx_find_vec3(&element.props,name.c_str(),fallback);
    TransformTrack track;
    track.property=property;
    track.rest={value.x,value.y,value.z};
    if (name==UFBX_RotationOrder) track.rest={ufbx_find_real(&element.props,name.c_str(),0),0,0};
    for (size_t i=0;i<anim.layers.count;++i) {
        const auto* layer=anim.layers.data[i];
        const auto* prop=ufbx_find_anim_prop(layer,&element,name.c_str());
        if (!prop) continue;
        require(layers && prop->anim_value,"Excessive or missing FBX transform layer");
        --layers;
        auto& item=track.layers.emplace_back();
        for (int axis=0;axis<3;++axis) item.axes[axis]=scalarCurve(*prop->anim_value,keys,axis,1.);
        applied.emplace(element.element_id,name);
        blend(item,*layer,i,keys,applied);
        if (item.op==CurveOperation::Replace) continue;
        if (name==UFBX_Lcl_Rotation && layer->compose_rotation) {
            item.compose=true;
            if (!nativeOrder) track.composition=CurveComposition::Rotation;
        } else if (name==UFBX_Lcl_Scaling && layer->compose_scale) {
            item.compose=true;
            if (!scale) track.composition=CurveComposition::Scale;
        }
    }

    // A linked object's Euler order belongs to the driver, while the
    // resulting angles are interpreted in the destination node's order.
    if (track.composition==CurveComposition::Rotation) {
        const auto [provider,key]=driverProperty(element,UFBX_RotationOrder,applied);
        track.order=ufbx_find_real(&provider->props,key.c_str(),0);
        for (size_t i=0;i<anim.layers.count;++i) {
            const auto* layer=anim.layers.data[i];
            const auto* prop=ufbx_find_anim_prop(layer,provider,key.c_str());
            if (!prop) continue;
            require(layers && prop->anim_value,"Invalid FBX rotation order layer");
            --layers;
            auto& item=track.orderLayers.emplace_back();
            item.value=scalarCurve(*prop->anim_value,keys,0,1.);
            applied.emplace(provider->element_id,key);
            blend(item,*layer,i,keys,applied);
        }
    }
    return track;
}

std::optional<animation::WeightClip> weightClip(const FbxMorphSource& shape,const ufbx_anim& anim,
        const Interval& time,AppliedProperties& applied) {
    using namespace animation;
    WeightClip clip;
    clip.start=time.start;
    clip.end=time.end;
    clip.ticksPerSecond=time.rate;
    bool animated=false;
    uint32_t keys=Rig::maxKeys,layers=Rig::maxChannels;
    clip.drivers.reserve(shape.channels.size());
    for (auto* channel:shape.channels) {
        auto& d=clip.drivers.emplace_back();
        const auto [element,name]=driverProperty(channel->element,UFBX_DeformPercent,applied);
        d.rest=ufbx_find_real(&element->props,name.c_str(),channel->weight*100)*.01;
        for (const auto& key:channel->keyframes) d.thresholds.push_back(key.target_weight);
        if (name==UFBX_Lcl_Rotation || name==UFBX_Lcl_Scaling) {
            const auto kind=name==UFBX_Lcl_Rotation ? TransformProperty::Rotation : TransformProperty::Scaling;
            d.connected=vectorTrack(*element,name,kind,false,anim,keys,layers,applied);
            if (!d.connected->layers.empty()) animated=true;
            continue;
        }
        for (size_t i=0;i<anim.layers.count;++i) {
            const auto* layer=anim.layers.data[i];
            const auto* prop=ufbx_find_anim_prop(layer,element,name.c_str());
            if (!prop) continue;
            require(layers && prop->anim_value,"Excessive or missing FBX blend layer");
            --layers;
            animated=true;
            auto& item=d.layers.emplace_back();
            item.value=scalarCurve(*prop->anim_value,keys);
            applied.emplace(element->element_id,name);
            // Blender also links the same curve to a mesh property. This
            // duplicate is consumed only if its actual curve is identical.
            const auto alias=str(channel->name);
            const auto* copy=ufbx_find_anim_prop(layer,&shape.mesh.element,alias.c_str());
            if (copy && copy->anim_value && sameScalar(*copy->anim_value,*prop->anim_value))
                applied.emplace(shape.mesh.element_id,alias);
            blend(item,*layer,i,keys,applied);
        }
    }
    if (!animated) return {};
    return clip;
}

// Reuse the native scalar curve reader. A unit threshold makes the
// output the original FBX value, without resampling the key grid.
std::optional<animation::WeightClip> visibilityClip(const ufbx_node& node,const ufbx_anim& anim,
        const Interval& time,AppliedProperties& applied) {
    using namespace animation;
    const auto [element,name]=driverProperty(node.element,UFBX_Visibility,applied);
    WeightClip clip{time.start,time.end,time.rate};
    uint32_t keys=Rig::maxKeys,layers=Rig::maxChannels;
    auto& d=clip.drivers.emplace_back();
    d.rest=ufbx_find_real(&element->props,name.c_str(),1);
    if (name==UFBX_Lcl_Rotation || name==UFBX_Lcl_Scaling) {
        const auto kind=name==UFBX_Lcl_Rotation ? TransformProperty::Rotation : TransformProperty::Scaling;
        d.connected=vectorTrack(*element,name,kind,false,anim,keys,layers,applied);
        if (d.connected->layers.empty()) return {};
        // Vector drivers supply X in percentage units to the weight reader.
        d.thresholds={.01};
    } else {
        d.thresholds={1};
        for (size_t i=0;i<anim.layers.count;++i) {
            const auto* layer=anim.layers.data[i];
            const auto* prop=ufbx_find_anim_prop(layer,element,name.c_str());
            if (!prop) continue;
            require(layers && prop->anim_value,"Excessive or missing FBX visibility layer");
            --layers;
            auto& item=d.layers.emplace_back();
            item.value=scalarCurve(*prop->anim_value,keys,0,1);
            applied.emplace(element->element_id,name);
            blend(item,*layer,i,keys,applied);
        }
        if (d.layers.empty()) return {};
    }
    return clip;
}

// Resolve the authored layer stack independently on each scalar lane.
std::optional<animation::WeightClip> attributeClip(const ufbx_element& source,const char* key,
        double unit,uint32_t width,const ufbx_anim& anim,const Interval& time,AppliedProperties& applied) {
    using namespace animation;
    if (!key) return {};
    const auto [element,name]=driverProperty(source,key,applied);
    WeightClip clip{time.start,time.end,time.rate};
    uint32_t keys=Rig::maxKeys,layers=Rig::maxChannels;
    const auto* rest=ufbx_find_prop(&element->props,name.c_str());
    for (uint32_t lane=0;lane<width;++lane) {
        auto& d=clip.drivers.emplace_back();
        d.rest=rest ? rest->value_vec3.v[lane]*unit : 0.;
        if (name==UFBX_Lcl_Rotation || name==UFBX_Lcl_Scaling) {
            const auto kind=name==UFBX_Lcl_Rotation ? TransformProperty::Rotation : TransformProperty::Scaling;
            d.connected=vectorTrack(*element,name,kind,false,anim,keys,layers,applied);
            if (d.connected->layers.empty()) return {};
            d.axis=lane;
            d.thresholds={.01/unit};
            continue;
        }
        d.thresholds={1};
        for (size_t i=0;i<anim.layers.count;++i) {
            const auto* layer=anim.layers.data[i];
            const auto* prop=ufbx_find_anim_prop(layer,element,name.c_str());
            if (!prop) continue;
            require(layers && prop->anim_value,"Excessive or missing FBX property layer");
            --layers;
            auto& item=d.layers.emplace_back();
            item.value=scalarCurve(*prop->anim_value,keys,int(lane),unit);
            applied.emplace(element->element_id,name);
            blend(item,*layer,i,keys,applied);
        }
        if (d.layers.empty()) return {};
    }
    return clip;
}

// The original FBX placement owns the restriction. Split scale and
// geometric children inherit it, even when they host several attributes.
void emitVisibility(const ufbx_scene& source,SourceDocument& out,std::span<const uint8_t> animated) {
    constexpr auto feature="COSMIC_node_visibility";
    size_t i{},count{};
    Val* target{};
    yyjson_mut_arr_foreach(out.nodes,i,count,target) {
        if (i>=source.nodes.count) break;
        const auto& node=*source.nodes.data[i];
        AppliedProperties ignored;
        const auto [element,name]=driverProperty(node.element,UFBX_Visibility,ignored);
        const auto initial=ufbx_find_real(&element->props,name.c_str(),node.visible ? 1 : 0);
        const auto inherit=ufbx_find_int(&node.props,"Visibility Inheritance",
                                         ufbx_find_int(&node.props,"VisibilityInheritance",1));
        if (inherit && initial==1 && !animated[i]) continue;
        auto* extensions=yyjson_mut_obj_get(target,"extensions");
        if (!extensions) extensions=out.object(target,"extensions");
        if (!animated[i] && inherit && initial==0) {
            out.extension("KHR_node_visibility",true);
            auto* values=out.object(extensions,"KHR_node_visibility");
            scene::json::allocated(yyjson_mut_obj_add_bool(out.doc,values,"visible",false));
        } else {
            out.extension(feature,true);
            auto* values=out.object(extensions,feature);
            out.scalar(values,"value",initial);
            if (!inherit) scene::json::allocated(yyjson_mut_obj_add_bool(out.doc,values,"inherit",false));
        }
    }
}

struct Sampler {
    uint32_t input{},output{};
    const char* interpolation="LINEAR";
    std::optional<uint32_t> curves;
};

// A standard glTF sampler is exact for a set of independently scaled
// scalar curves sharing a key grid and an interpolation mode. Additional
// clocks, animated layers, weighted time handles and in-between shapes
// retain their native curves instead of receiving a sampled approximation.
const char* propertyType(uint32_t components) {
    constexpr std::array names{"","SCALAR","VEC2","VEC3","VEC4"};
    return names.at(components);
}

std::optional<Sampler> standardWeights(SourceDocument& out,const animation::WeightClip& clip,uint32_t components) {
    using namespace animation;
    std::optional<CurveMode> mode;
    const ScalarCurve* grid=nullptr;
    for (const auto& d:clip.drivers) {
        if (d.connected || d.transfer || d.thresholds.size()!=1 || d.thresholds.front()==0) return {};
        if (d.layers.empty()) continue;
        if (d.layers.size()!=1 || d.layers[0].op!=CurveOperation::Replace) return {};
        const auto& curve=d.layers[0].value;
        const auto& keys=curve.keys;
        if (keys.size()<2) continue;
        if (keys.front().time!=clip.start || keys.back().time!=clip.end) return {};
        if (!grid) grid=&curve;
        if (keys.size()!=grid->keys.size()) return {};
        for (size_t i=0;i<keys.size();++i) {
            const auto& a=keys[i];
            if (a.time!=grid->keys[i].time) return {};
            if (i+1==keys.size()) continue;
            const auto& b=keys[i+1];
            if (!mode) mode=a.mode;
            if (*mode!=a.mode || a.mode==CurveMode::Next) return {};
            const double third=(b.time-a.time)/3;
            if (a.mode==CurveMode::Bezier && (a.right.dx!=third || b.left.dx!=third)) return {};
        }
    }
    std::vector<float> times;
    if (grid) {
        for (const auto& k:grid->keys) {
            // A rounded time can move a step or shift a short ramp by most
            // of its length even if the two float keys remain distinct.
            const auto time=real(k.time-clip.start);
            if (double(time)!=k.time-clip.start || (!times.empty() && time<=times.back())) return {};
            times.push_back(time);
        }
    } else {
        times.push_back(0);
        if (clip.end>clip.start) times.push_back(real(clip.end-clip.start));
    }
    const bool cubic=mode==CurveMode::Bezier;
    const auto count=times.size()*clip.drivers.size()*(cubic ? 3 : 1);
    if (count>maxSource/sizeof(float)) return {};
    std::vector<float> values;
    values.reserve(count);
    for (size_t i=0;i<times.size();++i) {
        for (int side=cubic ? -1 : 0;side<=(cubic ? 1 : 0);++side) {
            for (const auto& d:clip.drivers) {
                double value=side ? 0. : d.rest;
                if (!d.layers.empty()) {
                    const auto& c=d.layers[0].value;
                    if (c.keys.empty()) value=side ? 0. : c.constant;
                    else if (c.keys.size()==1) value=side ? 0. : c.keys.front().value;
                    else {
                        const auto& k=c.keys[i];
                        if (!side) value=k.value;
                        else if (side<0 && i) value=k.left.dy/k.left.dx;
                        else if (side>0 && i+1<times.size()) value=k.right.dy/k.right.dx;
                    }
                }
                values.push_back(real(value/d.thresholds.front()));
            }
        }
    }
    const auto input=out.timeline(times);
    const auto output=out.accessor(std::as_bytes(std::span(values)),uint32_t(count/components),
                                   propertyType(components),5126);
    return Sampler{input,output,cubic ? "CUBICSPLINE" : mode==CurveMode::Hold ? "STEP" : "LINEAR"};
}

Sampler curveSampler(SourceDocument& out,std::span<const uint8_t> curves,uint32_t view,double duration,
                     uint32_t width,uint32_t components) {
    std::vector<float> times{0};
    if (duration>0) times.push_back(real(duration));
    std::vector<float> boundary(times.size()*width);
    for (size_t i=0;i<times.size();++i)
        animation::sampleWeightCurves(curves,times[i],std::span(boundary).subspan(i*width,width));
    const auto input=out.timeline(times);
    const auto output=out.accessor(std::as_bytes(std::span(boundary)),uint32_t(boundary.size()/components),
                                   propertyType(components),5126);
    return {input,output,"LINEAR",view};
}

Sampler weightSampler(SourceDocument& out,const animation::WeightClip& clip,uint32_t width,uint32_t components=1) {
    if (auto sampler=standardWeights(out,clip,components)) return *sampler;
    const auto curves=animation::encodeWeightCurves(clip);
    return curveSampler(out,curves,out.bufferView(std::as_bytes(std::span(curves))),clip.end-clip.start,width,components);
}

// Skip nodes outside the animated part of the graph. Connections can
// propagate an animated property to multiple nodes. Scale helpers also
// affect relatives that have no directly connected animation.
std::unordered_set<uint32_t> animatedElements(const ufbx_anim& anim) {
    std::unordered_set<uint32_t> result;
    std::vector<const ufbx_element*> pending;
    const auto visit=[&](const ufbx_element* element) {
        if (element && result.insert(element->element_id).second) pending.push_back(element);
    };
    for (auto* layer:anim.layers)
        for (const auto& property:layer->anim_props) visit(property.element);
    while (!pending.empty()) {
        auto* current=pending.back();
        pending.pop_back();
        for (const auto& link:current->connections_src)
            if (link.src_prop.length && link.dst_prop.length) visit(link.dst);
    }
    return result;
}

std::optional<animation::TransformClip> transformClip(const ufbx_node& node,const ufbx_anim& anim,
        const Interval& time,AppliedProperties& applied) {
    using namespace animation;
    using P=TransformProperty;
    TransformClip clip;
    clip.start=time.start;
    clip.end=time.end;
    clip.ticksPerSecond=time.rate;
    clip.rotationSpace=node.use_rotation_space;
    clip.mirrorAxis=uint32_t(node.adjust_mirror_axis);
    if (node.has_adjust_transform) {
        const auto t=node.adjust_pre_translation;
        const auto a=node.adjust_pre_rotation;
        const auto b=node.adjust_post_rotation;
        clip.preTranslation={t.x,t.y,t.z};
        clip.preRotation={a.x,a.y,a.z,a.w};
        clip.postRotation={b.x,b.y,b.z,b.w};
        clip.preScale=node.adjust_pre_scale;
        clip.postScale=node.adjust_post_scale;
        clip.translationScale=node.adjust_translation_scale;
    }

    bool animated=false;
    uint32_t keys=Rig::maxKeys,layers=Rig::maxChannels;
    const auto add=[&](const ufbx_node& provider,const char* key,P property) {
        const auto [element,name]=driverProperty(provider.element,key,applied);
        auto track=vectorTrack(*element,name,property,element==&node.element && property==P::Rotation,
                               anim,keys,layers,applied);
        const double base=property==P::Scaling || property==P::InheritedTranslation || property==P::ScaleFactor ? 1 : 0;
        if (!track.layers.empty()) animated=true;
        if (!track.layers.empty() || track.rest!=std::array{base,base,base})
            clip.tracks.push_back(std::move(track));
    };

    add(node,UFBX_RotationOrder,P::RotationOrder);
    add(node,UFBX_Lcl_Translation,P::Translation);
    add(node,UFBX_Lcl_Rotation,P::Rotation);
    add(node,UFBX_Lcl_Scaling,P::Scaling);
    add(node,UFBX_ScalingPivot,P::ScalePivot);
    add(node,UFBX_ScalingOffset,P::ScaleOffset);
    add(node,UFBX_RotationPivot,P::RotationPivot);
    add(node,UFBX_RotationOffset,P::RotationOffset);
    add(node,UFBX_PreRotation,P::PreRotation);
    add(node,UFBX_PostRotation,P::PostRotation);

    // The local pivot depends on the authored scale. Apply inherited
    // factors afterwards, including each ancestor's unit conversion.
    if (node.parent && node.inherit_mode!=UFBX_INHERIT_MODE_NORMAL) {
        const auto factors=[&](const ufbx_node* p,P kind) {
            uint32_t depth=0;
            double adjustment=1.;
            for (;p && !p->is_root;p=p->inherit_scale_node) {
                require(++depth<=1024,"Cyclic FBX scale inheritance");
                add(*p,UFBX_Lcl_Scaling,kind);
                if (p->has_adjust_transform) adjustment*=p->adjust_pre_scale*p->adjust_post_scale;
            }
            if (adjustment!=1.) {
                auto& track=clip.tracks.emplace_back();
                track.property=kind;
                track.rest.fill(adjustment);
            }
        };
        factors(node.parent,P::InheritedTranslation);
        factors(node.inherit_scale_node,P::ScaleFactor);
    }
    if (!animated) return {};
    return clip;
}

// A separated scale node needs neither rotations nor translation curves.
std::optional<animation::TransformClip> scaleClip(const animation::TransformClip& placement) {
    using P=animation::TransformProperty;
    animation::TransformClip result;
    result.start=placement.start;
    result.end=placement.end;
    result.ticksPerSecond=placement.ticksPerSecond;
    result.preScale=placement.preScale;
    result.postScale=placement.postScale;
    bool animated=false;
    for (const auto& track:placement.tracks)
        if (track.property==P::Scaling || track.property==P::ScaleFactor) {
            result.tracks.push_back(track);
            animated|=!track.layers.empty();
        }
    if (!animated) return {};
    return result;
}

std::optional<animation::TransformClip> geometryClip(const ufbx_node& node,const ufbx_anim& anim,
        const Interval& time,AppliedProperties& applied) {
    using namespace animation;
    using P=TransformProperty;
    TransformClip clip;
    clip.start=time.start;
    clip.end=time.end;
    clip.ticksPerSecond=time.rate;
    clip.rotationSpace=false; // Geometric rotation always uses XYZ.
    clip.mirrorAxis=uint32_t(node.adjust_mirror_axis);
    if (node.has_adjust_transform) clip.translationScale=node.adjust_translation_scale;

    uint32_t keys=Rig::maxKeys,layers=Rig::maxChannels;
    bool animated=false;
    const auto add=[&](const char* key,P property) {
        const auto [element,name]=driverProperty(node.element,key,applied);
        auto track=vectorTrack(*element,name,property,false,anim,keys,layers,applied);
        animated|=!track.layers.empty();
        clip.tracks.push_back(std::move(track));
    };
    add(geometricTranslation,P::Translation);
    add(geometricRotation,P::Rotation);
    add(geometricScaling,P::Scaling);
    if (!animated) return {};
    return clip;
}

// With fixed pivots, helper factors and rotation, a local transform is
// affine in translation and scale. The union of their authored breakpoints
// therefore suffices for glTF LINEAR, or STEP when all changing segments
// use hold. A rotating pivot or an animated factor breaks this property.
struct Grid {
    std::vector<double> keys;
    std::vector<float> relative;
    const char* mode="LINEAR";
};
std::optional<Grid> standardGrid(const animation::TransformClip& clip) {
    using namespace animation;
    using P=TransformProperty;
    Grid grid;
    grid.keys={clip.start,clip.end};
    std::optional<CurveMode> mode;
    for (const auto& track:clip.tracks) {
        if (track.layers.empty()) continue;
        if (track.layers.size()!=1 || track.layers[0].op!=CurveOperation::Replace) return {};
        for (const auto& curve:track.layers[0].axes) {
            const auto& keys=curve.keys;
            if (keys.size()<2) continue;
            if ((keys.front().time>clip.start && curve.before.mode!=CurveOutside::Constant) ||
                (keys.back().time<clip.end && curve.after.mode!=CurveOutside::Constant)) return {};
            for (size_t i=1;i<keys.size();++i) {
                const auto& a=keys[i-1];
                const auto& b=keys[i];
                if (b.time<=a.time) return {};
                if (a.value==b.value && (a.mode!=CurveMode::Bezier || (a.right.dy==0 && b.left.dy==0)))
                    continue;
                if (track.property!=P::Translation && track.property!=P::Scaling) return {};
                if (a.mode!=CurveMode::Linear && a.mode!=CurveMode::Hold) return {};
                if (mode && *mode!=a.mode) return {};
                mode=a.mode;
                if (a.time>clip.start && a.time<clip.end) grid.keys.push_back(a.time);
                if (b.time>clip.start && b.time<clip.end) grid.keys.push_back(b.time);
            }
        }
    }
    std::ranges::sort(grid.keys);
    grid.keys.erase(std::unique(grid.keys.begin(),grid.keys.end()),grid.keys.end());
    if (grid.keys.size()>Rig::maxKeys/3) return {};
    if (mode==CurveMode::Hold) grid.mode="STEP";
    for (double t:grid.keys) {
        const auto relative=t-clip.start;
        const auto seconds=real(relative);
        if (double(seconds)!=relative || (!grid.relative.empty() && seconds<=grid.relative.back())) return {};
        grid.relative.push_back(seconds);
    }
    return grid;
}

struct Take {
    SourceDocument& out;
    Val *channels,*samplers;

    uint64_t sampler(const Sampler& data) const {
        const auto id=yyjson_mut_arr_size(samplers);
        auto* entry=out.object(samplers);
        out.number(entry,"input",data.input);
        out.number(entry,"output",data.output);
        out.text(entry,"interpolation",data.interpolation);
        return id;
    }
    void bind(uint32_t node,const char* path,uint64_t id,const Sampler& data,const char* extension) const {
        auto* channel=out.object(channels);
        out.number(channel,"sampler",id);
        auto* binding=out.object(channel,"target");
        out.number(binding,"node",node);
        out.text(binding,"path",path);
        if (data.curves) {
            auto* payload=out.object(out.object(channel,"extensions"),extension);
            out.number(payload,"bufferView",*data.curves);
        }
    }
    void parameter(const std::string& path,const Sampler& data) const {
        out.extension("KHR_animation_pointer",true);
        auto* channel=out.object(channels);
        out.number(channel,"sampler",sampler(data));
        auto* target=out.object(channel,"target");
        out.text(target,"path","pointer");
        auto* address=out.object(out.object(target,"extensions"),"KHR_animation_pointer");
        out.text(address,"pointer",path);
        if (data.curves) {
            out.extension("COSMIC_parameter_curves",true);
            auto* payload=out.object(out.object(channel,"extensions"),"COSMIC_parameter_curves");
            out.number(payload,"bufferView",*data.curves);
        }
    }
    bool transform(const ufbx_node& node,uint32_t target,const ufbx_anim& anim,
                   const animation::TransformClip& clip,bool precise=false) const {
        const auto emit=[&](uint32_t input,const auto& values,const char* path,const char* type,
                            const char* mode,std::optional<uint32_t> curves={}) {
            const uint32_t output=out.accessor(std::as_bytes(std::span(values)),uint32_t(values.size()),type,5126);
            const Sampler data{input,output,mode,curves};
            bind(target,path,sampler(data),data,"COSMIC_transform_curves");
        };
        std::vector<std::array<float,3>> translations;
        // ufbx_evaluate_transform samples local TRS only. Split, inherited
        // and geometric transforms require their complete property curves.
        const bool direct=!precise && node.typed_id==target && !clip.omitScale &&
                          node.inherit_mode==UFBX_INHERIT_MODE_NORMAL;
        if (const auto grid=direct ? standardGrid(clip) : std::nullopt) {
            std::vector<std::array<float,4>> rotations;
            std::vector<std::array<float,3>> scales;
            for (double t:grid->keys) {
                const auto v=ufbx_evaluate_transform(&anim,&node,t);
                const auto p=v.translation;
                const auto q=v.rotation;
                const auto s=v.scale;
                translations.push_back({real(p.x),real(p.y),real(p.z)});
                rotations.push_back({real(q.x),real(q.y),real(q.z),real(q.w)});
                scales.push_back({real(s.x),real(s.y),real(s.z)});
            }
            const auto input=out.timeline(grid->relative);
            emit(input,translations,"translation","VEC3",grid->mode);
            emit(input,rotations,"rotation","VEC4",grid->mode);
            emit(input,scales,"scale","VEC3",grid->mode);
            return false;
        }
        // One channel owns all three local components. Two translation
        // samples declare its clock and let the reader verify the binding.
        const auto bytes=animation::encodeTransformCurves(clip);
        std::vector<float> times{0};
        if (clip.end>clip.start) times.push_back(real(clip.end-clip.start));
        for (const auto t:times) {
            const auto p=animation::sampleTransformCurves(bytes,t).translation;
            translations.push_back({p.x,p.y,p.z});
        }
        const auto payload=out.bufferView(std::as_bytes(std::span(bytes)));
        emit(out.timeline(times),translations,"translation","VEC3","LINEAR",payload);
        return true;
    }
};

// A material can be shared by several nodes. Publish a single channel
// per destination property, joining independent source lanes without
// moving their handles or sampling them on an artificial time grid.
template<class Open>
void materialChannels(const FbxMaterialSource& item,const ufbx_anim& anim,const Interval& time,
                      AppliedProperties& applied,Take& take,const Open& open) {
    using namespace animation;
    const auto& m=*item.material;
    auto read=[&](const char* key,uint32_t width=1,double unit=1.) {
        return attributeClip(m.element,key,unit,width,anim,time,applied);
    };
    const auto material="/materials/"+std::to_string(item.index)+"/";
    const std::string pbr="pbrMetallicRoughness/";
    const std::string spec="extensions/KHR_materials_pbrSpecularGlossiness/";
    const auto emit=[&](const std::string& path,const WeightClip& clip) {
        open();
        const auto width=uint32_t(clip.drivers.size());
        require(width && width<=4,"Invalid animated material input");
        take.parameter(material+path,weightSampler(take.out,clip,width,width));
    };
    auto transfer=[](WeightDriver& input,CurveResponse response,double gain,double bias,
                     CurveCombine combine=CurveCombine::Single,const WeightDriver* other=nullptr) {
        if (response==CurveResponse::Direct && gain==1 && bias==0 && !other) return;
        auto options=std::make_shared<WeightTransfer>();
        options->gain=gain;
        options->bias=bias;
        options->response=response;
        options->combine=combine;
        if (other) options->other=*other;
        input.thresholds={1};
        input.transfer=std::move(options);
    };
    auto constant=[](double value) {
        WeightDriver lane;
        lane.rest=value;
        lane.thresholds={1};
        return lane;
    };
    auto tint=[&](const char* paint,const char* power,const std::array<double,3>& rest,
                  double weight,const std::string& path,bool diffuse) {
        const auto rgb=read(paint,3),strength=read(power),alpha=read(diffuse ? item.opacity : nullptr);
        if (!rgb && !strength && !alpha) return;
        WeightClip clip{time.start,time.end,time.rate};
        for (size_t i=0;i<3;++i) {
            auto& lane=clip.drivers.emplace_back(rgb ? rgb->drivers[i] : constant(rest[i]));
            if (strength)
                transfer(lane,CurveResponse::Direct,1,0,CurveCombine::Product,&strength->drivers.front());
            else transfer(lane,CurveResponse::Direct,weight,0);
        }
        if (diffuse) {
            if (item.linearFallback) {
                // RGB can exceed glTF's unit range. Place those curves
                // on the linear extension and retain normalized RGB on
                // the standard VEC4 when it carries an opacity curve.
                if (rgb || strength) emit("extensions/COSMIC_material_maps/linearColorFactor",clip);
                if (!alpha) return;
                for (size_t i=0;i<3;++i) clip.drivers[i]=constant((*item.linearFallback)[i]);
            }
            auto& lane=clip.drivers.emplace_back(alpha ? alpha->drivers.front() : constant(item.alpha));
            if (alpha && item.transparent) transfer(lane,CurveResponse::Direct,-1,1);
        }
        emit(path,clip);
    };
    const auto weight=[](const ufbx_material_map& factor) {
        return factor.has_value ? double(factor.value_real) : 1.;
    };
    tint(item.color,item.intensity,item.base,item.baseWeight,
         item.specGloss ? spec+"diffuseFactor" : pbr+"baseColorFactor",true);
    if (!item.unlit) {
        const auto channel=[&](const char* key,const char* path,uint32_t width=1) {
            if (const auto input=read(key,width)) emit(path,*input);
        };
        if (item.absolute)
            tint(item.specular,item.reflectivity,item.reflection,item.reflectionWeight,
                 item.specGloss ? spec+"specularFactor" : "extensions/KHR_materials_specular/specularColorFactor",false);
        else {
            channel(item.specular,"extensions/KHR_materials_specular/specularColorFactor",3);
            channel(item.reflectivity,"extensions/KHR_materials_specular/specularFactor");
        }
        if (auto finish=read(item.finish)) {
            const bool complement=item.specGloss!=item.gloss;
            const auto response=item.phong ? CurveResponse::PhongRoughness :
                m.shader_type==UFBX_SHADER_BLENDER_PHONG ? CurveResponse::InvertedRootPercent : CurveResponse::Direct;
            transfer(finish->drivers.front(),response,complement ? -1. : 1.,complement ? 1. : 0.);
            emit(item.specGloss ? spec+"glossinessFactor" : pbr+"roughnessFactor",*finish);
        }
        if (!item.specGloss)
            if (const auto metal=read(item.metal)) emit(pbr+"metallicFactor",*metal);
        channel(item.coat,"extensions/KHR_materials_clearcoat/clearcoatFactor");
        if (auto finish=read(item.coatFinish)) {
            if (item.coatGloss) transfer(finish->drivers.front(),CurveResponse::Direct,-1,1);
            emit("extensions/KHR_materials_clearcoat/clearcoatRoughnessFactor",*finish);
        }
        channel(item.transmission,"extensions/KHR_materials_transmission/transmissionFactor");
        channel(item.ior,"extensions/KHR_materials_ior/ior");
        if (item.sheen || item.sheenColor) {
            const auto& cloth=m.pbr.sheen_color;
            const auto rgb=cloth.has_value ? cloth.value_vec3 : ufbx_vec3{1,1,1};
            tint(item.sheenColor,item.sheen,{rgb.x,rgb.y,rgb.z},weight(m.pbr.sheen_factor),
                 "extensions/KHR_materials_sheen/sheenColorFactor",false);
        }
        channel(item.sheenFinish,"extensions/KHR_materials_sheen/sheenRoughnessFactor");
        channel(item.film,"extensions/KHR_materials_iridescence/iridescenceFactor");
        channel(item.filmIor,"extensions/KHR_materials_iridescence/iridescenceIor");
        const auto nm=m.shader_type==UFBX_SHADER_OPENPBR_MATERIAL ? 1000. : 1.;
        if (const auto thickness=read(item.filmDepth,1,nm)) {
            if (!item.filmDepthMap)
                emit("extensions/KHR_materials_iridescence/iridescenceThicknessMinimum",*thickness);
            emit("extensions/KHR_materials_iridescence/iridescenceThicknessMaximum",*thickness);
        }
        auto strength=read(item.anisotropy),direction=read(item.rotation);
        if (strength || direction) {
            const auto& turns=m.pbr.specular_rotation;
            const auto fixed=item.rotationMap || !turns.has_value ? 0. : turns.value_real;
            if (!direction) direction=WeightClip{time.start,time.end,time.rate,{constant(fixed)}};
            constexpr auto circle=2*std::numbers::pi;
            auto& angle=direction->drivers.front();
            if (strength) {
                auto& weightLane=strength->drivers.front();
                transfer(angle,CurveResponse::Direct,circle,0,CurveCombine::AnisotropyDirection,&weightLane);
                transfer(weightLane,CurveResponse::Absolute,1,0);
                emit("extensions/KHR_materials_anisotropy/anisotropyStrength",*strength);
            } else {
                const auto& amount=m.pbr.specular_anisotropy;
                transfer(angle,CurveResponse::Direct,circle,amount.has_value && amount.value_real<0 ? circle*.25 : 0.);
            }
            emit("extensions/KHR_materials_anisotropy/anisotropyRotation",*direction);
        }
        if (const auto color=read(item.emission,3,1/item.emissionScale)) emit("emissiveFactor",*color);
        const auto luminance=read(item.luminance);
        if (luminance || item.restLuminance!=1) {
            auto power=read(item.power);
            if (power || luminance) {
                if (!power) power=WeightClip{time.start,time.end,time.rate,{constant(item.restPower)}};
                auto& lane=power->drivers.front();
                if (luminance)
                    transfer(lane,CurveResponse::Direct,item.emissionScale,0,CurveCombine::Product,&luminance->drivers.front());
                else transfer(lane,CurveResponse::Direct,item.emissionScale*item.restLuminance,0);
                emit("extensions/KHR_materials_emissive_strength/emissiveStrength",*power);
            }
        } else if (const auto power=read(item.power,1,item.emissionScale)) {
            emit("extensions/KHR_materials_emissive_strength/emissiveStrength",*power);
        }
    }
    for (const auto& map:item.textures) {
        const auto& key=map.socket;
        std::string path;
        if (key.starts_with("extensions/COSMIC_material_maps/expressions/")) path=key;
        else if (key=="diffuseTexture" || key=="specularGlossinessTexture") path=spec+key;
        else if (key=="baseColorTexture" && !item.specGloss) path=pbr+key;
        else if (key=="normalTexture" || key=="emissiveTexture" || key=="occlusionTexture") path=key;
        else if (key.starts_with("clearcoat")) path="extensions/KHR_materials_clearcoat/"+key;
        else if (key=="specularTexture" || key=="specularColorTexture") path="extensions/KHR_materials_specular/"+key;
        else if (key=="transmissionTexture") path="extensions/KHR_materials_transmission/"+key;
        else if (key=="sheenColorTexture" || key=="sheenRoughnessTexture") path="extensions/KHR_materials_sheen/"+key;
        else if (key=="anisotropyTexture") path="extensions/KHR_materials_anisotropy/"+key;
        else if (key=="iridescenceTexture" || key=="iridescenceThicknessTexture")
            path="extensions/KHR_materials_iridescence/"+key;
        else if (key=="opacityTexture" || key=="roughnessTexture" || key=="metallicTexture" ||
                 key=="heightTexture" || key=="shininessTexture") path="extensions/COSMIC_material_maps/"+key;
        else continue;
        std::vector<TextureLayer> placements;
        placements.reserve(map.layers.size());
        uint32_t keys=Rig::maxKeys,layers=Rig::maxChannels;
        bool animated=false;
        for (const auto* t:map.layers) {
            auto& stage=placements.emplace_back();
            auto& clip=stage.placement;
            clip.start=time.start;
            clip.end=time.end;
            clip.ticksPerSecond=time.rate;
            clip.rotationSpace=false;
            const auto add=[&](const char* property,TransformProperty kind) {
                const auto [element,name]=driverProperty(t->element,property,applied);
                auto track=vectorTrack(*element,name,kind,false,anim,keys,layers,applied);
                animated|=!track.layers.empty();
                clip.tracks.push_back(std::move(track));
            };
            add("Translation",TransformProperty::Translation);
            add("Rotation",TransformProperty::Rotation);
            add("Scaling",TransformProperty::Scaling);
            add("TextureRotationPivot",TransformProperty::RotationPivot);
            add("TextureScalingPivot",TransformProperty::ScalePivot);
            if (auto swap=attributeClip(t->element,"UVSwap",1.,1,anim,time,applied)) {
                animated=true;
                stage.swapUV=std::move(swap->drivers.front());
            } else if (ufbx_find_int(&t->props,"UVSwap",0)) stage.swapUV.emplace().rest=1.;
        }
        if (!animated) continue;
        open();
        const auto curves=encodeTextureLayers(placements,map.uvAngle);
        const auto view=take.out.bufferView(std::as_bytes(std::span(curves)));
        const auto extension=material+path+"/extensions/";
        take.parameter(extension+"KHR_texture_transform/offset",
                       curveSampler(take.out,curves,view,time.end-time.start,2,2));
        take.parameter(extension+"COSMIC_texture_basis/basis",
                       curveSampler(take.out,curves,view,time.end-time.start,4,4));
    }
}

} // namespace

// FBX permits HDR colors. Carry a single power-of-two factor per source
// across every take so KHR's unit RGB range cannot clip energy or alter
// a curve's shape. The reciprocal scales cancel in color * intensity.
double fbxLightColorScale(const ufbx_scene& source,const ufbx_light& lamp) {
    return fbxColorScale(source,lamp.element,"Color",std::max({1.,double(lamp.color.x),double(lamp.color.y),double(lamp.color.z)}));
}

double fbxColorScale(const ufbx_scene& source,const ufbx_element& provider,const char* key,double peak) {
    AppliedProperties links;
    const auto [element,name]=driverProperty(provider,key,links);
    for (const auto* layer:source.anim_layers) {
        const auto* prop=ufbx_find_anim_prop(layer,element,name.c_str());
        if (!prop || !prop->anim_value) continue;
        const auto& value=*prop->anim_value;
        for (int lane=0;lane<3;++lane) {
            peak=std::max(peak,double(value.default_value.v[lane]));
            if (const auto* curve=value.curves[lane])
                for (const auto& k:curve->keyframes) peak=std::max(peak,double(k.value));
        }
    }
    if (peak<=1) return 1;
    int exponent{};
    const auto fraction=std::frexp(peak,&exponent);
    return std::ldexp(1.,exponent-int(fraction==.5));
}

// Choose the RGB binding for the whole material before writing any
// take. Even a take boundary can fall between keys, so an envelope of
// the key values alone cannot establish that the sampler fits [0,1].
bool fbxExtendedTint(const ufbx_scene& source,const ufbx_element& provider,const char* key,uint32_t width) {
    if (!key) return false;
    AppliedProperties links;
    const auto [element,name]=driverProperty(provider,key,links);
    const auto unbounded=[](ufbx_extrapolation end) {
        return end.mode==UFBX_EXTRAPOLATION_SLOPE || end.mode==UFBX_EXTRAPOLATION_REPEAT_RELATIVE;
    };
    for (const auto* stack:source.anim_stacks) {
        if (!stack->layers.count) continue;
        const auto& layers=stack->anim->layers;
        for (size_t i=0;i<layers.count;++i) {
            const auto* layer=layers.data[i];
            const auto* prop=ufbx_find_anim_prop(layer,element,name.c_str());
            if (!prop || !prop->anim_value) continue;
            // The first layer replaces the rest value. Ordinary opacity
            // blends stay within their inputs. Sums and composed vector
            // drivers have no such guarantee, even with unit keys.
            if (i && layer->blended && (layer->additive || name==UFBX_Lcl_Rotation || name==UFBX_Lcl_Scaling))
                return true;
            const auto& value=*prop->anim_value;
            for (uint32_t lane=0;lane<width;++lane) {
                if (value.default_value.v[lane]>1.) return true;
                const auto* curve=value.curves[lane];
                if (!curve) continue;
                if (unbounded(curve->pre_extrapolation) || unbounded(curve->post_extrapolation)) return true;
                const ufbx_keyframe* prior=nullptr;
                for (const auto& k:curve->keyframes) {
                    if (k.value>1.) return true;
                    if (prior && prior->interpolation==UFBX_INTERPOLATION_CUBIC && k.time>prior->time &&
                        animation::rangeOfCubic(prior->value,prior->value+prior->right.dy,
                                                k.value-k.left.dy,k.value).second>1.) return true;
                    prior=&k;
                }
            }
        }
    }
    return false;
}

bool hasFbxGeometryTransform(const ufbx_node& node) {
    if (node.has_geometry_transform) return true;
    for (auto* key:{geometricTranslation,geometricRotation,geometricScaling}) {
        const auto* p=ufbx_find_prop(&node.props,key);
        if (p && (p->flags&(UFBX_PROP_FLAG_ANIMATED|UFBX_PROP_FLAG_CONNECTED))) return true;
    }
    return false;
}


FbxMaterialSource fbxMaterialSource(const ufbx_material& m,uint32_t index) {
    FbxMaterialSource t{&m,index};
    if (!m.props.num_animated && std::ranges::none_of(m.props.props,[](const auto& p) {
            return (p.flags&(UFBX_PROP_FLAG_CONNECTED|UFBX_PROP_FLAG_ANIMATED))!=0;
        })) return t;
    // Resolve the winning socket in the same shader schema as ufbx's
    // material maps. A static winner suppresses an older fallback curve.
    const std::string prefix=str(m.shader_prop_prefix);
    auto property=[&](const char* name,const char* fallback=nullptr)->const ufbx_prop* {
        for (auto* alias:{name,fallback}) {
            if (!alias) continue;
            // A binding table may list several material properties for
            // one semantic. ufbx reads them in declaration order, with
            // the last numeric value winning over missing entries and
            // texture references. Select that same driver for the clip.
            if (m.shader) {
                const auto bindings=ufbx_find_shader_prop_bindings(m.shader,alias);
                for (auto n=bindings.count;n>0;--n) {
                    const auto key=bindings.data[n-1].material_prop;
                    const auto* p=ufbx_find_prop_len(&m.props,key.data,key.length);
                    if (p && p->type!=UFBX_PROP_REFERENCE) return p;
                }
                if (bindings.count) continue;
            }
            const auto key=prefix+alias;
            if (const auto* p=ufbx_find_prop(&m.props,key.c_str());p && p->type!=UFBX_PROP_REFERENCE) return p;
        }
        return nullptr;
    };
    auto field=[&](const char* name,const char* fallback=nullptr)->const char* {
        const auto* p=property(name,fallback);
        return p && (p->flags&(UFBX_PROP_FLAG_CONNECTED|UFBX_PROP_FLAG_ANIMATED)) ? p->name.data : nullptr;
    };
    switch (m.shader_type) {
    case UFBX_SHADER_BLENDER_PHONG:
        // The Principled mapping omits legacy weights and reflectance.
        // Explicit FBX drivers on those properties still belong to the
        // material, independently of any connected image and its UVs.
        t.metal=field("ReflectionFactor");
        [[fallthrough]];
    case UFBX_SHADER_FBX_PHONG:
        t.phong=m.shader_type==UFBX_SHADER_FBX_PHONG;
        t.specular=field("SpecularColor","Specular");
        t.reflectivity=field("SpecularFactor");
        t.finish=field("ShininessExponent","Shininess");
        [[fallthrough]];
    case UFBX_SHADER_FBX_LAMBERT:
        t.color=field("DiffuseColor","Diffuse");
        t.intensity=field("DiffuseFactor");
        t.opacity=field("TransparencyFactor","TransparentFactor");
        t.transparent=true;
        t.emission=field("EmissiveColor","Emissive");
        t.power=field("EmissiveFactor");
        break;
    case UFBX_SHADER_OSL_STANDARD_SURFACE:
    case UFBX_SHADER_ARNOLD_STANDARD_SURFACE: {
        const bool maya=m.shader_type==UFBX_SHADER_ARNOLD_STANDARD_SURFACE;
        t.color=field(maya ? "baseColor" : "base_color");
        t.intensity=field("base");
        t.opacity=field("opacity");
        t.finish=field(maya ? "specularRoughness" : "specular_roughness");
        t.metal=field("metalness");
        t.specular=field(maya ? "specularColor" : "specular_color");
        t.reflectivity=field("specular");
        t.coat=field("coat");
        t.coatFinish=field(maya ? "coatRoughness" : "coat_roughness");
        t.sheen=field("sheen");
        t.sheenColor=field(maya ? "sheenColor" : "sheen_color");
        t.sheenFinish=field(maya ? "sheenRoughness" : "sheen_roughness");
        t.transmission=field("transmission");
        t.ior=field(maya ? "specularIOR" : "specular_IOR");
        t.anisotropy=field(maya ? "specularAnisotropy" : "specular_anisotropy");
        t.rotation=field(maya ? "specularRotation" : "specular_rotation");
        t.filmDepth=field(maya ? "thinFilmThickness" : "thin_film_thickness");
        t.filmIor=field(maya ? "thinFilmIOR" : "thin_film_IOR");
        t.emission=field(maya ? "emissionColor" : "emission_color");
        t.power=field("emission");
        break;
    }
    case UFBX_SHADER_3DS_MAX_PHYSICAL_MATERIAL:
        t.color=field("base_color");
        t.intensity=field("base_weight");
        t.finish=field("roughness");
        t.metal=field("metalness");
        t.opacity=field("cutout");
        t.specular=field("refl_color");
        t.reflectivity=field("reflectivity");
        t.coat=field("coating","coat");
        t.coatFinish=field("coat_roughness","coat_rough");
        t.transmission=field("transparency");
        t.ior=field("trans_ior");
        t.anisotropy=field("anisotropy");
        t.rotation=field("anisoangle","aniso_angle");
        t.emission=field("emit_color");
        t.power=field("emission");
        break;
    case UFBX_SHADER_3DS_MAX_PBR_METAL_ROUGH:
    case UFBX_SHADER_3DS_MAX_PBR_SPEC_GLOSS:
        t.color=field("baseColor","base_color");
        if (m.shader_type==UFBX_SHADER_3DS_MAX_PBR_SPEC_GLOSS) {
            t.finish=field("glossiness");
            t.specular=field("specular","Specular");
        } else t.finish=field("Roughness_Map","roughness");
        t.metal=field("metalness");
        t.opacity=field("opacity");
        t.emission=field("emit_color");
        break;
    case UFBX_SHADER_GLTF_MATERIAL:
        t.color=field("main|baseColor");
        t.finish=field("main|roughness");
        t.metal=field("main|metalness");
        t.opacity=field("main|Alpha");
        t.specular=field("extension|specularColor","extension|specularcolor");
        t.reflectivity=field("extension|Specular","extension|specular");
        t.coat=field("extension|clearcoat");
        t.coatFinish=field("extension|clearcoatRoughness");
        t.sheenColor=field("extension|sheenColor");
        t.sheenFinish=field("extension|sheenRoughness");
        t.transmission=field("extension|transmission");
        t.ior=field("extension|indexOfRefraction");
        t.emission=field("main|emissionColor","main|emission");
        break;
    case UFBX_SHADER_OPENPBR_MATERIAL:
        t.color=field("base_color");
        t.intensity=field("base_weight");
        t.finish=field("specular_roughness");
        t.metal=field("base_metalness");
        t.opacity=field("geometry_opacity");
        t.specular=field("specular_color");
        t.reflectivity=field("specular_weight");
        t.coat=field("coat_weight");
        t.coatFinish=field("coat_roughness");
        t.transmission=field("transmission_weight");
        t.ior=field("specular_ior");
        t.sheen=field("fuzz_weight");
        t.sheenColor=field("fuzz_color");
        t.sheenFinish=field("fuzz_roughness");
        t.anisotropy=field("specular_roughness_anisotropy");
        t.film=field("thin_film_weight");
        t.filmDepth=field("thin_film_thickness");
        t.filmIor=field("thin_film_ior");
        t.emission=field("emission_color");
        // These are independent multiplicative controls. Either may
        // animate on its own take while the other stays at rest.
        t.power=field("emission_weight");
        t.luminance=field("emission_luminance");
        if (const auto* p=property("emission_weight")) t.restPower=p->value_real;
        else t.restPower=0; // Luminance multiplies the default zero emission weight.
        if (const auto* p=property("emission_luminance")) t.restLuminance=p->value_real;
        break;
    case UFBX_SHADER_SHADERFX_GRAPH:
        t.color=field("base_color","color");
        t.finish=field("roughness");
        t.metal=field("metallic");
        t.emission=field("emissive");
        t.power=field("emissive_intensity");
        break;
    default: break;
    }
    return t;
}

FbxAnimationFeatures writeFbxAnimation(const ufbx_scene& source,SourceDocument& out,
        std::span<const FbxMorphSource> shapes,std::span<const FbxGeometrySource> geometryNodes,
        std::span<const FbxLightSource> lights,std::span<const FbxMaterialSource> surfaces,
    std::span<const uint32_t> scaleNodes,std::span<const uint8_t> precise,
        const std::function<void(std::string)>& warning) {
    Val* animations=nullptr;
    std::vector<uint8_t> visibility(source.nodes.count);
    FbxAnimationFeatures features;
    for (auto* stack:source.anim_stacks) {
        if (!stack->layers.count) continue;
        const auto& anim=*stack->anim;
        const auto time=interval(anim,double(source.metadata.ktime_second));
        AppliedProperties applied;
        Take take{out,nullptr,nullptr};
        const auto open=[&] {
            if (take.channels) return;
            if (!animations) animations=out.array(out.root,"animations");
            auto* animation=out.object(animations);
            if (stack->name.length) out.text(animation,"name",str(stack->name));
            take.channels=out.array(animation,"channels");
            take.samplers=out.array(animation,"samplers");
        };
        const auto active=animatedElements(anim);
        for (auto* node:source.nodes) {
            const bool dual=precise[node->typed_id]!=0;
            if (!active.contains(node->element_id) && node->inherit_mode==UFBX_INHERIT_MODE_NORMAL) continue;
            if (const auto weights=visibilityClip(*node,anim,time,applied)) {
                open();
                const auto data=weightSampler(out,*weights,1);
                const auto id=node->typed_id;
                visibility[id]=1;
                take.parameter("/nodes/"+std::to_string(id)+"/extensions/COSMIC_node_visibility/value",data);
            }
            auto clip=transformClip(*node,anim,time,applied);
            if (!clip) continue;
            open();
            const auto scale=scaleNodes[node->typed_id];
            if (scale!=node->typed_id) {
                if (const auto factors=scaleClip(*clip))
                    take.transform(*node,scale,anim,*factors);
                clip->omitScale=true;
            }
            if (take.transform(*node,node->typed_id,anim,*clip,dual)) features.transformCurves=true;
        }
        for (const auto& light:lights) {
            if (!active.contains(light.light.element_id)) continue;
            const auto bind=[&](const char* key,const std::string& path,double unit=1.,uint32_t width=1) {
                if (const auto clip=attributeClip(light.light.element,key,unit,width,anim,time,applied)) {
                    open();
                    take.parameter(path,weightSampler(out,*clip,width,width));
                }
            };
            const auto lamp="/extensions/KHR_lights_punctual/lights/"+std::to_string(light.index)+"/";
            const auto local="/nodes/"+std::to_string(light.target)+"/extensions/COSMIC_light/";
            const auto emission=local+"emission/";
            const auto kind=local+"kind/";
            if (light.animatedKind) bind("LightType",kind+"value");
            bind("Color",lamp+"color",1./light.colorScale,3);
            bind("Intensity",lamp+"intensity",.01*light.colorScale);
            if (light.inner && light.outer) {
                constexpr double radians=std::numbers::pi/360;
                const auto beam=light.animatedKind ? kind : light.profileCone ? local+"spot/" : lamp+"spot/";
                const bool profile=light.animatedKind || light.profileCone;
                bind(light.inner,beam+(profile ? "innerRadians" : "innerConeAngle"),radians);
                bind(light.outer,beam+(profile ? "outerRadians" : "outerConeAngle"),radians);
            }
            bind("CastLight",emission+"enabled");
            bind("CastShadows",emission+"shadows");
            bind("ShadowColor",emission+"shadowColor",1.,3);
            bind("DrawVolumetricLight",emission+"volumetric");
            bind("DrawGroundProjection",emission+"groundProjection");
            bind("DrawFrontFacingVolumetricLight",emission+"frontFacingVolumetric");
            bind("Fog",emission+"fogIntensity",.01);
            bind("EnableBarnDoor",emission+"barnDoors");
            for (size_t i=0;i<fbxBarnDoors.size();++i)
                bind(fbxBarnDoors[i],emission+scene::json::doorFields[i],std::numbers::pi/180);
            bind("DecayType",emission+"decay");
            if (light.animatedKind) bind("AreaLightShape",kind+"areaShape");
            else if (light.light.type==UFBX_LIGHT_AREA) bind("AreaLightShape",emission+"shape");
            bind("EnableNearAttenuation",emission+"nearEnabled");
            bind("EnableFarAttenuation",emission+"farEnabled");
            const auto metres=source.settings.unit_meters;
            bind("DecayStart",emission+"decayStart",metres);
            bind("NearAttenuationStart",emission+"nearStart",metres);
            bind("NearAttenuationEnd",emission+"nearEnd",metres);
            bind("FarAttenuationStart",emission+"farStart",metres);
            bind("FarAttenuationEnd",emission+"farEnd",metres);
        }
        for (const auto& material:surfaces) materialChannels(material,anim,time,applied,take,open);
        for (const auto& geometry:geometryNodes) {
            if (!active.contains(geometry.node.element_id)) continue;
            const auto clip=geometryClip(geometry.node,anim,time,applied);
            if (!clip) continue;
            open();
            if (take.transform(geometry.node,geometry.target,anim,*clip)) features.transformCurves=true;
        }
        for (const auto& shape:shapes) {
            const auto weights=weightClip(shape,anim,time,applied);
            if (!weights) continue;
            open();
            const auto data=weightSampler(out,*weights,shape.width);
            const auto id=take.sampler(data);
            if (data.curves) features.morphCurves=true;
            for (auto node:shape.instances) take.bind(node,"weights",id,data,"COSMIC_morph_curves");
        }
        for (auto* layer:anim.layers)
            for (const auto& p:layer->anim_props)
                if (p.element && !applied.contains({p.element->element_id,str(p.prop_name)}))
                    warning("Unsupported FBX animation property "+str(p.prop_name)+" requires review");
    }
    emitVisibility(source,out,visibility);
    return features;
}
} // namespace cosmic::authoring
