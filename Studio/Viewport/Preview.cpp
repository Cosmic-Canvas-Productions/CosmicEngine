#include "Viewport.hpp"
#include <Assets/CubeAddress.hpp>
#include <Content/Images.h>
#include <Content/ExpressionColor.h>
#include <glm/gtc/quaternion.hpp>
#include <Content/Attachment.h>
#include <Content/GalleryBindings.hpp>
#include <Renderer/InstanceTransform.hpp>
#include <Scene/VisualBounds.hpp>

#include <unordered_map>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace {
using namespace cosmic;
using glm::vec2;
using glm::vec3;
using glm::vec4;

// CPU previews consume only the immutable, already validated library, with
// no new source parsing, device work or simulation. Keep preview lighting
// fixed as meshes turn. The game and Scene remain the lighting reference.
struct Layer {
    std::span<const uint8_t> color, surface;
    uint32_t side{};
    float cutoff{};
    bool decal{}, emissive{};
    content::SurfaceProfile profile{};
    vec3 radiance{};
    bool blend{};
    std::span<const uint8_t> reflectance{};
    MaterialSampling sampling{};
    bool frontOnly{};
    float roughnessOverride{-1}, metallicOverride{-1};
    std::span<const TextureTransform> transforms{};
    const CosmicOpacityPreview* opacity{};
};
struct Coordinates { vec2 color,finish,normal; };
struct Surface {
    vec3 base;
    float rough,metal;
    vec2 normal;
    float coverage;
    vec3 specular;
};
vec3 normalized(vec3 value,vec3 fallback) {
    const float d=glm::dot(value,value);
    return d>1e-18f && std::isfinite(d) ? value*(1.f/std::sqrt(d)) : fallback;
}
template<class T> vec4 read(std::span<const T> bytes,uint32_t index) {
    const auto* p=bytes.data()+size_t(index)*4;
    if constexpr (std::is_same_v<T,float>) return vec4(p[0],p[1],p[2],p[3]);
    return vec4(p[0],p[1],p[2],p[3])*(1.f/float(std::numeric_limits<T>::max()));
}
template<class T> vec4 filtered(std::span<const T> pixels,uint32_t side,TextureSampler sampler,vec2 uv,bool color,
                               uint32_t* seed=nullptr,uint32_t width=0,uint32_t height=0) {
    auto coordinate=[](float v,TextureSampler::Edge mode) {
        if (!std::isfinite(v)) return mode==TextureSampler::Edge::Clamp && v>0 ? 1.f : 0.f;
        if (mode==TextureSampler::Edge::Clamp) return std::clamp(v,0.f,1.f);
        if (mode==TextureSampler::Edge::Mirror) {
            const auto period=2*glm::fract(std::abs(v)*.5f);
            return std::min(period,2-period);
        }
        return v-std::trunc(v);
    };
    auto texel=[side](int i,TextureSampler::Edge edge) {
        if (edge==TextureSampler::Edge::Repeat) {
            const int wrapped=i%int(side);
            return uint32_t(wrapped<0 ? wrapped+int(side) : wrapped);
        }
        return uint32_t(std::clamp(i,0,int(side)-1));
    };
    const vec2 wrapped{coordinate(uv.x,sampler.s()),coordinate(uv.y,sampler.t())};
    if (seed) {
        const auto axis=[](float v,uint32_t size,TextureSampler::Edge edge) {
            int i=int(std::floor(double(v)*size));
            if (edge==TextureSampler::Edge::Repeat && i<0) i+=int(size);
            return uint32_t(std::clamp(i,0,int(size)-1));
        };
        *seed=axis(wrapped.y,height,sampler.t())*width+axis(wrapped.x,width,sampler.s());
    }
    auto at=[&](int x,int y) {
        auto value=read(pixels,texel(y,sampler.t())*side+texel(x,sampler.s()));
        if (color) for (int i=0;i<3;++i) {
            const float c=value[i];
            value[i]=c<=.04045f ? c/12.92f : std::pow((c+.055f)/1.055f,2.4f);
        }
        return value;
    };
    if (sampler.nearestMag())
        return at(int(std::floor(double(wrapped.x)*side)),int(std::floor(double(wrapped.y)*side)));
    const auto p=wrapped*float(side);
    const auto x=int(std::floor(p.x-.5f)),y=int(std::floor(p.y-.5f));
    const auto f=glm::fract(p-.5f);
    return glm::mix(glm::mix(at(x,y),at(x+1,y),f.x),glm::mix(at(x,y+1),at(x+1,y+1),f.x),f.y);
}
// An editor graph can change the opacity image independently of the
// published material. Keep each sample in its own coordinate system until
// the rasterizer has interpolated the actual mesh UVs.
void validateOpacity(const CosmicOpacityPreview& data,std::span<TextureTransform> mappings) {
    const auto invalid=[] { throw std::invalid_argument("Invalid opacity preview"); };
    if (!data.steps || bool(data.rgba)==bool(data.linear) || !data.stepCount || data.stepCount>TextureExpressions::maxSteps ||
        !data.imageCount || data.imageCount>data.stepCount || !data.side ||
        data.side>content::ImportOptions::maximumTextureSize ||
        uint64_t(data.imageCount)*data.side*data.side*4!=data.components ||
        data.mappingCount>mappings.size() || (data.mappingCount && !data.mappings) ||
        data.independent>1 || !(data.baseAlpha>=0 && data.baseAlpha<=1) ||
        data.channel>4 || data.invert>1 || data.complement>1 || (data.invert && data.complement) ||
        !(data.scale>=0 && data.scale<=65504) || !std::isfinite(data.bias) || !std::isfinite(data.gain)) invalid();
    for (uint32_t i=0;i<data.mappingCount;++i) {
        mappings[i]=std::bit_cast<TextureTransform>(data.mappings[i]);
        if (!mappings[i].valid()) invalid();
    }
    uint32_t depth=0;
    for (const auto& step:std::span(data.steps,data.stepCount)) {
        if (!step.op) {
            TextureStep binding;
            binding.sampler.bits=step.sampler;
            const auto sampler=binding.sampling();
            if (++depth>TextureExpressions::maxStack || step.sampler>=(TextureStep::vertexFlag<<1) ||
                !sampler.valid() || sampler.channel() || sampler.complemented() || step.image>=data.imageCount ||
                !step.width || !step.height || step.width>content::detail::maxTextureSide ||
                step.height>content::detail::maxTextureSide) invalid();
            for (float value:step.affine) if (!std::isfinite(value)) invalid();
        } else {
            const auto flags=step.op&(TextureStep::isolated|TextureStep::reverse);
            const auto mode=step.op^flags;
            if (mode<TextureStep::firstBlend || mode>TextureStep::lastBlend ||
                flags==(TextureStep::isolated|TextureStep::reverse) || !(step.opacity>0 && step.opacity<=1) ||
                !depth || (!(flags&TextureStep::isolated) && --depth==0)) invalid();
        }
    }
    if (depth!=1) invalid();
}

