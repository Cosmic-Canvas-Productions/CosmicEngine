#include "Viewport.hpp"
#include <Content/GalleryBindings.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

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
};
struct Surface {
    vec3 base;
    float rough,metal;
    vec2 normal;
    float coverage;
};
vec3 normalized(vec3 value,vec3 fallback) {
    const float d=glm::dot(value,value);
    return d>1e-18f && std::isfinite(d) ? value*(1.f/std::sqrt(d)) : fallback;
}
vec4 read(std::span<const uint8_t> bytes,uint32_t index) {
    const auto* p=bytes.data()+size_t(index)*4;
    return vec4(p[0],p[1],p[2],p[3])*(1.f/255.f);
}
Surface sample(const Layer& layer,vec2 uv) {
    if (!layer.side) return {{.48f,.53f,.62f},.47f,.18f,{},1};
    const uint32_t side=layer.side;
    if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) uv={};
    const vec2 p=glm::fract(uv)*float(side)-.5f;
    const auto x=uint32_t(int(std::floor(p.x))+int(side))%side;
    const auto y=uint32_t(int(std::floor(p.y))+int(side))%side;
    const auto r=(x+1)%side,b=(y+1)%side;
    const auto f=glm::fract(p);
    auto filter=[&](std::span<const uint8_t> pixels) {
        const auto top=glm::mix(read(pixels,y*side+x),read(pixels,y*side+r),f.x);
        const auto bottom=glm::mix(read(pixels,b*side+x),read(pixels,b*side+r),f.x);
        return glm::mix(top,bottom,f.y);
    };
    const vec4 c=filter(layer.color),s=filter(layer.surface);
    const auto rgb=vec3(c);
    // Approximate transfer for a small neutral-light proof.
    return {rgb*rgb,glm::clamp(s.z,.05f,1.f),s.w,vec2(s)*2.f-1.f,
            layer.decal ? 1-c.a : c.a<layer.cutoff ? 0.f : 1.f};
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

uint32_t light(const Layer& layer,vec2 uv,vec3 n,vec3 tangent,float orientation,vec2 screen) {
    n=normalized(n,{0,0,1});
    if (n.z<0) n=-n;
    if (layer.profile.model==content::SurfaceModel::Emitter) return pixel(layer.radiance*(1.f/1200.f),1);
    if (layer.profile.model==content::SurfaceModel::Glass) return glass(layer.profile,n,screen);
    const auto s=sample(layer,uv);
    if (s.coverage<.01f) return 0;
    const auto t=normalized(tangent-n*glm::dot(tangent,n),{1,0,0});
    const auto z=std::sqrt(std::max(0.f,1.f-glm::dot(s.normal,s.normal)));
    n=normalized(t*s.normal.x+orientation*glm::cross(n,t)*s.normal.y+n*z,n);
    const vec3 v(0,0,1);
    const bool foliage=layer.profile.model==content::SurfaceModel::Foliage;
    const bool cloth=layer.profile.model==content::SurfaceModel::Textile;
    const auto metal=foliage ? 0.f : s.metal;
    const auto fresnel=glm::mix(vec3(.04f),s.base,metal);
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
        return {d.color,d.surface,input.library->textureSize(),d.cutoff,d.decal,false,d.profile,d.profile.radiance(d.color)};
    }
    const auto key=resolve(gallery::materialSources,input.catalog->find(scene::AssetKind::Material,id));
    const auto g=galleryModel().geometry();
    const auto side=g.baseColor.size;
    const auto bytes=size_t(side)*side*4;
    const bool emitter=key==gallery::Count;
    const auto start=bytes*(emitter ? uint32_t(gallery::Turquoise) : key);
    return {g.baseColor.rgba.subspan(start,bytes),g.surface.rgba.subspan(start,bytes),side,0,false,emitter};
}
struct Raster {
    int width;
    std::span<uint32_t> target;
    std::vector<float> depth;
    glm::mat3 rotation;
    vec3 center{};
    float scale{};
    uint64_t visits{};

    vec3 screen(vec3 position) const {
        const auto eye=rotation*(position-center);
        const auto half=float(width)*.5f-.5f;
        return {half+scale*eye.x,half-scale*eye.y,eye.z};
    }

