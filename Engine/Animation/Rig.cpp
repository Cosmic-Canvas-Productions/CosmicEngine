#include "Rig.hpp"
#include <Core/Utf8.h>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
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
    const auto determinant=glm::determinant(glm::mat3(matrix));
    require(matrix[0].w==0 && matrix[1].w==0 && matrix[2].w==0 && matrix[3].w==1 &&
            finite(matrix[0]) && finite(matrix[1]) && finite(matrix[2]) && finite(matrix[3]) &&
            std::isfinite(determinant) && determinant!=0,"Invalid or singular animation transform");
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
    auto m=glm::mat4_cast(glm::quat(q.w,q.x,q.y,q.z));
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
    const dvec4 a(start);
    dvec4 b(end);
    double cosine=glm::dot(a,b);
    if (cosine<0) { b=-b; cosine=-cosine; }
    if (cosine>=0.99999) return unit(a*(1-fraction)+b*fraction);
    const double angle=std::acos(cosine);
    return unit(a*std::sin((1-fraction)*angle)+b*std::sin(fraction*angle));
}

vec4 linear(vec4 a,vec4 b,double t) {
    return vec4(dvec4(a)*(1-t)+dvec4(b)*t);
}

Local blend(const Local& a,const Local& b,double t) {
    return {vec3(linear(vec4(a.translation,0),vec4(b.translation,0),t)),slerp(a.rotation,b.rotation,t),
            vec3(linear(vec4(a.scale,0),vec4(b.scale,0),t))};
}

void validate(Channel& track) {
    const auto n=track.times.size();
    const bool cubic=track.interpolation==Interpolation::Cubic;
    require((cubic || track.interpolation==Interpolation::Linear || track.interpolation==Interpolation::Step) &&
            (track.property==Property::Translation || track.property==Property::Rotation ||
             track.property==Property::Scale),"Unknown animation channel");
    require(n>0 && (!cubic || n>=2) && track.values.size()==n*(cubic?3:1),"Invalid animation key count");
    float last=-1;
    for (float time:track.times) {
        require(std::isfinite(time) && time>=0 && time>last,"Expected increasing, non-negative key times");
        last=time;
    }
    for (size_t i=0;i<track.values.size();++i) {
        auto& v=track.values[i];
        require(finite(v) && (track.property==Property::Rotation || v.w==0),"Invalid animation key");
        if (cubic && i%3!=1) continue;
        if (track.property==Property::Rotation) rotation(v);
        else if (track.property==Property::Scale)
            require(v.x!=0 && v.y!=0 && v.z!=0,"Non-invertible scale key");
    }
}

vec4 interpolate(const Channel& c,double seconds,uint32_t& hint) {
    const auto& times=c.times;
    const auto last=uint32_t(times.size()-1);
    const bool cubic=c.interpolation==Interpolation::Cubic;
    const auto index=[&](uint32_t k) { return cubic ? k*3+1 : k; };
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
    const auto v=(2*ttt-3*tt+1)*dvec4(a)+(duration*(ttt-2*tt+t))*dvec4(c.values[i+1])+
                 (-2*ttt+3*tt)*dvec4(b)+(duration*(ttt-tt))*dvec4(c.values[j-1]);
    if (quaternion) return unit(v);
    constexpr double limit=std::numeric_limits<float>::max();
    require(std::abs(v.x)<=limit && std::abs(v.y)<=limit && std::abs(v.z)<=limit,"Cubic animation overflow");
    return vec4(v);
}

void checkWrap(Wrap wrap) {
    require(wrap==Wrap::Clamp || wrap==Wrap::Loop,"Unknown animation wrap mode");
}

} // namespace

struct Rig::Data {
    std::vector<Node> nodes;
    std::vector<Joint> joints;
    std::vector<Clip> clips;
    std::vector<uint32_t> order;
    std::vector<Local> rest;
    std::vector<float> durations;
    size_t width{};
};