vec2 placedUV(const Layer& layer,uint32_t slot,bool direct,const auto& readUV) {
    if (direct || slot>=layer.transforms.size()) return readUV(slot);
    const auto& transform=layer.transforms[slot];
    const auto source=readUV(transform.source)*vec2(transform.scale[0],transform.scale[1]);
    const float c=std::cos(transform.rotation),s=std::sin(transform.rotation);
    return vec2(transform.offset[0],transform.offset[1])+glm::mat2(c,s,-s,c)*source;
}

vec4 applyOpacity(const Layer& layer,vec4 tint,const auto& coordinate) {
    if (!layer.opacity) return tint;
    const auto& data=*layer.opacity;
    std::array<vec4,TextureExpressions::maxStack> stack;
    const auto stride=size_t(data.side)*data.side*4;
    uint32_t depth=0,seed=0;
    for (uint32_t i=0;i<data.stepCount;++i) {
        const auto& step=data.steps[i];
        if (!step.op) {
            TextureStep binding;
            binding.sampler.bits=step.sampler;
            const auto sampler=binding.sampling();
            const auto src=coordinate(binding.direct() ? binding.vertexStream() : sampler.coordinate(),binding.direct());
            const auto* a=step.affine;
            const vec2 uv{src.x*a[0]+src.y*a[1]+a[2],src.x*a[3]+src.y*a[4]+a[5]};
            const auto sample=[&](const auto* pixels) {
                const auto plane=std::span(pixels+stride*step.image,stride);
                return filtered(plane,data.side,sampler,uv,false,&seed,step.width,step.height);
            };
            stack[depth++]=data.linear ? sample(data.linear) : sample(data.rgba);
        } else {
            const vec4 over=stack[--depth];
            const vec4 under=(step.op&TextureStep::isolated) ? vec4(0) : stack[--depth];
            stack[depth++]=content::detail::blendLayer(under,over,step.op,step.opacity,seed+i*0x9e3779b9u);
        }
    }
    const vec4 raw=stack[0]*data.gain+data.bias;
    const float value=data.channel==4 ? glm::dot(vec3(raw),vec3(.2126f,.7152f,.0722f)) : raw[data.channel];
    const float scaled=(data.invert ? 1-value : value)*data.scale;
    const float mask=std::clamp(data.complement ? 1-scaled : scaled,0.f,1.f);
    // Match nativeBaseColor before multiplying vertex coverage. Changing
    // the FP32 grouping can flip a fragment at the authored cutoff.
    tint.a*=data.independent ? data.baseAlpha*mask : mask;
    return tint;
}

Surface sample(const Layer& layer,Coordinates uv,vec4 tint) {
    if (!layer.side) return {{.48f,.53f,.62f},.47f,.18f,{},1,{}};
    const auto& maps=layer.sampling;
    auto c=filtered(layer.color,layer.side,maps.color,uv.color,true)*tint;
    // The independent socket has already included its scalar and mask.
    if (layer.opacity && layer.opacity->independent) c.a=tint.a;
    const auto s=filtered(layer.surface,layer.side,maps.surface,uv.finish,false);
    const auto normal=maps.normal==maps.surface ? s :
        filtered(layer.surface,layer.side,maps.normal,uv.normal,false);
    const auto spec=layer.reflectance.empty() ? vec3(0) :
        vec3(filtered(layer.reflectance,layer.side,maps.surface,uv.finish,true));
    const float rough=layer.roughnessOverride>=0 ? layer.roughnessOverride : s.z;
    const float metal=layer.metallicOverride>=0 ? layer.metallicOverride : s.w;
    return {vec3(c),glm::clamp(rough,.05f,1.f),metal,vec2(normal)*2.f-1.f,
            layer.decal ? 1-c.a : layer.blend ? c.a : c.a<layer.cutoff ? 0.f : 1.f,spec};
}
uint32_t pixel(vec3 rgb,float coverage) {
    rgb=glm::sqrt(glm::clamp(rgb*(1.f+.25f*rgb)/(1.f+rgb),vec3(0),vec3(1)));
    auto channel=[&](float value) {return uint32_t(value*coverage*255.f+.5f);};
    return (channel(1)<<24)|(channel(rgb.r)<<16)|(channel(rgb.g)<<8)|channel(rgb.b);
}

// As in Pane.slang, both interfaces and all round trips through the
// absorbing medium are included. A stationary back plate and soft boxes
// give an unambiguous change in reflection as the incidence angle changes.
uint32_t glass(content::SurfaceProfile profile,vec3 n,vec2 screen) {
    const auto eta=profile.ior,a=std::min(n.z,1.f);
    const auto b=std::sqrt(std::max(0.f,1-(1-a*a)/(eta*eta)));
    float f=0;
    if (eta>1) {
        const auto s=(a-eta*b)/(a+eta*b),p=(b-eta*a)/(b+eta*a);
        f=std::min(.5f*(s*s+p*p),1.f);
    }
    const float pass=std::exp(-profile.opticalDepth/std::max(b,1e-8f));
    const auto k=f*pass;
    const auto t=f>=1 ? 0.f : (1-f)*(1-f)*pass/((1-k)*(1+k));
    const auto r=f+k*t;
    const vec3 d=2.f*a*n-vec3(0,0,1);
    auto reflection=glm::mix(vec3(.055f,.062f,.079f),vec3(.66f,.78f,.98f),d.y*.5f+.5f);
    auto box=[&](vec3 axis,vec3 across,vec2 size) {
        auto z=glm::dot(axis,d);
        if (z<=0) return 0.f;
        const auto p=glm::abs(vec2(glm::dot(across,d),glm::dot(glm::cross(axis,across),d)))/z-size;
        return 1.f-glm::smoothstep(-.035f,.035f,std::max(p.x,p.y));
    };
    reflection+=vec3(8,7.6f,6.8f)*box({-.48f,.64f,.60f},{.8f,.60f,0},{.54f,.18f});
    reflection+=vec3(4,5,7)*box({.96f,0,-.28f},{0,1,0},{.76f,.15f});
    const float wave=std::sin((screen.x+.23f*screen.y)*21.f)*std::sin((screen.y-.23f*screen.x)*21.f);
    const float square=glm::smoothstep(-.15f,.15f,wave);
    const auto card=glm::mix(vec3(.075f,.098f,.14f),vec3(.23f,.29f,.38f),square);
    return pixel(reflection*r+card*t,1);
}