    void triangle(const Vertex& a,const Vertex& b,const Vertex& c,const Layer& layer) {
        const auto p=screen(a.position),q=screen(b.position),r=screen(c.position);
        const auto e=q-p,f=r-p;
        const float det=e.x*f.y-e.y*f.x;
        if (!std::isfinite(det) || std::abs(det)<1e-7f) return;
        const auto lo=glm::max(glm::min(p,glm::min(q,r)),vec3(0));
        const auto hi=glm::min(glm::max(p,glm::max(q,r)),vec3(float(width-1)));
        const auto x0=int(std::ceil(lo.x)),y0=int(std::ceil(lo.y));
        const auto x1=int(hi.x),y1=int(hi.y);
        if (x1<x0 || y1<y0) return;
        visits+=uint64_t(x1-x0+1)*uint64_t(y1-y0+1);
        if (visits>128ull*1024*1024) throw std::runtime_error("Mesh exceeds the interactive preview budget");
        const auto ab=b.uv-a.uv,ac=c.uv-a.uv;
        const float sign=ab.x*ac.y<ac.x*ab.y ? -1.f : 1.f;
        const vec3 da=b.position-a.position,db=c.position-a.position;
        const auto tangent=rotation*(sign*(ac.y*da-ab.y*db));
        const auto normal=rotation*a.normal,nb=rotation*(b.normal-a.normal),nc=rotation*(c.normal-a.normal);
        for (int y=y0;y<=y1;++y) for (int x=x0;x<=x1;++x) {
            const float dx=float(x)-p.x,dy=float(y)-p.y;
            const float u=(dx*f.y-dy*f.x)/det,v=(dy*e.x-dx*e.y)/det;
            if (u<-.00001f || v<-.00001f || u+v>1.00001f) continue;
            const float z=p.z+e.z*u+f.z*v;
            auto at=size_t(y*width+x);
            if (z<=depth[at]) continue;
            const auto color=light(layer,a.uv+u*ab+v*ac,normal+nb*u+nc*v,tangent,sign,
                                   (vec2(x,y)+.5f)/float(width));
            if (color) {target[at]=color;depth[at]=z;}
        }
    }

    void section(std::span<const Vertex> vertices,std::span<const uint32_t> indices,MeshRange range,const Layer& layer) {
        auto parts=indices.subspan(range.firstIndex,range.indexCount);
        for (size_t i=0;i<parts.size();i+=3)
            triangle(vertices[parts[i]],vertices[parts[i+1]],vertices[parts[i+2]],layer);
    }
};
} // namespace

void CosmicViewSource::thumbnail(uint64_t meshId,uint64_t materialId,uint32_t side,float yaw,float pitch,
                                  std::span<uint32_t> output,std::span<const uint8_t> base,
                                  std::span<const uint8_t> surface,uint32_t textureSide,float cutoff,
                                  cosmic::content::SurfaceProfile profile) const {
    if (!catalog) throw std::invalid_argument("No project catalog");
    std::ranges::fill(output,0u);
    const auto layer=textureSide ? Layer{base,surface,textureSide,cutoff,false,false,profile,profile.radiance(base)}
                                 : paint(*this,materialId);
    if (!meshId) {
        constexpr float pi=3.14159265f;
        for (uint32_t y=0;y<side;++y) for (uint32_t x=0;x<side;++x) {
            const auto p=(vec2(x,y)+.5f-float(side)*.5f)/(.442f*float(side));
            const auto z2=1.f-glm::dot(p,p);
            if (z2<=0) continue;
            const vec3 n(p.x,-p.y,std::sqrt(z2));
            const vec2 uv(.5f+(std::atan2(n.x,n.z)+yaw)/(2*pi),.5f+(std::asin(p.y)+pitch)/pi);
            output[size_t(y)*side+x]=light(layer,uv*2.f,n,{n.z,0,-n.x},1,(vec2(x,y)+.5f)/float(side));
        }
        return;
    }
    const auto* entry=library ? library->mesh(meshId) : nullptr;
    if (library && !entry) throw std::invalid_argument("Missing mesh");
    const auto slot=library ? 0u : resolve(gallery::meshSources,catalog->find(scene::AssetKind::Mesh,meshId));
    const auto bounds=entry ? entry->bounds : galleryModel().mesh(slot).bounds;
    const auto h=std::sin(yaw),c=std::cos(yaw),s=std::sin(pitch),v=std::cos(pitch);
    const glm::mat3 rotation({c,-s*h,v*h},{0,v,s},{-h,-s*c,v*c});
    const auto center=(bounds.lower+bounds.upper)*.5f;
    const auto extent=(bounds.upper-bounds.lower)*.5f;
    const auto radius=glm::abs(rotation[0])*extent.x+glm::abs(rotation[1])*extent.y+glm::abs(rotation[2])*extent.z;
    const float scale=.457f*float(side)/std::max(.000001f,std::max(radius.x,radius.y));
    Raster raster{int(side),output,std::vector<float>(output.size(),-std::numeric_limits<float>::max()),rotation,center,scale};
    if (entry) {
        const auto& geo=*entry->data;
        for (size_t i=0;i<entry->materials.size();++i) {
            const auto range=geo.sections.empty() ? MeshRange{0,uint32_t(geo.indices.size())} : geo.sections.at(i);
            raster.section(geo.vertices,geo.indices,range,materialId || textureSide ? layer : paint(*this,entry->materials[i]));
        }
    } else {
        const auto& model=galleryModel();
        const auto geometry=model.geometry();
        const auto& mesh=model.mesh(slot);
        for (uint32_t i=0;i<mesh.primitiveCount;++i)
            raster.section(geometry.vertices,geometry.indices,model.primitive(mesh.firstPrimitive+i).range,layer);
    }
}
