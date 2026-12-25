#include "Rig.hpp"
#include "WeightCurves.hpp"
#include <Core/Utf8.h>
#include <Core/NodeFlags.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <sstream>
#include <numeric>
#include <stdexcept>

namespace cosmic::animation {
namespace {
using glm::mat4;
using glm::vec3;
using glm::vec4;
using glm::dvec4;

void require(bool ok,const char* why) {
    if (!ok) throw std::invalid_argument(why);
}

std::pmr::memory_resource* memory(std::pmr::memory_resource* value) {
    require(value!=nullptr,"Missing animation storage");
    return value;
}

bool finite(vec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool finite(vec4 v) noexcept {
    return finite(vec3(v)) && std::isfinite(v.w);
}

void affine(const mat4& matrix) {
    // Pose and skin matrices only map points forward. Zero scale can
    // collapse an axis, hide a branch or cross through a reflection.
    require(matrix[0].w==0 && matrix[1].w==0 && matrix[2].w==0 && matrix[3].w==1 &&
            finite(matrix[0]) && finite(matrix[1]) && finite(matrix[2]) && finite(matrix[3]),
            "Invalid animation transform");
}

vec4 unit(dvec4 q) {
    const double squared=glm::dot(q,q);
    require(squared>0 && std::isfinite(squared),"Invalid interpolated rotation");
    return vec4(q/std::sqrt(squared));
}

void rotation(vec4& q) {
    const dvec4 precise(q);
    const double error=std::abs(glm::dot(precise,precise)-1);
    require(error<=1e-4,"Expected a unit animation quaternion");
    // A unit vector rounded to floats is already canonical. Renormalizing
    // it at every cook/load boundary could move a component by one ULP.
    if (error>2*std::numeric_limits<float>::epsilon()) q=unit(precise);
}

mat4 matrix(const Local& p) {
    const auto& q=p.rotation;
    // Rotation components arrive rounded to floats. Normalize in double
    // and narrow the finished basis once. Premature cancellation near a
    // quarter turn can put two bones on opposite quaternion hemispheres
    // when their relative angle is a half turn.
    auto m=mat4(glm::mat4_cast(glm::normalize(glm::dquat(q.w,q.x,q.y,q.z))));
    m[0]*=p.scale.x;
    m[1]*=p.scale.y;
    m[2]*=p.scale.z;
    m[3]=vec4(p.translation,1);
    affine(m);
    return m;
}

// The shortest arc gives the same orientation for q and -q. Never flip
// cubic keys independently since their signs are coupled to tangents.
vec4 slerp(vec4 start,vec4 end,double fraction) {
    // A component shared by both poses must survive an interrupted
    // fade bit for bit, including already rounded unit quaternions.
    if (start==end) return start;
    const dvec4 a(start);
    dvec4 b(end);
    double cosine=glm::dot(a,b);
    if (cosine<0) { b=-b; cosine=-cosine; }
    if (cosine>=0.99999) return unit(a*(1-fraction)+b*fraction);
    const double angle=std::acos(cosine);
    return unit(a*std::sin((1-fraction)*angle)+b*std::sin(fraction*angle));
}

vec4 linear(vec4 a,vec4 b,double t) {
    if (a==b) return a;
    return vec4(dvec4(a)*(1-t)+dvec4(b)*t);
}

Local blend(const Local& a,const Local& b,double t) {
    return {vec3(linear(vec4(a.translation,0),vec4(b.translation,0),t)),slerp(a.rotation,b.rotation,t),
            vec3(linear(vec4(a.scale,0),vec4(b.scale,0),t))};
}

void validate(Channel& track,uint32_t width) {
    require(track.curves.empty(),"Unexpected scalar curves on a regular track");
    const auto n=track.times.size();
    const bool cubic=track.interpolation==Interpolation::Cubic;
    require((cubic || track.interpolation==Interpolation::Linear || track.interpolation==Interpolation::Step) &&
            (track.property==Property::Translation || track.property==Property::Rotation ||
             track.property==Property::Scale || track.property==Property::Weights ||
             track.property==Property::Parameter),"Unknown animation channel");
    const bool weights=track.property==Property::Weights || track.property==Property::Parameter;
    const size_t groups=weights ? (width+3)/4 : 1;
    require(groups && n>0 && (!cubic || n>=2) && track.values.size()==n*groups*(cubic?3:1),
            "Invalid animation key count");
    float last=-1;
    for (float time:track.times) {
        require(std::isfinite(time) && time>=0 && time>last,"Expected increasing, non-negative key times");
        last=time;
    }
    for (size_t i=0;i<track.values.size();++i) {
        auto& v=track.values[i];
        require(finite(v),"Invalid animation key");
        if (weights) {
            if (width%4 && i%groups==groups-1)
                for (int axis=int(width%4);axis<4;++axis)
                    require(v[axis]==0,"Invalid padding after morph weights");
            continue;
        }
        require(track.property==Property::Rotation || v.w==0,"Invalid animation key");
        if (cubic && i%3!=1) continue;
        if (track.property==Property::Rotation) rotation(v);
    }
}

vec4 interpolate(const Channel& c,double seconds,uint32_t& hint,size_t stride=1,size_t group=0) {
    const auto& times=c.times;
    const auto last=uint32_t(times.size()-1);
    const bool cubic=c.interpolation==Interpolation::Cubic;
    const auto index=[&](uint32_t k) { return (cubic ? k*3+1 : k)*stride+group; };
    if (seconds<=times[0]) { hint=0; return c.values[index(0)]; }
    if (seconds>=times[last]) { hint=last; return c.values[index(last)]; }

    // Hints may come from a different clip, a failed blend, a previous
    // loop, or a later seek. They never decide which interval is valid.
    if (hint>=last || seconds<times[hint] || seconds>=times[hint+1]) {
        if (hint+1<last && seconds>=times[hint+1] && seconds<times[hint+2]) ++hint;
        else hint=uint32_t(std::upper_bound(times.begin(),times.end(),seconds)-times.begin()-1);
    }
    const auto i=index(hint);
    const auto j=index(hint+1);
    const auto a=c.values[i];
    if (c.interpolation==Interpolation::Step || seconds==times[hint]) return a;
    const auto b=c.values[j];
    const double duration=double(times[hint+1])-times[hint];
    const double t=(seconds-times[hint])/duration;
    const bool quaternion=c.property==Property::Rotation;
    if (!cubic) return quaternion ? slerp(a,b,t) : linear(a,b,t);

    const double tt=t*t, ttt=tt*t;
    const auto v=(2*ttt-3*tt+1)*dvec4(a)+(duration*(ttt-2*tt+t))*dvec4(c.values[i+stride])+
                 (-2*ttt+3*tt)*dvec4(b)+(duration*(ttt-tt))*dvec4(c.values[j-stride]);
    if (quaternion) return unit(v);
    constexpr double limit=std::numeric_limits<float>::max();
    require(std::abs(v.x)<=limit && std::abs(v.y)<=limit && std::abs(v.z)<=limit && std::abs(v.w)<=limit,
            "Cubic animation overflow");
    return vec4(v);
}

void checkWrap(Wrap wrap) {
    require(wrap==Wrap::Clamp || wrap==Wrap::Loop,"Unknown animation wrap mode");
}

} // namespace

const glm::dvec3* SourceOrigins::bind(uint32_t slot) const noexcept {
    const auto at=std::ranges::lower_bound(joints,slot,{},&SourceOrigin::slot);
    return at!=joints.end() && at->slot==slot ? &at->value : nullptr;
}

struct Rig::Data {
    std::vector<Node> nodes;
    std::vector<Joint> joints;
    std::vector<glm::dmat3> bindBases;
    std::vector<RestBasis> restBases;
    SourceOrigins origins;
    std::vector<Clip> clips;
    std::vector<uint32_t> order;
    std::vector<Local> rest;
    std::vector<float> durations;
    MorphLayout morph;
    std::vector<Parameter> parameters;
    bool restrictNodes{};
    size_t width{};
};

Rig::Rig(std::vector<Node> nodes,std::vector<Joint> joints,std::vector<Clip> clips,MorphLayout morph,
         std::vector<glm::dmat3> bindBases,std::vector<RestBasis> restBases,std::vector<Parameter> parameters,
         SourceOrigins origins) {
    require(!nodes.empty() && nodes.size()<=maxNodes && joints.size()<=nodes.size() &&
            clips.size()<=maxClips,"Invalid animation dimensions");
    auto output=std::make_shared<Data>();
    const uint32_t n=uint32_t(nodes.size());
    const auto& offsets=morph.offsets;
    if (!offsets.empty() || !morph.rest.empty()) {
        require(offsets.size()==n+1 && offsets.front()==0 && offsets.back()==morph.rest.size() &&
                !morph.rest.empty() && morph.rest.size()<=maxWeights && std::ranges::is_sorted(offsets),
                "Invalid morph weight layout");
        for (auto v:morph.rest) require(std::isfinite(v),"Invalid default morph weight");
    }
    if (!morph.targetOrder.empty()) {
        require(morph.targetOrder.size()==morph.rest.size(),"Wrong morph target order length");
        std::vector<uint8_t> seen(morph.targetOrder.size());
        for (size_t i=0;i<n;++i) {
            const auto first=offsets[i],end=offsets[i+1];
            for (auto j=first;j<end;++j) {
                const auto slot=morph.targetOrder[j];
                require(slot<end-first && !seen[first+slot],"Invalid morph target order");
                seen[first+slot]=1;
            }
        }
    }
    auto& order=output->order;
    std::vector<uint32_t> child(n,none),sibling(n,none),roots(n);
    std::vector<mat4> rest(n);
    output->rest.reserve(n);
    order.reserve(n);
    for (uint32_t i=0;i<n;++i) {
        auto& node=nodes[i];
        require(node.name.size()<=1024 && validUtf8(node.name),"Invalid animation node name");
        require(node.parent==none || node.parent<n,"Missing animation parent");
        require(node.nodeFlags<=nodeState::authored,"Invalid authored node flags");
        output->restrictNodes|=node.nodeFlags!=0;
        if (node.parent==none) order.push_back(i);
        else {
            sibling[i]=child[node.parent];
            child[node.parent]=i;
        }
        auto& p=node.rest;
        if (node.matrix) {
            require(p.translation==vec3(0) && p.rotation==vec4(0,0,0,1) && p.scale==vec3(1),
                    "Static node has conflicting TRS components");
            affine(*node.matrix);
            rest[i]=*node.matrix;
        } else {
            rotation(p.rotation);
            rest[i]=matrix(p);
        }
        output->rest.push_back(p);
    }
    // Iterative even for a hierarchy as deep as the node count.
    for (size_t cursor=0;cursor<order.size();++cursor) {
        const auto i=order[cursor],parent=nodes[i].parent;
        roots[i]=parent==none ? i : roots[parent];
        if (parent!=none) {
            rest[i]=rest[parent]*rest[i];
            affine(rest[i]);
        }
        for (auto c=child[i];c!=none;c=sibling[c]) order.push_back(c);
    }
    require(order.size()==n,"Cyclic animation hierarchy");
    uint32_t root=none;
    uint32_t nextRest{};
    for (const auto& entry:restBases) {
        require(entry.node>=nextRest && entry.node<n && !nodes[entry.node].matrix,"Invalid rest basis node");
        const auto& p=nodes[entry.node].rest;
        require(glm::vec4(entry.rotation)==p.rotation && glm::vec3(entry.scale)==p.scale &&
                std::abs(glm::dot(entry.rotation,entry.rotation)-1)<1e-6,
                "Precise rest basis disagrees with local transform");
        nextRest=entry.node+1;
    }
    require(bindBases.empty() || bindBases.size()==joints.size(),"Wrong inverse bind basis count");
    for (size_t i=0;i<bindBases.size();++i) {
        require(glm::mat3(bindBases[i])==glm::mat3(joints[i].inverseBind),
                "Inverse bind basis disagrees with matrix");
        require(glm::determinant(bindBases[i])!=0,"Singular inverse bind basis");
    }
    std::vector<uint8_t> jointNodes(n);
    for (const auto& j:joints) {
        require(j.node<n && !jointNodes[j.node],"Missing or repeated joint");
        jointNodes[j.node]=1;
        if (root==none) root=roots[j.node];
        require(root==roots[j.node],"All joints of a skin need a common ancestor");
        affine(j.inverseBind);
        require(glm::determinant(glm::dmat3(j.inverseBind))!=0,"Singular inverse bind matrix");
        affine(rest[j.node]*j.inverseBind);
    }

    const auto validateOrigins=[](const auto& entries,size_t count,const auto& fallback) {
        uint32_t minimum{};
        for (const auto& entry:entries) {
            require(entry.slot>=minimum && entry.slot<count,"Invalid precise origin index");
            const glm::vec3 rounded=fallback(entry.slot);
            require(glm::vec3(entry.value)==rounded && entry.value!=glm::dvec3(rounded),
                    "Precise origin disagrees with transform or is redundant");
            minimum=entry.slot+1;
        }
    };
    validateOrigins(origins.nodes,nodes.size(),[&](uint32_t slot) {
        require(!nodes[slot].matrix,"Precise rest origin needs a local transform");
        return nodes[slot].rest.translation;
    });
    validateOrigins(origins.joints,joints.size(),[&](uint32_t slot) {
        return glm::vec3(joints[slot].inverseBind[3]);
    });
    output->durations.reserve(clips.size());
    // Group independent bindings by node in a deterministic order so
    // appending another source or reordering channels cannot change a
    // captured pose within the first source.
    require(parameters.size()<=maxChannels,"Too many animation parameters");
    std::vector<uint32_t> slotOrder(parameters.size()),remap(parameters.size()),lastUse(parameters.size());
    std::iota(slotOrder.begin(),slotOrder.end(),0u);
    std::ranges::sort(slotOrder,{},[&](uint32_t i){return parameters[i].key();});
    output->parameters.reserve(parameters.size());
    for (auto i:slotOrder) {
        const auto& p=parameters[i];
        require(p.node<n && p.valid() && (output->parameters.empty() || output->parameters.back().key()!=p.key()),
                "Invalid or duplicate animation parameter");
        output->restrictNodes|=p.affectsNode();
        if (p.target==TargetProperty::MatrixTranslation)
            require(nodes[p.node].matrix.has_value(),"Expected an authored matrix for translation");
        remap[i]=uint32_t(output->parameters.size());
        output->parameters.push_back(p);
    }
    std::vector<uint32_t> assigned(n*4),partial;
    std::vector<uint32_t> elements;
    size_t tracks{},keys{};
    uint32_t sequence{};
    for (auto& clip:clips) {
        ++sequence;
        require(clip.name.size()<=1024 && validUtf8(clip.name),"Invalid animation clip name");
        require(!clip.channels.empty() && clip.channels.size()<=maxChannels-tracks,"Invalid animation track count");
        tracks+=clip.channels.size();
        output->width=std::max(output->width,clip.channels.size());
        float duration{};
        elements.clear();
        for (auto& c:clip.channels) {
            require(c.node<n && (!nodes[c.node].matrix || c.property==Property::Weights ||
                                c.property==Property::Parameter),
                    "Animation channel needs a compatible target");
            require(c.times.size()<=maxKeys-keys,"Excessive animation keys");
            keys+=c.times.size();
            if (c.property==Property::Parameter) {
                require(c.parameter<parameters.size() && parameters[c.parameter].node==c.node &&
                        c.element==none && lastUse[c.parameter]!=sequence,
                        "Invalid or duplicate animation parameter channel");
                lastUse[c.parameter]=sequence;
                const auto& parameter=parameters[c.parameter];
                c.parameter=remap[c.parameter];
                require(!parameter.nodeSwitch() || c.interpolation==Interpolation::Step,
                        "Boolean channels require step interpolation");
                if (c.interpolation==Interpolation::WeightCurves) {
                    require(parameter.parameterCurves() && c.values.empty() &&
                            (c.times.size()==1 || c.times.size()==2) && c.times.front()==0 &&
                            (c.times.size()==1 || (c.times.back()>0 && std::isfinite(c.times.back()))),
                            "Invalid property curve boundaries");
                    if (textureCurves(c.curves))
                        require(parameter.texture() && (parameter.textureField()==TargetProperty::TextureOffset ||
                                parameter.textureField()==TargetProperty::TextureBasis),
                                "Expected a texture transform property");
                    const auto scalars=validateWeightCurves(c.curves,parameter.width(),c.times.back());
                    require(scalars<=maxKeys-keys,"Excessive property curve keys");
                    keys+=scalars;
                    duration=std::max(duration,c.times.back());
                    continue;
                }
                validate(c,parameter.width());
                const bool cubic=c.interpolation==Interpolation::Cubic;
                for (size_t j=0;j<c.times.size();++j)
                    require(parameter.validValue(c.values[cubic ? 3*j+1 : j]),"Invalid property keyframe");
                duration=std::max(duration,c.times.back());
                continue;
            }
            require(c.parameter==none,"Unexpected parameter on node channel");
            const uint32_t width=offsets.empty() ? 0u : offsets[c.node+1]-offsets[c.node];
            // The same element can be animated again in another clip.
            // A whole-array sampler and an element sampler conflict in
            // either declaration order.
            if (c.element!=none) {
                require(c.property==Property::Weights && c.element<width &&
                        assigned[c.node*4+uint32_t(Property::Weights)]!=sequence,
                        "Invalid or overlapping morph animation element");
                if (partial.empty()) partial.resize(n);
                partial[c.node]=sequence;
                elements.push_back(offsets[c.node]+c.element);
                validate(c,1);
                duration=std::max(duration,c.times.back());
                continue;
            }
            require(c.property!=Property::Weights || partial.empty() || partial[c.node]!=sequence,
                    "Overlapping morph animation channels");
            const bool transform=c.interpolation==Interpolation::TransformCurves;
            if (transform || c.interpolation==Interpolation::WeightCurves) {
                require((transform ? c.property==Property::Translation : c.property==Property::Weights && width>0 &&
                         !textureCurves(c.curves)) &&
                        c.values.empty() &&
                        (c.times.size()==1 || c.times.size()==2) && c.times.front()==0 &&
                        (c.times.size()==1 || (c.times.back()>0 && std::isfinite(c.times.back()))),
                        "Invalid animation curve boundaries");
                const uint32_t scalars=transform ? validateTransformCurves(c.curves,c.times.back()) :
                                                   validateWeightCurves(c.curves,width,c.times.back());
                require(scalars<=maxKeys-keys,"Excessive scalar animation keys");
                keys+=scalars;
            } else validate(c,width);
            // Pivoted transforms own all three TRS properties as a unit.
            for (uint32_t j=0;j<(transform ? 3u : 1u);++j) {
                auto& owner=assigned[c.node*4+uint32_t(c.property)+j];
                require(owner!=sequence,"Duplicate node property in clip");
                owner=sequence;
            }
            duration=std::max(duration,c.times.back());
        }
        std::ranges::sort(elements);
        require(std::ranges::adjacent_find(elements)==elements.end(),"Duplicate morph weight element in clip");
        output->durations.push_back(duration);
    }
    require(std::ranges::find(lastUse,0u)==lastUse.end(),"Unbound animation property");
    output->morph=std::move(morph);
    output->nodes=std::move(nodes);
    output->joints=std::move(joints);
    output->bindBases=std::move(bindBases);
    output->restBases=std::move(restBases);
    output->origins=std::move(origins);
    output->clips=std::move(clips);
    data=std::move(output);
}

std::span<const Node> Rig::nodes() const noexcept { return data->nodes; }
std::span<const Joint> Rig::joints() const noexcept { return data->joints; }
std::span<const glm::dmat3> Rig::inverseBindBases() const noexcept { return data->bindBases; }
std::span<const RestBasis> Rig::restBases() const noexcept { return data->restBases; }
const SourceOrigins& Rig::sourceOrigins() const noexcept { return data->origins; }
std::span<const Clip> Rig::clips() const noexcept { return data->clips; }

const MorphLayout& Rig::morphs() const noexcept { return data->morph; }
bool Rig::hasNodeFlags() const noexcept { return data->restrictNodes; }
std::span<const Parameter> Rig::parameters() const noexcept { return data->parameters; }

std::span<const Parameter> Rig::parameters(uint32_t node) const {
    require(node<nodes().size(),"Invalid parameter node");
    const auto range=std::ranges::equal_range(parameters(),node,{},&Parameter::node);
    return {range.begin(),range.end()};
}

ParameterValue Pose::parameter(size_t index) const {
    require(index<asset.parameters().size(),"Invalid animation parameter");
    const auto* row=currentWeights.data()+asset.morphs().rest.size()+index*ParameterValue::stride;
    return {{row[0],row[1],row[2],row[3]},row[4]};
}

std::span<const float> Rig::restWeights(uint32_t node) const {
    require(node<nodes().size(),"Invalid morph weight node");
    const auto& offsets=morphs().offsets;
    const auto& rest=morphs().rest;
    if (offsets.empty()) return {};
    return std::span(rest).subspan(offsets[node],offsets[node+1]-offsets[node]);
}

uint64_t Rig::poseBytes() const noexcept {
    return nodes().size()*(2*sizeof(Local)+4*sizeof(mat4))+
           joints().size()*(2*sizeof(mat4))+data->width*(2*sizeof(uint32_t))+
           scalarCount()*(3*sizeof(float))+(data->restrictNodes ? nodes().size() : 0)+
           (preciseBases ? nodes().size()*sizeof(std::optional<glm::dmat3>)+
                           joints().size()*(2*sizeof(glm::dmat3)) : 0)+
           (preciseOrigins ? (nodes().size()+2*joints().size())*sizeof(PoseOrigin) : 0);
}

double Rig::duration(uint32_t clip) const {
    if (clip==none) return 0;
    if (clip>=data->durations.size()) throw std::out_of_range("Unknown animation clip");
    return data->durations[clip];
}

Time Rig::atTick(uint32_t clip,uint64_t tick,uint32_t hertz,Wrap wrap,double alpha) const {
    require(hertz && std::isfinite(alpha) && alpha>=0 && alpha<1,"Invalid animation tick or interpolation");
    checkWrap(wrap);
    const double end=duration(clip);
    if (!end) return {clip,0,Wrap::Clamp};
    const double count=end*hertz;
    if (wrap==Wrap::Clamp) return {clip,std::min(end,(double(tick)+alpha)/hertz),Wrap::Clamp};
    // Keep low bits above 2^53 ticks. Both halves are exactly representable.
    const double high=double(tick>>32)*0x1p32;
    const double low=double(uint32_t(tick));
    const double whole=std::fmod(std::fmod(high,count)+std::fmod(low,count),count);
    return {clip,std::fmod(whole+alpha,count)/hertz,Wrap::Clamp};
}

Pose::Pose(const Rig& rig,std::pmr::memory_resource* storage)
    : asset(rig),first(asset.nodes().size(),memory(storage)),second(first.size(),storage),
      local(first.size(),storage),model(first.size(),storage),skin(asset.joints().size(),storage),
      nextLocal(first.size(),storage),nextModel(first.size(),storage),nextSkin(skin.size(),storage),
      one(asset.data->width,storage),two(one.size(),storage),
      currentWeights(asset.scalarCount(),storage),nextWeights(currentWeights.size(),storage),
      otherWeights(currentWeights.size(),storage),
      restrictions(asset.data->restrictNodes ? first.size() : 0,storage),
      sampledBases(asset.preciseBases ? first.size() : 0,storage),
      bases(asset.preciseBases ? skin.size() : 0,storage),nextBases(bases.size(),storage),
      sampledOrigins(asset.preciseOrigins ? first.size() : 0,storage),
      origins(asset.preciseOrigins ? skin.size() : 0,storage),nextOrigins(origins.size(),storage) {
    sample({});
}

void Pose::read(Time request,std::span<Local> result,std::span<uint32_t> hints,std::span<float> sampled,
                std::span<std::optional<glm::dmat3>> precise,std::span<PoseOrigin> precisePosition) const {
    const auto& data=*asset.data;
    std::ranges::copy(data.rest,result.begin());
    std::ranges::copy(data.morph.rest,sampled.begin());
    std::ranges::fill(sampled.subspan(data.morph.rest.size()),0.f);
    if (request.clip==none) return;
    const auto end=data.durations[request.clip];
    const double t=request.wrap==Wrap::Loop && end>0 ? std::fmod(request.seconds,end) : request.seconds;
    uint32_t i{};
    for (const auto& channel:data.clips[request.clip].channels) {
        failed=channel.node;
        auto& hint=hints[i++];
        if (channel.property==Property::Parameter) {
            auto* row=sampled.data()+data.morph.rest.size()+channel.parameter*ParameterValue::stride;
            if (channel.interpolation==Interpolation::WeightCurves)
                sampleWeightCurves(channel.curves,t,std::span<float>(row,data.parameters[channel.parameter].width()));
            else {
                const auto v=interpolate(channel,t,hint);
                for (int j=0;j<4;++j) row[j]=v[j];
            }
            row[4]=1;
            continue;
        }
        if (channel.property==Property::Weights) {
            const auto start=data.morph.offsets[channel.node];
            if (channel.element!=none) {
                sampled[start+channel.element]=interpolate(channel,t,hint).x;
                continue;
            }
            const auto width=data.morph.offsets[channel.node+1]-start;
            if (channel.interpolation==Interpolation::WeightCurves) {
                sampleWeightCurves(channel.curves,t,sampled.subspan(start,width));
                continue;
            }
            const auto stride=(width+3)/4;
            for (uint32_t group=0;group<stride;++group) {
                const auto v=interpolate(channel,t,hint,stride,group);
                for (uint32_t j=0;j<4 && 4*group+j<width;++j)
                    sampled[start+4*group+j]=v[int(j)];
            }
            continue;
        }
        if (channel.interpolation==Interpolation::TransformCurves) {
            auto* basis=precise.empty() ? nullptr : &precise[channel.node].emplace();
            auto* origin=precisePosition.empty() ? nullptr : &precisePosition[channel.node].position;
            result[channel.node]=sampleTransformCurves(channel.curves,t,basis,origin);
            continue;
        }
        const auto v=interpolate(channel,t,hint);
        auto& dst=result[channel.node];
        switch (channel.property) {
        case Property::Translation: dst.translation=vec3(v); break;
        case Property::Rotation: dst.rotation=v; break;
        case Property::Scale: dst.scale=vec3(v); break;
        case Property::Parameter:
        case Property::Weights: break; // Read above, with variable stride.
        }
    }
}

bool Pose::sample(Time a,Time b,float weight,PoseLayers layers,std::span<Local> capture,std::span<float> captureWeights) {
    failed=none;
    const auto& data=*asset.data;
    for (auto request:{a,b}) {
        checkWrap(request.wrap);
        require((request.clip==none || request.clip<data.clips.size()) &&
                std::isfinite(request.seconds) && request.seconds>=0,"Invalid animation time or clip");
    }
    require(weight>=0 && weight<=1,"Invalid animation crossfade weight");
    require(capture.empty() || capture.size()==first.size(),"Invalid pose capture length");
    require(layers.outgoing.empty() || layers.outgoing.size()==first.size(),"Invalid frozen pose length");
    require(captureWeights.empty() || captureWeights.size()==currentWeights.size(),"Invalid animation scalar capture length");
    require(layers.outgoingWeights.size()==(layers.outgoing.empty() ? 0u : currentWeights.size()),
            "Invalid frozen animation scalar count");
    // Native samples keep their full basis until after inverse binding.
    // Edited and crossfaded locals instead use the final TRS components.
    for (auto& basis:sampledBases) basis.reset();
    if (weight==1) read(b,first,one,nextWeights,sampledBases,sampledOrigins);
    else {
        if (layers.outgoing.empty()) {
            if (weight==0) read(a,first,one,nextWeights,sampledBases,sampledOrigins);
            else read(a,first,one,nextWeights);
        }
        else {
            for (float v:layers.outgoingWeights) require(std::isfinite(v),"Invalid frozen animation value");
            const auto poses=layers.outgoingWeights.subspan(data.morph.rest.size());
            for (size_t i=0;i<data.parameters.size();++i) {
                const auto* row=poses.data()+i*ParameterValue::stride;
                require(row[4]>=0 && row[4]<=1,"Invalid frozen parameter influence");
                const auto width=row[4]==0 ? 0u : data.parameters[i].width();
                for (auto k=width;k<4;++k) require(row[k]==0,"Invalid frozen parameter padding");
            }
            std::ranges::copy(layers.outgoingWeights,nextWeights.begin());
            std::ranges::copy(layers.outgoing,first.begin());
            for (auto& localValue:first) {
                rotation(localValue.rotation);
                matrix(localValue);
            }
        }
        if (weight>0) {
            read(b,second,two,otherWeights);
            for (size_t i=0;i<nextWeights.size();++i)
                if (nextWeights[i]!=otherWeights[i])
                    nextWeights[i]=float((1.0-weight)*nextWeights[i]+double(weight)*otherWeights[i]);
            for (size_t i=0;i<first.size();++i)
                first[i]=blend(first[i],second[i],weight);
        }
    }
    // Native curves delivered double-precision translations in read().
    // Other TRS channels and crossfades use the sampled local values.
    for (size_t i=0;i<sampledOrigins.size();++i)
        if (!sampledBases[i]) sampledOrigins[i].position=first[i].translation;
    if (!sampledOrigins.empty()) for (const auto& entry:data.origins.nodes) {
        if (!sampledBases[entry.slot] && first[entry.slot].translation==data.rest[entry.slot].translation)
            sampledOrigins[entry.slot].position=entry.value;
    }
    // Unanimated locals use their original basis at rest, while playing
    // unrelated clips and during transitions. A sampled curve or an
    // explicit local override always takes precedence.
    if (!sampledBases.empty()) for (const auto& entry:data.restBases) {
        auto& basis=sampledBases[entry.node];
        const auto& value=first[entry.node];
        const auto& rest=data.rest[entry.node];
        if (basis || value.rotation!=rest.rotation || value.scale!=rest.scale) continue;
        const auto& r=entry.rotation;
        basis.emplace(glm::mat3_cast(glm::dquat(r.w,r.x,r.y,r.z)));
        for (int i=0;i<3;++i) (*basis)[i]*=entry.scale[i];
    }
    uint32_t start=0;
    for (const auto& edit:layers.edits) {
        require(edit.node>=start && edit.node<first.size() && !data.nodes[edit.node].matrix,
                "Local pose edits require distinct TRS nodes in node order");
        failed=edit.node;
        auto& changed=first[edit.node];
        changed=edit.value;
        rotation(changed.rotation);
        if (!sampledBases.empty()) sampledBases[edit.node].reset();
        if (!sampledOrigins.empty()) sampledOrigins[edit.node].position=changed.translation;
        start=edit.node+1;
    }
    bool different=version==0 || currentWeights!=nextWeights;
    for (const auto index:data.order) {
        failed=index;
        const auto& node=data.nodes[index];
        const auto parent=node.parent;
        if (node.matrix) {
            nextLocal[index]=*node.matrix;
            // A glTF matrix retains its entire authored basis. Its
            // translation alone is addressable by animation pointers.
            if (!data.parameters.empty()) {
                const auto group=asset.parameters(index);
                auto binding=std::ranges::find(group,TargetProperty::MatrixTranslation,&Parameter::target);
                if (binding!=group.end()) {
                    const auto slot=size_t(&*binding-data.parameters.data());
                    const auto* row=nextWeights.data()+data.morph.rest.size()+slot*ParameterValue::stride;
                    const ParameterValue value{{row[0],row[1],row[2],row[3]},row[4]};
                    nextLocal[index][3]=vec4(value.apply(vec3((*node.matrix)[3])),1);
                    affine(nextLocal[index]);
                }
            }
        } else nextLocal[index]=matrix(first[index]);
        different=different || nextLocal[index]!=local[index];
        if (parent==none) nextModel[index]=nextLocal[index];
        else {
            nextModel[index]=nextModel[parent]*nextLocal[index];
            affine(nextModel[index]);
        }
        if (!sampledBases.empty()) {
            auto& basis=sampledBases[index];
            if (!basis) basis.emplace(nextLocal[index]);
            if (!sampledOrigins.empty()) {
                auto& origin=sampledOrigins[index];
                if (node.matrix) origin.position=glm::dvec3(nextLocal[index][3]);
                origin.collapsed=node.matrix ? glm::determinant(*basis)==0. :
                    (*basis)[0]==glm::dvec3(0.) || (*basis)[1]==glm::dvec3(0.) || (*basis)[2]==glm::dvec3(0.);
                if (parent!=none) {
                    const auto& above=sampledOrigins[parent];
                    origin.position=(*sampledBases[parent])*origin.position+above.position;
                    origin.collapsed|=above.collapsed;
                }
            }
            if (parent!=none) *basis=*sampledBases[parent] * *basis;
        }
    }
    auto exactOrigin=data.origins.joints.begin();
    for (size_t j=0;j<nextBases.size();++j) {
        const auto& joint=data.joints[j];
        failed=joint.node;
        auto& basis=nextBases[j];
        const auto inverse=data.bindBases.empty() ? glm::dmat3(joint.inverseBind) : data.bindBases[j];
        basis=*sampledBases[joint.node]*inverse;
        for (int i=0;i<3;++i)
            require(finite(glm::vec4(glm::vec3(basis[i]),0)),"Invalid dual-quaternion joint basis");
        different=different || basis!=bases[j];
        if (!nextOrigins.empty()) {
            auto& origin=nextOrigins[j];
            auto bind=glm::dvec3(joint.inverseBind[3]);
            if (exactOrigin!=data.origins.joints.end() && exactOrigin->slot==j) bind=(exactOrigin++)->value;
            origin.position=(*sampledBases[joint.node])*bind+sampledOrigins[joint.node].position;
            origin.collapsed=sampledOrigins[joint.node].collapsed;
            require(finite(glm::vec4(glm::vec3(origin.position),1)),"Invalid ordered skin origin");
            different=different || origin!=origins[j];
        }
    }
    failed=none;
    const auto copySample=[&] {
        if (!capture.empty()) std::ranges::copy(first,capture.begin());
        if (!captureWeights.empty()) std::ranges::copy(nextWeights,captureWeights.begin());
    };
    if (!different) {
        copySample();
        return false;
    }
    for (size_t j=0;j<data.joints.size();++j) {
        const auto& joint=data.joints[j];
        failed=joint.node;
        nextSkin[j]=nextModel[joint.node]*joint.inverseBind;
        affine(nextSkin[j]);
    }
    failed=none;
    if (version==UINT64_MAX) throw std::overflow_error("Animation revision exhausted");
    copySample();
    bases.swap(nextBases);
    origins.swap(nextOrigins);
    currentWeights.swap(nextWeights);
    if (!restrictions.empty()) {
        for (size_t i=0;i<restrictions.size();++i) restrictions[i]=data.nodes[i].nodeFlags;
        for (size_t i=0;i<data.parameters.size();++i) {
            const auto& field=data.parameters[i];
            if (!field.affectsNode()) continue;
            const auto bit=field.nodeBit();
            auto& localMask=restrictions[field.node];
            // FBX visibility is a scalar with zero as the hidden value.
            // glTF switches are discrete and cross over halfway through a blend.
            const auto enabled=field.target==TargetProperty::VisibilityWeight ?
                parameter(i).apply(field.reference.x)!=0.f : parameter(i).apply((localMask&bit) ? 0.f : 1.f)>=.5f;
            localMask=uint8_t(enabled ? localMask&~bit : localMask|bit);
        }
        for (const auto i:data.order) {
            const auto parent=data.nodes[i].parent;
            restrictions[i]=nodeState::resolve(restrictions[i],parent!=none ? restrictions[parent] : uint8_t(0));
        }
    }
    local.swap(nextLocal);
    model.swap(nextModel);
    skin.swap(nextSkin);
    ++version;
    return true;
}

namespace {
// Hermite and Bezier describe the same cubic. Converting to controls
// gives a convex enclosure and lets us isolate a zero vector without
// relying on a particular frame rate or looking only at the midpoint.
using Controls=std::array<dvec4,4>;
bool cancellation(const Controls& p,int remaining=48) {
    for (int component=0;component<4;++component) {
        const double a=p[0][component],b=p[1][component],c=p[2][component],d=p[3][component];
        if (std::min({a,b,c,d})>0 || std::max({a,b,c,d})<0) return false;
    }
    if (!remaining) return true;
    const auto a=(p[0]+p[1])*.5,b=(p[1]+p[2])*.5,c=(p[2]+p[3])*.5;
    const auto d=(a+b)*.5,e=(b+c)*.5,f=(d+e)*.5;
    return cancellation({p[0],a,d,f},remaining-1) || cancellation({f,e,c,p[3]},remaining-1);
}

} // namespace

std::pair<double,double> rangeOfCubic(double a,double b,double c,double d,double first,double last) {
    double low=std::numeric_limits<double>::infinity(),high=-low;
    // Evaluate extrema by de Casteljau to keep large tangents away from
    // cancellation at a key. Solve the derivative in double precision.
    auto include=[&](double t) {
        if (!(t>=first && t<=last)) return;
        const double u=1-t,ab=u*a+t*b,bc=u*b+t*c,cd=u*c+t*d;
        const double value=u*(u*ab+t*bc)+t*(u*bc+t*cd);
        low=std::min(low,value);
        high=std::max(high,value);
    };
    include(first);
    include(last);
    const double x=d-3*c+3*b-a,y=2*(a-2*b+c),z=b-a;
    if (x==0) {
        if (y!=0) include(-z/y);
    } else {
        const double disc=y*y-4*x*z;
        if (disc>=0) {
            const double q=-.5*(y+std::copysign(std::sqrt(disc),y));
            include(q/x);
            if (q!=0) include(z/q);
        }
    }
    return {low,high};
}

namespace {
std::string location(const Rig& rig,uint32_t index,uint32_t node,double low,double high) {
    const auto& clip=rig.clips()[index];
    std::ostringstream stream;
    stream.precision(10);
    stream<<"Clip "<<index<<" ("<<clip.name<<") on node "<<node<<" ("<<rig.nodes()[node].name<<")";
    const auto joints=rig.joints();
    const auto joint=std::ranges::find(joints,node,&Joint::node);
    if (joint!=joints.end()) stream<<", joint "<<(joint-joints.begin());
    stream<<", interval ["<<low<<", "<<high<<"] s: ";
    return stream.str();
}
} // namespace

void Rig::validateMotion(std::stop_token stop) const {
    const auto check=[&] {
        if (stop.stop_requested()) throw std::runtime_error("Animation validation cancelled");
    };
    check();
    // Bound composition checks for very long clips or deep rigs. Every
    // channel interval below gets a continuous local-space check regardless
    // of this separate budget. Runtime publication remains transactional.
    constexpr uint64_t maxWork=16ull<<20;
    uint64_t totalKeys{};
    for (const auto& clip:clips()) for (const auto& c:clip.channels) totalKeys+=c.times.size();
    const auto span=std::max<uint64_t>(1,totalKeys*(nodes().size()+scalarCount())/maxWork+1);
    Pose probe(*this);
    uint64_t cursor{};
    for (uint32_t index=0;index<clips().size();++index) {
        const auto& clip=clips()[index];
        std::vector<double> times;
        for (const auto& c:clip.channels) {
            check();
            if (c.interpolation==Interpolation::WeightCurves || c.interpolation==Interpolation::TransformCurves) {
                // All drivers have been validated by the constructor. Probe
                // boundaries and interval midpoints with other channels.
                if (!(cursor%span) || times.empty()) {
                    times.push_back(0);
                    times.push_back(.5*double(c.times.back()));
                    times.push_back(c.times.back());
                }
                cursor+=c.times.size();
                continue;
            }
            const bool cubic=c.interpolation==Interpolation::Cubic;
            for (size_t key=0;key<c.times.size();++key,++cursor) {
                if (!(cursor&16383)) check();
                const auto t=double(c.times[key]);
                if (!(cursor%span)) times.push_back(t);
                if (!key || !cubic) continue;
                const double base=c.times[key-1];
                const size_t i=3*key-2,j=3*key+1;
                const double duration=t-base;
                auto issue=[&](const char* reason) {
                    throw std::invalid_argument(location(*this,index,c.node,base,t)+reason);
                };
                if (c.property==Property::Weights) {
                    const size_t groups=(restWeights(c.node).size()+3)/4;
                    for (size_t g=0;g<groups;++g) {
                        if (!(g&4095)) check();
                        const auto a=dvec4(c.values[groups*i+g]),d=dvec4(c.values[groups*j+g]);
                        const auto b=a+(duration/3)*dvec4(c.values[groups*(i+1)+g]);
                        const auto e=d-(duration/3)*dvec4(c.values[groups*(j-1)+g]);
                        for (int axis=0;axis<4;++axis) {
                            const auto [low,high]=rangeOfCubic(a[axis],b[axis],e[axis],d[axis]);
                            if (std::max(-low,high)>std::numeric_limits<float>::max()) issue("Cubic morph overflows");
                        }
                    }
                    continue;
                }
                const auto a=dvec4(c.values[i]),d=dvec4(c.values[j]);
                const auto b=a+(duration/3)*dvec4(c.values[i+1]);
                const auto e=d-(duration/3)*dvec4(c.values[j-1]);
                if (c.property==Property::Rotation) {
                    if (cancellation({a,b,e,d})) issue("Cubic rotation can cancel to a zero quaternion");
                } else for (int axis=0;axis<3;++axis) {
                    const auto [low,high]=rangeOfCubic(a[axis],b[axis],e[axis],d[axis]);
                    if (std::max(-low,high)>std::numeric_limits<float>::max()) issue("Cubic animation overflows");
                }
            }
        }
        if (times.empty()) continue;
        std::ranges::sort(times);
        times.erase(std::unique(times.begin(),times.end()),times.end());
        auto sample=[&](double at,double begin,double end) {
            check();
            try { probe.sample({index,at}); }
            catch (const std::invalid_argument& error) {
                auto where=probe.failedNode();
                if (where==none) where=clip.channels.front().node;
                throw std::invalid_argument(location(*this,index,where,begin,end)+error.what());
            }
        };
        double previous=times.front();
        for (auto t:times) {
            if (t!=previous) sample((t+previous)*.5,previous,t);
            sample(t,previous,t);
            previous=t;
        }
    }
}

} // namespace cosmic::animation