// Finite scattering layer, matching the front/back pigments of Leaf.slang.
void leaf(vec3 pigment,float q,vec3& front,vec3& back) {
    if (q<=0) {front=pigment;back=vec3(0);return;}
    if (q>=1) {front=vec3(0);back=vec3(1);return;}
    const float h=(1-q)/q;
    for (int i=0;i<3;++i) {
        const float r=pigment[i];
        if (r>=.9999f) {front[i]=1-q;back[i]=q;continue;}
        const float z=std::exp(-(1-r*r)/std::max(2*r,1e-8f)*h);
        const float inv=1.f/std::max(1-r*r*z*z,1e-8f);
        front[i]=r*(1-z*z)*inv;
        back[i]=z*(1-r*r)*inv;
    }
}

uint32_t light(const Layer& layer,Coordinates uv,vec4 tint,vec3 n,vec3 tangent,float orientation,vec2 screen) {
    n=normalized(n,{0,0,1});
    if (n.z<0) n=-n;
    if (layer.profile.model==content::SurfaceModel::Emitter) return pixel(layer.radiance*(1.f/1200.f),1);
    if (layer.profile.model==content::SurfaceModel::Glass) return glass(layer.profile,n,screen);
    const auto s=sample(layer,uv,tint);
    // Let pixel() round to the display precision, including alpha 1 and 2.
    if (!(s.coverage>0)) return 0;
    if (layer.profile.unlit()) return pixel(s.base,s.coverage);
    const auto t=normalized(tangent-n*glm::dot(tangent,n),{});
    const auto z=std::sqrt(std::max(0.f,1.f-glm::dot(s.normal,s.normal)));
    n=normalized(t*s.normal.x-orientation*glm::cross(n,t)*s.normal.y+n*z,n);
    const vec3 v(0,0,1);
    const bool foliage=layer.profile.model==content::SurfaceModel::Foliage;
    const bool cloth=layer.profile.model==content::SurfaceModel::Textile;
    const auto metal=foliage ? 0.f : s.metal;
    const auto fresnel=layer.reflectance.empty() ? glm::mix(vec3(.04f),s.base,metal) : s.specular;
    const auto sky=glm::mix(vec3(.085f,.072f,.069f),vec3(.39f,.46f,.58f),n.y*.5f+.5f);
    vec3 front=s.base*(1-metal),back(0),sheen(0);
    float weave=0;
    if (foliage) leaf(s.base,s.metal*layer.profile.weight,front,back);
    if (cloth) {
        weave=.84f*(1-metal);
        sheen=weave*(.12f+.42f*glm::sqrt(front));
        const auto pass=(1-metal)*layer.profile.weight;
        back=pass*glm::sqrt(front);
        front*=1-pass;
    }
    vec3 rgb=sky*(front+fresnel*(.75f*(1-weave)))+vec3(.25f,.26f,.29f)*back;
    // Two finite studio lights, a warm key and a cool rim.
    const auto lobe=[&](vec3 l,vec3 intensity,float spread) {
        const auto h=glm::normalize(l+v);
        const auto cosine=glm::dot(n,l);
        if (cosine<0) return intensity*(-cosine)*back;
        const auto nh=std::max(glm::dot(n,h),0.f);
        const float width=std::min(1.f,spread+s.rough*s.rough);
        const auto d=1.f+(width*width-1.f)*nh*nh;
        const auto distribution=(width*width)/(d*d);
        return intensity*cosine*(front+fresnel*(.32f*distribution*(1-weave)));
    };
    rgb+=lobe({-.49f,.70f,.52f},{1.25f,1.14f,1.02f},.19f);
    rgb+=lobe({.88f,.34f,-.33f},{.70f,.92f,1.39f},.33f);
    const auto edge=1.f-std::max(n.z,0.f);
    rgb+=edge*edge*edge*(fresnel+.11f)*.84f;
    if (cloth) rgb+=sheen*(.08f+edge*edge);
    if (layer.emissive) rgb+=s.base*2.7f;
    return pixel(rgb,s.coverage);
}

const standard::Model& galleryModel() {
    static const auto instance=gallery::createModel();
    return instance;
}

template<size_t N> uint32_t resolve(const std::array<std::string_view,N>& keys,const scene::Asset* asset) {
    const auto slot=asset ? std::ranges::find(keys,asset->source) : keys.end();
    if (slot==keys.end()) throw std::invalid_argument("No gallery binding for this preview");
    return uint32_t(slot-keys.begin());
}

Layer paint(const CosmicViewSource& input,uint64_t id) {
    if (!id) return {};
    if (input.library) {
        const auto* surface=input.library->material(id);
        if (!surface) throw std::invalid_argument("Missing material");
        const auto& d=*surface->data;
        const auto& factors=d.native.factors.scalarBindings;
        return {d.color,d.surface,input.library->textureSize(),d.cutoff,d.decal,false,d.profile,
                d.profile.radiance(d.color),d.blend,d.reflectance,d.sampling,d.renderFrontOnly(),
                factors[0].constant ? factors[0].scale : -1.f,factors[1].constant ? factors[1].scale : -1.f,
                d.native.factors.transforms};
    }
    const auto key=resolve(gallery::materialSources,input.catalog->find(scene::AssetKind::Material,id));
    const auto g=galleryModel().geometry();
    const auto side=g.baseColor.size;
    const auto bytes=size_t(side)*side*4;
    const bool emitter=key==gallery::Count;
    const auto start=bytes*(emitter ? uint32_t(gallery::Turquoise) : key);
    return {g.baseColor.rgba.subspan(start,bytes),g.surface.rgba.subspan(start,bytes),side,0,false,emitter};
}
constexpr uint64_t visitBudget=128ull*1024*1024;
struct Raster {
    int width;
    std::span<uint32_t> target;
    std::vector<float> depth;
    glm::mat3 rotation;
    vec3 center{};
    float scale{};
    uint64_t visits{};
    glm::mat3 linear{1},normals{1};
    vec3 offset{};
    float handedness{1};
    std::span<const vec4> posedTangents{};