Rig::Rig(std::vector<Node> nodes,std::vector<Joint> joints,std::vector<Clip> clips) {
    require(!nodes.empty() && nodes.size()<=maxNodes && joints.size()<=nodes.size() &&
            clips.size()<=maxClips,"Invalid animation dimensions");
    auto output=std::make_shared<Data>();
    const uint32_t n=uint32_t(nodes.size());
    auto& order=output->order;
    std::vector<uint32_t> child(n,none),sibling(n,none),roots(n);
    std::vector<mat4> rest(n);
    output->rest.reserve(n);
    order.reserve(n);
    for (uint32_t i=0;i<n;++i) {
        auto& node=nodes[i];
        require(node.name.size()<=1024 && validUtf8(node.name),"Invalid animation node name");
        require(node.parent==none || node.parent<n,"Missing animation parent");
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
    std::vector<uint8_t> jointNodes(n);
    for (const auto& j:joints) {
        require(j.node<n && !jointNodes[j.node],"Missing or repeated joint");
        jointNodes[j.node]=1;
        if (root==none) root=roots[j.node];
        require(root==roots[j.node],"All joints of a skin need a common ancestor");
        affine(j.inverseBind);
        affine(rest[j.node]*j.inverseBind);
    }

    output->durations.reserve(clips.size());
    std::vector<uint32_t> assigned(n*3);
    size_t tracks{},keys{};
    uint32_t sequence{};
    for (auto& clip:clips) {
        ++sequence;
        require(clip.name.size()<=1024 && validUtf8(clip.name),"Invalid animation clip name");
        require(!clip.channels.empty() && clip.channels.size()<=maxChannels-tracks,"Invalid animation track count");
        tracks+=clip.channels.size();
        output->width=std::max(output->width,clip.channels.size());
        float duration{};
        for (auto& c:clip.channels) {
            require(c.node<n && !nodes[c.node].matrix,"Animation channel needs a TRS target");
            require(c.times.size()<=maxKeys-keys,"Excessive animation keys");
            keys+=c.times.size();
            validate(c);
            auto& owner=assigned[c.node*3+uint32_t(c.property)];
            require(owner!=sequence,"Duplicate node property in clip");
            owner=sequence;
            duration=std::max(duration,c.times.back());
        }
        output->durations.push_back(duration);
    }
    output->nodes=std::move(nodes);
    output->joints=std::move(joints);
    output->clips=std::move(clips);
    data=std::move(output);
}

std::span<const Node> Rig::nodes() const noexcept { return data->nodes; }
std::span<const Joint> Rig::joints() const noexcept { return data->joints; }
std::span<const Clip> Rig::clips() const noexcept { return data->clips; }

uint64_t Rig::poseBytes() const noexcept {
    return nodes().size()*(2*sizeof(Local)+4*sizeof(mat4))+
           joints().size()*(2*sizeof(mat4))+data->width*(2*sizeof(uint32_t));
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
      one(asset.data->width,storage),two(one.size(),storage) {
    sample({});
}

void Pose::read(Time request,std::span<Local> result,std::span<uint32_t> hints) const {
    const auto& data=*asset.data;
    std::ranges::copy(data.rest,result.begin());
    if (request.clip==none) return;
    const auto end=data.durations[request.clip];
    const double t=request.wrap==Wrap::Loop && end>0 ? std::fmod(request.seconds,end) : request.seconds;
    uint32_t i{};
    for (const auto& channel:data.clips[request.clip].channels) {
        const auto v=interpolate(channel,t,hints[i++]);
        auto& dst=result[channel.node];
        switch (channel.property) {
        case Property::Translation: dst.translation=vec3(v); break;
        case Property::Rotation: dst.rotation=v; break;
        case Property::Scale: dst.scale=vec3(v); break;
        }
    }
}

bool Pose::sample(Time a,Time b,float weight) {
    const auto& data=*asset.data;
    for (auto request:{a,b}) {
        checkWrap(request.wrap);
        require((request.clip==none || request.clip<data.clips.size()) &&
                std::isfinite(request.seconds) && request.seconds>=0,"Invalid animation time or clip");
    }
    require(weight>=0 && weight<=1,"Invalid animation crossfade weight");
    if (weight==1) { a=b; weight=0; }
    read(a,first,one);
    if (weight>0) read(b,second,two);
    bool different=version==0;
    for (const auto index:data.order) {
        const auto& node=data.nodes[index];
        const auto parent=node.parent;
        if (node.matrix) nextLocal[index]=*node.matrix;
        else nextLocal[index]=matrix(weight>0 ? blend(first[index],second[index],weight) : first[index]);
        different=different || nextLocal[index]!=local[index];
        if (parent==none) nextModel[index]=nextLocal[index];
        else {
            nextModel[index]=nextModel[parent]*nextLocal[index];
            affine(nextModel[index]);
        }
    }
    if (!different) return false;
    for (size_t j=0;j<data.joints.size();++j) {
        const auto& joint=data.joints[j];
        nextSkin[j]=nextModel[joint.node]*joint.inverseBind;
        affine(nextSkin[j]);
    }
    if (version==UINT64_MAX) throw std::overflow_error("Animation revision exhausted");
    local.swap(nextLocal);
    model.swap(nextModel);
    skin.swap(nextSkin);
    ++version;
    return true;
}

} // namespace cosmic::animation