    vec3 screen(vec3 position) const {
        const auto eye=rotation*(linear*position+offset-center);
        const auto half=float(width)*.5f-.5f;
        return {half+scale*eye.x,half-scale*eye.y,eye.z};
    }

    // One point or segment in screen space, clipped by the preview
    // extent. The cost pass uses identical projected lengths.
    void stroke(vec3 p,vec3 q,auto&& shade) {
        const auto length=std::max(std::abs(q.x-p.x),std::abs(q.y-p.y));
        if (!std::isfinite(length) || length>2.f*float(width))
            throw std::invalid_argument("Invalid preview segment");
        const int steps=std::max(1,int(std::ceil(length)));
        visits+=uint64_t(steps)+1;
        if (target.empty()) return;
        if (visits>visitBudget) throw std::runtime_error("Mesh exceeds the interactive preview budget");
        for (int step=0;step<=steps;++step) {
            const float t=float(step)/float(steps);
            const auto v=glm::mix(p,q,t);
            if (!(v.x>=-.5f && v.x<float(width)-.5f && v.y>=-.5f && v.y<float(width)-.5f)) continue;
            const auto at=size_t(int(v.y+.5f)*width+int(v.x+.5f));
            if (v.z<=depth[at]) continue;
            const uint32_t color=shade(t,(vec2(v)+.5f)/float(width));
            if (color) {target[at]=color;depth[at]=v.z;}
        }
    }

    // Editor markers are overlays. Project each segment's capsule onto
    // pixel centers so a thin ray or frustum stays legible when scaled
    // down in the browser. At joins, keep the strongest coverage.
    void marker(vec3 a,vec3 b,uint32_t color) {
        const vec2 p(screen(a)),q(screen(b)),d=q-p;
        const int major=std::abs(d.x)>std::abs(d.y) ? 0 : 1,minor=1-major;
        const float square=glm::dot(d,d);
        if (!std::isfinite(square)) throw std::invalid_argument("Invalid component preview segment");
        const float radius=std::max(.75f,.00375f*float(width));
        const int reach=int(std::ceil(1.5f*(radius+.5f)));
        const int first=std::max(0,int(std::floor(std::min(p[major],q[major])))-reach);
        const int last=std::min(width-1,int(std::ceil(std::max(p[major],q[major])))+reach);
        if (last<first) return;
        visits+=uint64_t(last-first+1)*uint64_t(2*reach+1);
        if (target.empty()) return;
        if (visits>visitBudget) throw std::runtime_error("Components exceed the interactive preview budget");
        for (int i=first;i<=last;++i) {
            const float t=d[major]!=0.f ? std::clamp((float(i)-p[major])/d[major],0.f,1.f) : 0.f;
            const int centerPixel=int(std::round(p[minor]+t*d[minor]));
            for (int j=std::max(0,centerPixel-reach);j<=std::min(width-1,centerPixel+reach);++j) {
                const int x=major ? j : i,y=major ? i : j;
                const auto delta=vec2(x,y)-p;
                const float along=square>0.f ? std::clamp(glm::dot(delta,d)/square,0.f,1.f) : 0.f;
                const float distance=glm::length(delta-along*d);
                const auto alpha=uint32_t(255.f*std::clamp(radius+.5f-distance,0.f,1.f)+.5f);
                auto& out=target[size_t(y*width+x)];
                if (alpha<=(out>>24)) continue;
                auto channel=[&](uint32_t shift) {return (((color>>shift&255u)*alpha+127)/255)<<shift;};
                out=channel(0)|channel(8)|channel(16)|(alpha<<24);
            }
        }
    }

    static vec2 coordinate(const Layer& layer,std::span<const Vertex> vertices,
                           const content::Geometry* geometry,uint32_t index,uint32_t slot,bool direct=false) {
        const auto uv=[&](uint32_t channel) {
            if (channel==0) return vertices[index].uv;
            if (channel==1) return vertices[index].uv1;
            const size_t stride=geometry ? geometry->uvStride() : 0;
            return channel-2<stride ? geometry->additionalUV[index*stride+channel-2] : vec2(0);
        };
        return placedUV(layer,slot,direct,uv);
    }

    void triangle(std::span<const Vertex> vertices,uint32_t ia,uint32_t ib,uint32_t ic,
                  const Layer& layer,const content::Geometry* geometry) {
        const auto& a=vertices[ia];
        const auto& b=vertices[ib];
        const auto& c=vertices[ic];
        const auto p=screen(a.position),q=screen(b.position),r=screen(c.position);
        const auto e=q-p,f=r-p;
        const float det=e.x*f.y-e.y*f.x;
        if (!std::isfinite(det) || std::abs(det)<1e-7f) return;
        if ((layer.frontOnly || layer.profile.model==content::SurfaceModel::UnlitFront) && det*handedness>0) return;
        const auto lo=glm::max(glm::min(p,glm::min(q,r)),vec3(0));
        const auto hi=glm::min(glm::max(p,glm::max(q,r)),vec3(float(width-1)));
        const auto x0=int(std::ceil(lo.x)),y0=int(std::ceil(lo.y));
        const auto x1=int(hi.x),y1=int(hi.y);
        if (x1<x0 || y1<y0) return;
        visits+=uint64_t(x1-x0+1)*uint64_t(y1-y0+1);
        if (target.empty()) return; // Budget preflight without shading or depth allocation.
        if (visits>visitBudget) throw std::runtime_error("Mesh exceeds the interactive preview budget");
        // Interpolate the common channels once. Optional opacity steps
        // can independently select raw or transformed mesh coordinates.
        struct Field {
            vec2 start,ab,ac;
            vec2 at(float u,float v) const { return start+u*ab+v*ac; }
        };
        const auto field=[&](TextureSampler sampler) {
            const auto slot=sampler.coordinate();
            const auto uv=[&](uint32_t index) { return coordinate(layer,vertices,geometry,index,slot); };
            const auto first=uv(ia);
            return Field{first,uv(ib)-first,uv(ic)-first};
        };
        const auto colorUV=field(layer.sampling.color),finishUV=field(layer.sampling.surface),
                   normalUV=field(layer.sampling.normal);
        const auto du=normalUV.ab,dv=normalUV.ac;
        const float sign=du.x*dv.y<dv.x*du.y ? -1.f : 1.f;
        const vec3 da=b.position-a.position,db=c.position-a.position;
        const auto tangent=rotation*(linear*(sign*(dv.y*da-du.y*db)));
        auto tangents=posedTangents;
        if (tangents.empty() && geometry) tangents=geometry->tangents;
        const bool hasTangent=!tangents.empty() && tangents[ia].w!=0;
        const auto authored=[&](uint32_t index) {
            if (!hasTangent) return vec4(0);
            const auto source=tangents[index];
            const auto t=normalized(rotation*(linear*vec3(source)),{});
            return vec4(t,source.w*handedness);
        };
        const auto ta=authored(ia),tb=authored(ib)-ta,tc=authored(ic)-ta;
        const bool tinted=geometry && !geometry->colors.empty();
        const auto n=rotation*normals;
        const auto normal=n*a.normal,nb=n*(b.normal-a.normal),nc=n*(c.normal-a.normal);
        for (int y=y0;y<=y1;++y) for (int x=x0;x<=x1;++x) {
            const float dx=float(x)-p.x,dy=float(y)-p.y;
            const float u=(dx*f.y-dy*f.x)/det,v=(dy*e.x-dx*e.y)/det;
            if (u<-.00001f || v<-.00001f || u+v>1.00001f) continue;
            const float z=p.z+e.z*u+f.z*v;
            auto at=size_t(y*width+x);
            if (z<=depth[at]) continue;
            const auto tint=tinted ? geometry->colors[ia]*(1-u-v)+geometry->colors[ib]*u+
                geometry->colors[ic]*v : vec4(1);
            const auto frame=ta+u*tb+v*tc;
            const bool useFrame=std::abs(frame.w)>1e-5f && glm::dot(vec3(frame),vec3(frame))>1e-14f;
            const auto channelUV=[&](uint32_t slot,bool direct) {
                // Match shader FP32 order at nearest-texel boundaries.
                // Transforming each corner first can move a tap by one ULP.
                return placedUV(layer,slot,direct,[&](uint32_t raw) {
                    const auto get=[&](uint32_t index) {return coordinate(layer,vertices,geometry,index,raw,true);};
                    const auto start=get(ia);
                    return start+u*(get(ib)-start)+v*(get(ic)-start);
                });
            };
            const auto resolved=[&](TextureSampler sampler,const Field& fieldUV) {
                const auto slot=sampler.coordinate();
                return slot<layer.transforms.size() ? channelUV(slot,false) : fieldUV.at(u,v);
            };
            const Coordinates uv{resolved(layer.sampling.color,colorUV),resolved(layer.sampling.surface,finishUV),
                                 resolved(layer.sampling.normal,normalUV)};
            const auto masked=applyOpacity(layer,tint,channelUV);
            const auto color=light(layer,uv,masked,normal+nb*u+nc*v,useFrame ? vec3(frame) : tangent,
                                   useFrame ? (frame.w<0 ? -1.f : 1.f) : sign*handedness,
                                   (vec2(x,y)+.5f)/float(width));
            if (color) {target[at]=color;depth[at]=z;}
        }
    }

    void section(std::span<const Vertex> vertices,std::span<const uint32_t> indices,MeshRange range,const Layer& layer,
                 const content::Geometry* geometry=nullptr,MeshTopology topology=MeshTopology::Triangles) {
        if (!validElements(topology,range.indexCount)) throw std::invalid_argument("Invalid preview topology");
        auto parts=indices.subspan(range.firstIndex,range.indexCount);
        if (topology==MeshTopology::Triangles) {
            for (size_t i=0;i<parts.size();i+=3)
                triangle(vertices,parts[i],parts[i+1],parts[i+2],layer,geometry);
            return;
        }
        auto finish=layer;
        if (unlitElements(topology)) finish.profile.model=content::SurfaceModel::Unlit;
        const auto count=elementWidth(topology);
        for (size_t i=0;i<parts.size();i+=count) {
            const auto a=parts[i],b=parts[i+count-1];
            const auto& start=vertices[a];
            const auto& end=vertices[b];
            stroke(screen(start.position),screen(end.position),[&](float t,vec2 film) {
                const auto channelUV=[&](uint32_t channel,bool direct) {
                    return placedUV(layer,channel,direct,[&](uint32_t raw) {
                        return glm::mix(coordinate(layer,vertices,geometry,a,raw,true),
                                        coordinate(layer,vertices,geometry,b,raw,true),t);
                    });
                };
                const auto uv=[&](TextureSampler sampler) {return channelUV(sampler.coordinate(),false);};
                const auto normal=rotation*normals*glm::mix(start.normal,end.normal,t);
                const auto tint=geometry && !geometry->colors.empty() ?
                    glm::mix(geometry->colors[a],geometry->colors[b],t) : vec4(1);
                const auto& maps=layer.sampling;
                return light(finish,{uv(maps.color),uv(maps.surface),uv(maps.normal)},
                             applyOpacity(finish,tint,channelUV),normal,{},1,film);
            });
        }
    }
};

glm::mat3 orbitRotation(float yaw,float pitch) {
    const auto h=std::sin(yaw),c=std::cos(yaw),s=std::sin(pitch),v=std::cos(pitch);
    return glm::mat3({c,-s*h,v*h},{0,v,s},{-h,-s*c,v*c});
}

Raster framed(std::span<uint32_t> output,uint32_t side,float yaw,float pitch,vec3 lower,vec3 upper) {
    const auto rotation=orbitRotation(yaw,pitch);
    const auto center=lower*.5f+upper*.5f;
    const auto extent=upper*.5f-lower*.5f;
    const auto radius=glm::abs(rotation[0])*extent.x+glm::abs(rotation[1])*extent.y+glm::abs(rotation[2])*extent.z;
    const float scale=.457f*float(side)/std::max(.000001f,std::max(radius.x,radius.y));
    if (!(scale>0 && std::isfinite(scale))) throw std::invalid_argument("Invalid model preview bounds");
    std::ranges::fill(output,0u);
    return {int(side),output,std::vector<float>(output.size(),-std::numeric_limits<float>::max()),rotation,center,scale};
}

uint64_t elementCount(const content::Geometry& geo) {
    if (geo.topologies.empty()) return geo.indices.size()/3;
    uint64_t count=0;
    for (size_t i=0;i<geo.topologies.size();++i) {
        const auto n=geo.sections.empty() ? uint32_t(geo.indices.size()) : geo.sections.at(i).indexCount;
        const auto mode=geo.topology(i);
        if (!validElements(mode,n)) throw std::invalid_argument("Invalid preview topology");
        count+=n/elementWidth(mode);
    }
    return count;
}

// Apply the authored rest pose once per animated mesh. A GPU instance
// uses its own mesh placement, separate from the editable hierarchy and
// from the palette that already includes each joint's inverse bind.
struct RestMeshes {
    struct Skin {
        std::vector<Vertex> vertices;
        std::vector<vec4> tangents;
        Bounds bounds{};
    };
    const content::Character* actor;
    std::optional<animation::Pose> pose;
    std::unordered_map<scene::AssetId,Skin> skins;

    bool hidden(const scene::Object& object) {
        if (!actor || !actor->rig().hasNodeFlags()) return false;
        uint32_t node{};
        if (object.mesh) {
            const auto* part=actor->part(object.mesh->asset);
            if (!part) return false;
            node=part->rigNode;
        } else if (object.mount && !object.mount->controller()) {
            node=content::detail::attachmentNode(*object.mount,actor->rig(),actor->parts(),actor->nodeTracks(),
                                                 actor->sources(),&content::CharacterSource::firstNode);
        } else return false;
        if (!pose) pose.emplace(actor->rig());
        return (pose->nodeFlags(node)&scene::Object::hidden)!=0;
    }

    const Skin* find(const content::Mesh& mesh) {
        const auto* part=actor ? actor->part(mesh.id) : nullptr;
        if (!part) return nullptr;
        auto [it,inserted]=skins.try_emplace(mesh.id);
        auto& skin=it->second;
        if (inserted) {
            if (!pose) pose.emplace(actor->rig());
            const auto& geo=*mesh.data;
            skin.vertices=geo.vertices;
            skin.tangents=geo.tangents;
            content::CharacterView::skin(actor->influenceTable(),part->firstVertex,*pose,skin.vertices,skin.tangents);
            auto& box=skin.bounds;
            box.lower=box.upper=skin.vertices[geo.indices.front()].position;
            for (auto index:geo.indices) {
                box.lower=glm::min(box.lower,skin.vertices[index].position);
                box.upper=glm::max(box.upper,skin.vertices[index].position);
            }
        }
        return &skin;
    }
    const glm::mat4& nodeTransform(scene::AssetId mesh) const {
        const auto* part=actor ? actor->part(mesh) : nullptr;
        if (!part || !pose) throw std::invalid_argument("Missing model preview pose");
        return pose->models()[part->rigNode];
    }
};

// Keep every primitive, including thin or disconnected parts. For high
// overdraw use the very same projection and clipping as the final draw
// to choose a smaller sample grid before spending any shading budget.
template<class Draw> uint32_t adaptive(std::span<uint32_t> output,uint32_t side,float yaw,float pitch,
                                       vec3 lower,vec3 upper,uint64_t elements,Draw draw) {
    uint32_t actual=side;
    if (elements*side*side>visitBudget) {
        constexpr uint32_t minimum=32;
        for (unsigned attempt=0;;++attempt) {
            auto probe=framed({},actual,yaw,pitch,lower,upper);
            draw(probe);
            if (probe.visits<=visitBudget) break;
            if (actual==minimum)
                throw std::runtime_error("Dense geometry exceeds the CPU preview budget even at 32 px");
            auto ratio=std::sqrt(double(visitBudget)/double(probe.visits));
            actual=attempt>=1 ? minimum : std::max(minimum,uint32_t(.95*double(actual)*ratio));
        }
    }
    auto raster=framed(output.first(size_t(actual)*actual),actual,yaw,pitch,lower,upper);
    draw(raster);
    if (actual<side) {
        // Expand in reverse. Each source pixel is at or below its
        // destination index, so no additional output allocation is needed.
        for (uint32_t y=side;y--;) {
            uint32_t sy=(2*y+1)*actual/(2*side);
            for (uint32_t x=side;x--;) {
                uint32_t sx=(2*x+1)*actual/(2*side);
                output[size_t(y)*side+x]=output[size_t(sy)*actual+sx];
            }
        }
    }
    return actual;
}

struct ModelTransform {
    glm::mat4 world{1};
    bool inherited{},hidden{};
};

// Environment-only sources have no bounded surface for the orbit camera.
// Draw a perspective view of the authored cube, with marker overlays
// where the same source also contains cameras or local lights.
void previewSky(std::span<uint32_t> output,uint32_t side,float yaw,float pitch,const content::ImageLight& sky) {
    const auto& header=sky.header;
    uint32_t level=0;
    while (level+1<header.mipCount && (header.faceSize>>(level+1))>=side) ++level;
    const auto width=header.faceSize>>level;
    const auto& q=header.rotation;
    const auto inverse=glm::mat3_cast(glm::quat(q.w,-q.x,-q.y,-q.z))*glm::transpose(orbitRotation(yaw,pitch));
    struct Sample {uint32_t pixel,channel;};
    std::array<std::vector<Sample>,6> faces;
    const auto scale=2.f/float(side);
    for (uint32_t y=0;y<side;++y) for (uint32_t x=0;x<side;++x) {
        const auto i=y*side+x;
        if (output[i]) continue;
        const auto ray=inverse*vec3((float(x)+.5f)*scale-1,1-(float(y)+.5f)*scale,-1);
        const auto texel=cubeAddress(ray,width);
        faces[texel.z].push_back({i,(texel.y*width+texel.x)*3});
    }
    std::vector<float> rgb;
    for (size_t face=0;face<faces.size();++face) {
        if (faces[face].empty()) continue;
        const auto& image=sky.faces.at(size_t(level)*6+face);
        rgb.resize(size_t(width)*width*3);
        content::detail::decodeSkyFace({image.encoded.data(),image.encoded.size()},width,rgb,{});
        for (const auto& [dest,src]:faces[face]) {
            const vec3 value(rgb[src],rgb[src+1],rgb[src+2]);
            output[dest]=pixel(glm::min(value*header.intensity,vec3(2)),1);
        }
    }
}

// A camera or light collection has no drawable surface. Show editor
// markers in the authored rest frame without adding a mesh to the model.
uint32_t components(std::span<uint32_t> output,uint32_t side,float yaw,float pitch,
                    std::span<const scene::Object> objects,std::span<const ModelTransform> world) {
    auto visit=[&](auto&& callback) {
        for (const auto& item:objects) {
            const auto& transform=world[size_t(item.transform.id)];
            if (!item.camera && (!item.light || transform.hidden)) continue;
            auto frame=transform.world;
            if (item.mount) frame*=item.mount->rest;
            callback(item,frame);
        }
    };
    vec3 lower(std::numeric_limits<float>::max()),upper(-lower);
    uint64_t count=0;
    visit([&](const scene::Object&,const glm::mat4& frame) {
        lower=glm::min(lower,vec3(frame[3]));
        upper=glm::max(upper,vec3(frame[3]));
        ++count;
    });
    if (!count) {
        // A valid model can start fully hidden. Its thumbnail is
        // transparent until the source enables a drawable or lamp.
        std::ranges::fill(output,0u);
        return side;
    }
    const auto middle=.5f*lower+.5f*upper;
    const auto extent=.5f*upper-.5f*lower;
    const float span=std::max({extent.x,extent.y,extent.z});
    const float size=span>0 ? .35f*span : 1.f;
    auto marks=[&](auto&& line) {
        visit([&](const scene::Object& item,const glm::mat4& frame) {
            const auto eye=vec3(frame[3])-middle;
            const auto x=size*normalized(vec3(frame[0]),{1,0,0});
            const auto y=size*normalized(vec3(frame[1]),{0,1,0});
            const auto z=size*normalized(vec3(frame[2]),{0,0,1});
            if (item.camera) {
                constexpr uint32_t color=0xff89cef8u;
                const auto& projection=item.camera->projection;
                const bool ortho=projection.orthographicHeight>0;
                const auto aspect=projection.aspectRatio>0 ? projection.aspectRatio : 1.5f;
                const auto w=.7f*std::min(aspect,1.f)*x,h=.7f/std::max(aspect,1.f)*y;
                const vec3 corners[]={-w-h,w-h,w+h,-w+h};
                for (int i=0;i<4;++i) {
                    const auto a=corners[i],b=corners[(i+1)%4];
                    line(eye-z+a,eye-z+b,color);
                    line(ortho ? eye+a : eye,eye-z+a,color);
                    if (ortho) line(eye+a,eye+b,color);
                }
                line(eye-z+h-.25f*w,eye-z+h+.16f*y,color);
                line(eye-z+h+.25f*w,eye-z+h+.16f*y,color);
            }
            if (item.light && !world[size_t(item.transform.id)].hidden) {
                const auto rgb=item.light->intensity;
                const auto color=pixel(.23f+rgb/std::max({rgb.r,rgb.g,rgb.b,.001f}),1);
                for (auto axis:{x,y,z,.6f*(x+y+z),.6f*(x+y-z),.6f*(x-y+z),.6f*(x-y-z)})
                    line(eye-.48f*axis,eye+.48f*axis,color);
                if (item.light->directional || item.light->outerRadians>0) {
                    line(eye,eye-z,color);
                    line(eye-z,eye-.8f*z+.15f*x,color);
                    line(eye-z,eye-.8f*z-.15f*x,color);
                }
            }
        });
    };
    lower=vec3(std::numeric_limits<float>::max());
    upper=-lower;
    marks([&](vec3 a,vec3 b,uint32_t) {
        lower=glm::min(lower,glm::min(a,b));
        upper=glm::max(upper,glm::max(a,b));
    });
    return adaptive(output,side,yaw,pitch,lower,upper,24*count,[&](Raster& raster) {
        marks([&](vec3 a,vec3 b,uint32_t color) { raster.marker(a,b,color); });
    });
}
} // namespace

uint32_t CosmicViewSource::thumbnail(uint64_t meshId,uint64_t materialId,uint32_t side,float yaw,float pitch,
                                  std::span<uint32_t> output,std::span<const uint8_t> base,
                                  std::span<const uint8_t> surface,uint32_t textureSide,float cutoff,
                                  cosmic::content::SurfaceProfile profile,std::span<const uint8_t> reflectance,
                                  cosmic::MaterialSampling sampling,bool frontOnly,bool blend,
                                  const CosmicOpacityPreview* opacity) const {
    if (!catalog) throw std::invalid_argument("No project catalog");
    std::ranges::fill(output,0u);
    // BakedSurface writes opaque alpha as 255, leaving straight opacity for blends.
    auto layer=textureSide ? Layer{base,surface,textureSide,cutoff,false,false,profile,profile.radiance(base),
                                         blend && cutoff==0,reflectance,sampling,frontOnly}
                                 : paint(*this,materialId);
    std::array<cosmic::TextureTransform,cosmic::maxTextureCoordinates> mappings;
    if (opacity) {
        validateOpacity(*opacity,mappings);
        layer.opacity=opacity;
        layer.transforms=std::span(mappings).first(opacity->mappingCount);
    }
    if (!meshId) {
        constexpr float pi=3.14159265f;
        for (uint32_t y=0;y<side;++y) for (uint32_t x=0;x<side;++x) {
            const auto p=(vec2(x,y)+.5f-float(side)*.5f)/(.442f*float(side));
            const auto z2=1.f-glm::dot(p,p);
            if (z2<=0) continue;
            const vec3 n(p.x,-p.y,std::sqrt(z2));
            const vec2 uv(.5f+(std::atan2(n.x,n.z)+yaw)/(2*pi),.5f+(std::asin(p.y)+pitch)/pi);
            const auto field=[&](uint32_t slot,bool direct) {
                return placedUV(layer,slot,direct,[&](uint32_t) {return uv*2.f;});
            };
            const auto& maps=layer.sampling;
            const Coordinates coords{field(maps.color.coordinate(),false),field(maps.surface.coordinate(),false),
                                     field(maps.normal.coordinate(),false)};
            output[size_t(y)*side+x]=light(layer,coords,applyOpacity(layer,vec4(1),field),n,{n.z,0,-n.x},1,
                                         (vec2(x,y)+.5f)/float(side));
        }
        return side;
    }
    const auto* entry=library ? library->mesh(meshId) : nullptr;
    if (library && !entry) throw std::invalid_argument("Missing mesh");
    const auto slot=library ? 0u : resolve(gallery::meshSources,catalog->find(scene::AssetKind::Mesh,meshId));
    const auto bounds=entry ? entry->bounds : galleryModel().mesh(slot).bounds;
    if (entry) {
        const auto& geo=*entry->data;
        return adaptive(output,side,yaw,pitch,bounds.lower,bounds.upper,elementCount(geo),[&](Raster& raster) {
            for (size_t i=0;i<entry->materials.size();++i) {
                const auto range=geo.sections.empty() ? MeshRange{0,uint32_t(geo.indices.size())} : geo.sections.at(i);
                raster.section(geo.vertices,geo.indices,range,materialId || textureSide ? layer : paint(*this,entry->materials[i]),
                               &geo,geo.topology(i));
            }
        });
    }
    const auto& model=galleryModel();
    const auto geometry=model.geometry();
    const auto& mesh=model.mesh(slot);
    return adaptive(output,side,yaw,pitch,bounds.lower,bounds.upper,geometry.indices.size()/3,[&](Raster& raster) {
        for (uint32_t i=0;i<mesh.primitiveCount;++i)
            raster.section(geometry.vertices,geometry.indices,model.primitive(mesh.firstPrimitive+i).range,layer);
    });
}

// Reuse the same immutable model as placement. The synthetic root and
// transform-only ancestors affect world space but contribute no geometry.
uint32_t CosmicViewSource::modelThumbnail(const cosmic::scene::Prefab& model,uint32_t side,float yaw,float pitch,
                                      std::span<uint32_t> output) const {
    if (!library) throw std::invalid_argument("No model library");
    const auto objects=model.objects();
    std::vector<ModelTransform> world;
    world.reserve(objects.size()+1);
    world.emplace_back();
    vec3 lower(std::numeric_limits<float>::max()),upper(-lower);
    RestMeshes rest{character.get(),{},{}};
    uint64_t elements=0;
    for (const auto& object : objects) {
        const auto& transform=object.transform;
        if (transform.id!=world.size() || transform.parent>=world.size())
            throw std::invalid_argument("Invalid model hierarchy");
        const auto& parent=world[size_t(transform.parent)];
        const auto objectWorld=parent.world*transform.local;
        const bool inherited=(nodeState::resolve(object.nodeFlags,parent.inherited ? nodeState::hidden : 0)&nodeState::hidden)!=0;
        const bool hidden=inherited || rest.hidden(object);
        world.push_back({objectWorld,inherited,hidden});
        if (!object.mesh || hidden) continue;
        const auto* entry=library->mesh(object.mesh->asset);
        if (!entry || entry->materials.size()!=object.mesh->materials.size())
            throw std::invalid_argument("Model bindings changed. Reopen the preview.");
        elements+=elementCount(*entry->data);
        if (elements>32ull*1024*1024) throw std::runtime_error("Model exceeds the interactive preview budget. Choose a mesh.");
        const auto* posed=rest.find(*entry);
        const auto placement=scene::detail::visualWorld(objectWorld,*object.mesh,rest);
        const auto& b=posed ? posed->bounds : entry->bounds;
        const auto center=vec3(placement*vec4((b.lower+b.upper)*.5f,1));
        const auto half=(b.upper-b.lower)*.5f;
        const auto extent=glm::abs(vec3(placement[0]))*half.x+glm::abs(vec3(placement[1]))*half.y+
                          glm::abs(vec3(placement[2]))*half.z;
        lower=glm::min(lower,center-extent);
        upper=glm::max(upper,center+extent);
    }
    if (!elements) {
        const auto actual=components(output,side,yaw,pitch,objects,world);
        const auto models=library->models();
        const auto source=std::ranges::find(models,model.info(),&content::ModelSource::info);
        if (source!=models.end() && source->imageLight) {
            const auto lights=library->imageLights();
            const auto light=std::ranges::find(lights,source->imageLight,&content::ImageLight::id);
            if (light==lights.end()) throw std::invalid_argument("Missing source environment for preview");
            previewSky(output,side,yaw,pitch,*light);
        }
        return actual;
    }
    return adaptive(output,side,yaw,pitch,lower,upper,elements,[&](Raster& raster) {
        for (const auto& object : objects) {
            if (!object.mesh || world[size_t(object.transform.id)].hidden) continue;
            const auto& entry=*library->mesh(object.mesh->asset);
            const auto& geo=*entry.data;
            const auto* posed=rest.find(entry);
            const auto& vertices=posed ? posed->vertices : geo.vertices;
            raster.posedTangents=posed ? std::span<const vec4>(posed->tangents) : std::span<const vec4>();
            const auto placement=scene::detail::visualWorld(world[size_t(object.transform.id)].world,*object.mesh,rest);
            raster.linear=glm::mat3(placement);
            raster.offset=vec3(placement[3]);
            const float determinant=glm::determinant(raster.linear);
            raster.handedness=determinant<0 ? -1.f : 1.f;
            raster.normals=glm::mat3(cosmic::instance::normalTransform(raster.linear));
            for (size_t i=0;i<entry.materials.size();++i) {
                const auto range=geo.sections.empty() ? MeshRange{0,uint32_t(geo.indices.size())} : geo.sections.at(i);
                raster.section(vertices,geo.indices,range,paint(*this,object.mesh->materials[i]),&geo,geo.topology(i));
            }
        }
    });
}
