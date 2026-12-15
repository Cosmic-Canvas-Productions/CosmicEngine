#include "GardenDetail.hpp"
#include <Renderer/Standard.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace sponza {
namespace garden {
namespace {
uint32_t bake(DecorationScene& scene, bool leaf, float thickness) {
    const auto layer = scene.firstLayer+uint32_t(scene.paint.size()/cosmic::cache::colorBytes);
    appendPlantMaps(scene.paint,scene.surface,leaf,thickness);
    auto material = uint32_t(scene.materials.size());
    scene.materials.push_back(leaf ? cosmic::standard::foliage(uint32_t(layer))
                                   : cosmic::standard::opaque(uint32_t(layer)));
    return material;
}
} // namespace

Palette materials(DecorationScene& scene, float thickness) {
    return {bake(scene,false,thickness),bake(scene,true,thickness)};
}

namespace {
using cosmic::SkinWeights;
// All sizes are in meters in the FBX's Y-up frame. Geometry grows from
// attachment points on the same curves used to tessellate the branches.
struct Shoot {
    vec3 base, tip, bow;
    vec3 at(float t) const { return glm::mix(base,tip,t)+bow*(4*t*(1-t)); }
    vec3 axis(float t) const { return unit(tip-base+bow*(4-8*t),up); }

    void grow(Part& solid, float root, float end, Finish paint, uint32_t sides = 6) const {
        std::array<vec4,5> stem;
        for (size_t j = 0; j < stem.size(); ++j) {
            float t = float(j)/4;
            stem[j] = {at(t),glm::mix(root,end,t)};
        }
        solid.branch(stem,sides,paint);
    }

    Flex flex(Plant& plant, SkinWeights parent, Growth kind, float root, float end, Finish paint,
              uint32_t sides = 6) const {
        const auto first = plant.solid.vertices.size();
        grow(plant.solid,root,end,paint,sides);
        // Long, narrow shoots are easier for a gust to turn.
        const float compliance = std::clamp(glm::length(tip-base)*0.024f/root,0.42f,1.6f);
        const auto span = plant.segment(kind,parent,base,at(0.5f),tip-base,compliance);
        plant.solid.attach(first,span,sides+1);
        return span;
    }
};

void pot(Plant& plant, Finish glaze, Finish trim) {
    auto& p = plant.solid;
    constexpr vec2 body[]{
        {0,0.008f},{0.198f,0.008f},{0.212f,0.000f},{0.238f,0.000f},{0.247f,0.010f},
        {0.247f,0.031f},{0.23f,0.045f},{0.218f,0.050f},{0.218f,0.069f},{0.244f,0.084f}
    };
    constexpr vec2 ribs[]{
        {0.244f,0.084f},{0.264f,0.105f},{0.29f,0.155f},{0.318f,0.226f},
        {0.341f,0.302f},{0.35f,0.37f},{0.35f,0.394f}
    };
    constexpr vec2 band[]{{0.35f,0.394f},{0.352f,0.4f},{0.35f,0.455f},{0.34f,0.510f},{0.336f,0.516f}};
    constexpr vec2 rim[]{
        {0.336f,0.516f},{0.316f,0.535f},{0.303f,0.556f},{0.3f,0.590f},{0.308f,0.598f},
        {0.343f,0.61f},{0.352f,0.62f},{0.352f,0.651f},{0.342f,0.666f},{0.330f,0.67f},
        {0.292f,0.67f},{0.28f,0.658f},{0.274f,0.624f},{0.267f,0.55f}
    };
    constexpr vec2 soil[]{{0.276f,0.608f},{0.22f,0.605f},{0.12f,0.621f},{0,0.623f}};
    p.ceramic(body,glaze);
    p.ceramic(ribs,glaze,0.0075f);
    p.ceramic(band,trim);
    p.ceramic(rim,glaze);
    p.ceramic(soil,Earth);
    // Opposed scroll handles join the shoulder and lower bowl.
    for (float sign : {-1.f,1.f}) {
        std::array<vec4,13> loop;
        for (int j = 0; j <= 12; ++j) {
            float t = float(j)/12;
            const float a = -pi/2+t*pi;
            const float x = 0.317f+0.12f*std::cos(a)-0.011f*std::sin(a);
            loop[j] = {sign*x,0.457f+0.118f*std::sin(a),0,0.018f+0.007f*std::abs(std::sin(a))};
        }
        p.branch(loop,10,glaze);
    }
    for (int i = 0; i < 38; ++i) {
        const float angle = plant.random.range(0,tau);
        const float r = plant.random.range(0.06f,0.262f);
        const auto center = horizontal(angle)*r+up*(0.623f-0.065f*r);
        const float s = plant.random.range(0.008f,0.021f);
        p.round(center,{s,s*0.58f,0.84f*s},i%5 ? Twig : Limestone,6);
    }
}

void calyx(Plant& p, vec3 point, float r) {
    for (int i = 0; i < 5; ++i) {
        auto outward = horizontal(float(i)*(tau/5));
        p.solid.blade(point,(outward*0.33f-up*0.08f)*r,up,r*0.18f,0,0,Olive);
    }
}

void fruit(Plant& p, SkinWeights parent, vec3 attach, float radius) {
    const auto first = p.solid.vertices.size();
    const vec3 stem = attach+vec3(p.random.range(-0.02f,0.02f),-0.046f,p.random.range(-0.02f,0.02f));
    const vec4 stalk[]{{attach,0.0028f},{stem,0.0022f}};
    p.solid.branch(stalk,5,Stem);
    p.solid.round(stem-up*radius,{radius,radius*1.03f,radius},p.random.chance(0.86f) ? Orange : Citron,16);
    calyx(p,stem+up*(0.035f*radius),radius);
    const auto id = p.joint(Growth::Fruit,parent,attach,stem-attach-up*radius,0.041f/radius);
    if (id) p.solid.attach(first,SkinWeights::rigid(id));
}

void flower(Plant& p, SkinWeights parent, vec3 point, vec3 facing, uint32_t color, float r) {
    auto first = p.solid.vertices.size(), leaf = p.foliage.vertices.size();
    auto a = unit(glm::cross(facing,up),vec3(1,0,0));
    auto b = glm::cross(facing,a);
    float rotation = p.random.range(0,tau);
    for (int i = 0; i < 3; ++i) {
        const float angle = rotation+float(i)*(tau/3);
        const auto ray = a*std::cos(angle)+b*std::sin(angle);
        const auto axis = unit(ray+0.65f*facing,facing)*r;
        p.foliage.blade(point,axis,facing,r*0.72f,-0.16f*r,p.random.range(-0.8f,0.8f),color);
        const vec3 center = point+r*(ray*0.08f+facing*0.19f);
        const vec4 pistil[]{{point,0.0014f},{center,0.0011f}};
        p.solid.branch(pistil,4,Stem);
        p.solid.round(center,vec3(r*0.066f),i==1 ? Pollen : Ivory,6);
    }
    const auto id = p.joint(Growth::Flower,parent,point,facing,r*24.f);
    if (id) {
        p.solid.attach(first,SkinWeights::rigid(id));
        p.foliage.attach(leaf,SkinWeights::rigid(id));
    }
}

void spray(Plant& p, SkinWeights parent, const Shoot& shoot, bool newGrowth) {
    auto& rng = p.random;
    const auto branch = shoot.flex(p,parent,Growth::Shoot,0.0043f,0.00095f,newGrowth ? Stem : Twig,5);
    float angle = rng.range(0,tau);
    const int count = 8+int(rng.next()%4);
    for (int i = 0; i < count; ++i) {
        const float t = (float(i)+1)/float(count);
        auto d = shoot.axis(t);
        const auto side = unit(glm::cross(d,up),vec3(1,0,0));
        auto radial = side*std::cos(angle)+glm::cross(d,side)*std::sin(angle);
        const float elevation = rng.range(-0.17f,0.30f);
        auto axis = unit(radial+0.63f*d+up*elevation,up);
        const float l = rng.range(0.096f,0.172f)*(newGrowth ? 0.84f : 1.f);
        const float w = l*rng.range(0.32f,0.55f);
        auto normal = unit(up+0.38f*radial+rng.drift(0.48f),up);
        const uint32_t tile = (newGrowth ? Young : Citrus0)+rng.next()%4;
        const float bend = l*rng.range(-0.36f,0.16f);
        p.blade(branch.at(t),shoot.at(t),l*axis,normal,w,bend,rng.range(-0.78f,0.78f),tile);
        angle += 2.39996323f;
    }
    if (!newGrowth && rng.chance(0.23f)) {
        const auto q = shoot.at(0.86f);
        fruit(p,branch.at(0.86f),q,rng.range(0.033f,0.054f));
        if (rng.chance(0.19f)) fruit(p,branch.at(0.42f),shoot.at(0.42f),rng.range(0.03f,0.042f));
    } else if (newGrowth && rng.chance(0.4f)) {
        flower(p,branch.at(1),shoot.tip,unit(shoot.axis(1)+up,up),White,rng.range(0.022f,0.038f));
    }
}

Plant citrus(uint32_t seed, Finish glaze, Finish trim, bool animate) {
    Plant p(seed,animate);
    auto& rng = p.random;
    pot(p,glaze,trim);
    const Shoot trunk{{0,0.58f,0},{-0.025f,1.43f,0.03f},{0.06f,0,-0.035f}};
    trunk.grow(p.solid,0.052f,0.019f,Bark,14);
    for (int i = 0; i < 6; ++i) {
        auto base = horizontal(float(i)*tau/6)*0.18f+0.604f*up;
        Shoot root{trunk.at(0.14f),base,vec3(0,-0.022f,0)};
        root.grow(p.solid,0.028f,0.003f,Bark);
    }

    // Successive axes follow the golden angle. Lower limbs carry heavier,
    // outward sprays, with upright shoots filling the upper crown.
    for (int i = 0; i < 8; ++i) {
        float h = float(i)/7;
        float angle = float(i)*2.39996323f+rng.range(-0.18f,0.18f);
        auto outward = horizontal(angle);
        auto origin = trunk.at(0.52f+h*0.48f);
        auto end = origin+outward*(0.385f-0.21f*h)+up*(0.186f+0.35f*h)+rng.drift(0.057f);
        const Shoot limb{origin,end,0.045f*(outward-up)};
        const auto stem = limb.flex(p,{},Growth::Limb,0.023f-0.007f*h,0.0083f,Bark,9);
        for (int j = 0; j < 4; ++j) {
            const float t = 0.34f+0.22f*float(j);
            auto a = limb.at(t);
            float azimuth = angle+((j&1) ? 1.f : -1.f)*rng.range(0.18f,1.22f);
            auto heading = horizontal(azimuth);
            auto b = a+heading*rng.range(0.13f,0.26f)+up*rng.range(0.02f,0.23f);
            const Shoot fork{a,b,rng.drift(0.031f)};
            const auto forkBend = fork.flex(p,stem.at(t),Growth::Fork,0.0092f,0.0032f,Twig,6);
            for (int k = 0; k < 4; ++k) {
                auto from = fork.at(0.25f*float(k+1));
                auto dir = horizontal(azimuth+float(k)*1.78f);
                const float dy = rng.range(-0.44f,0.84f)+0.29f*h;
                auto to = from+unit(dir*0.76f+0.55f*heading+up*dy,up)*rng.range(0.115f,0.266f);
                const Shoot tip{from,to,rng.drift(0.022f)};
                spray(p,forkBend.at(0.25f*float(k+1)),tip,rng.chance(0.15f+0.16f*h));
            }
        }
    }

    // A few leaves and a windfall on the paving, outside the foot.
    for (int i = 0; i < 18; ++i) {
        const vec3 a = horizontal(rng.range(0,tau))*rng.range(0.30f,0.84f)+0.004f*up;
        auto d = horizontal(rng.range(0,tau));
        p.solid.blade(a,d*rng.range(0.074f,0.145f),up,0.041f,0.003f,0,i%3 ? Olive : Ochre);
    }
    p.solid.round({0.36f,0.046f,-0.33f},{0.043f,0.046f,0.044f},Orange,16);
    return p;
}


void ivyNode(Plant& p, SkinWeights parent, vec3 point, vec3 heading, vec3 normal, float scale, uint32_t color, float bloom) {
    auto& rng = p.random;
    float size = scale*rng.range(0.10f,0.154f);
    const vec3 axis = unit(heading+rng.drift(0.38f),heading);
    const vec3 tip = point+size*(0.12f*axis+0.18f*normal);
    const vec4 petiole[]{{point,0.0016f},{tip,0.0012f}};
    auto first = p.solid.vertices.size();
    p.solid.branch(petiole,4,Stem);
    if (!p.joints.empty()) p.solid.attach(first,parent);
    p.blade(parent,tip,axis*size,unit(normal+rng.drift(0.36f),normal),size*rng.range(0.77f,1.10f),
                    size*rng.range(-0.15f,0.28f),rng.range(-0.69f,0.69f),Ivy0+rng.next()%4,true);
    if (!rng.chance(bloom)) return;
    const auto anchor = tip+normal*(0.55f*size);
    const vec4 stalk[]{{tip,0.002f},{anchor,0.0011f}};
    first = p.solid.vertices.size();
    p.solid.branch(stalk,4,Stem);
    const auto spray = p.joint(Growth::Shoot,parent,tip,normal,0.75f);
    const auto binding = SkinWeights::rigid(spray);
    if (spray) p.solid.attach(first,binding);
    for (int j = 0; j < 3; ++j) {
        auto outward = unit(normal+rng.drift(1.f),normal);
        auto end = anchor+outward*size*0.33f;
        const vec4 pedicel[]{{anchor,0.0015f},{end,0.0009f}};
        first = p.solid.vertices.size();
        p.solid.branch(pedicel,4,Stem);
        if (spray) p.solid.attach(first,binding);
        flower(p,binding,end,outward,rng.chance(0.14f) ? Rose : color,rng.range(0.034f,0.062f)*scale);
    }
}

Plant ivy(uint32_t seed, Finish glaze, uint32_t color, bool animate) {
    Plant p(seed,animate);
    auto& rng = p.random;
    constexpr vec2 bowl[]{
        {0,0.009f},{0.116f,0.009f},{0.124f,0},{0.148f,0},{0.153f,0.01f},
        {0.146f,0.04f},{0.162f,0.092f},{0.180f,0.182f},{0.178f,0.20f}
    };
    constexpr vec2 brim[]{
        {0.178f,0.20f},{0.193f,0.202f},{0.198f,0.214f},{0.198f,0.242f},
        {0.192f,0.255f},{0.164f,0.255f},{0.156f,0.245f},{0.156f,0.20f}
    };
    constexpr vec2 soil[]{{0.158f,0.225f},{0.112f,0.239f},{0,0.243f}};
    p.solid.ceramic(bowl,glaze);
    p.solid.ceramic(brim,Ivory);
    p.solid.ceramic(soil,Earth);
    // A fan of upright shoots around the crown, then pendant vines. The
    // negative Z side faces the courtyard. Keep the low points clear of stone.
    constexpr vec3 right{1,0,0}, front{0,0,-1};
    for (int j = 0; j < 17; ++j) {
        const vec3 dir = horizontal(2.39996323f*float(j));
        auto root = dir*0.051f+up*0.222f;
        auto end = dir*rng.range(0.148f,0.425f)+up*rng.range(0.31f,0.64f);
        const Shoot upper{root,end,up*0.056f+rng.drift(0.024f)};
        const auto stem = upper.flex(p,{},Growth::Shoot,0.0062f,0.0021f,Stem);
        for (int i = 0; i < 7; ++i) {
            float t = float(i+2)/8;
            auto facing = unit(up+dir*0.42f,up);
            auto heading = unit(dir+glm::cross(dir,up)*(i%2 ? 1.f : -1.f),dir);
            ivyNode(p,stem.at(t),upper.at(t),heading,facing,1,color,t>0.72f ? 0.51f : 0.06f);
        }
    }
    for (int j = -4; j <= 4; ++j) {
        float spread = float(j)*0.141f+rng.range(-0.042f,0.042f);
        auto root = vec3(spread*0.13f,0.212f,rng.range(-0.083f,0.052f));
        auto edge = vec3(spread,0.077f+rng.range(0,0.092f),rng.range(-0.65f,-0.535f));
        const Shoot arch{root,edge,up*rng.range(0.152f,0.26f)+rng.drift(0.036f)};
        const auto cascade = arch.flex(p,{},Growth::Arch,0.008f,0.005f,Twig,7);
        for (int i = 0; i < 15; ++i) {
            float t = float(i+1)/15;
            vec3 normal = unit(glm::mix(up,front,t*t),up);
            auto side = unit(glm::cross(arch.axis(t),normal),right);
            ivyNode(p,cascade.at(t),arch.at(t),side*(i%2 ? 1.f : -1.f)+arch.axis(t)*0.3f,
                    normal,1.04f,color,0.32f);
        }
        const float length = rng.range(0.55f,1.95f)-0.25f*std::abs(spread);
        const float phase = rng.range(0,tau);
        float drift = rng.range(-0.28f,0.28f);
        const int steps = int(length/0.042f)+1;
        std::vector<vec4> stem;
        // The drooping section inherits the arch at its lip. Spread the
        // remaining bend along the hanging curve, with the largest lag below.
        auto anchor = cascade.at(1);
        std::vector<SkinWeights> rings;
        const int interval = std::max(3,(steps+4)/5);
        for (int k = 0; k <= steps; ++k) {
            const float t = float(k)/float(steps);
            const float wave = phase+t*length*10;
            const auto v = edge-up*(length*t) + right*(drift*t+0.045f*(std::sin(wave)-std::sin(phase))) +
                           front*(0.05f*t+0.042f*(std::cos(wave)-std::cos(phase)));
            stem.emplace_back(v,glm::mix(0.005f,0.00135f,t));
            const float size = 1.06f-0.42f*t*t;
            auto side = (k%2 ? right : -right)+front*rng.range(-0.36f,0.78f);
            float blooms = (std::cos(0.56f*wave) > 0.3f) ? 0.35f : 0.04f;
            if (k%interval == 0 && k < steps) {
                const auto pivot = p.joint(Growth::Vine,anchor,v,-up,
                                           (1.3f-0.6f*t)*float(std::min(interval,steps-k))/float(steps));
                anchor = SkinWeights::rigid(pivot);
            }
            if (!p.joints.empty()) rings.push_back(anchor);
            ivyNode(p,anchor,v,unit(side-up*rng.range(0.25f,1.3f),side),front,size,color,blooms);
        }
        const auto start = p.solid.vertices.size();
        p.solid.branch(stem,6,Twig);
        if (!rings.empty()) {
            p.solid.weights.resize(start);
            for (const auto& ring : rings) p.solid.weights.insert(p.solid.weights.end(),7,ring);
        }
    }
    return p;
}
} // namespace
} // namespace garden

void plantGarden(DecorationScene& scene, GardenOptions options, PlantBindings* animation) {
    if (!(options.thickness >= 0.1f && options.thickness <= 8.f))
        throw std::invalid_argument("Leaf thickness must be in [0.1,8]");
    const auto selection = options.selection;
    if (selection == Garden::Off) return;
    using namespace garden;
    const auto palette = materials(scene,options.thickness);
    // Still compositions share six mesh assets. With wind enabled every
    // planting has its own vertex stream and its own world-space gust phase.
    std::vector<Plant> nursery;
    auto shape = [&](Plant plant) {
        if (!animation) return plant.append(scene);
        nursery.push_back(std::move(plant));
        return uint32_t(nursery.size()-1);
    };
    auto place = [&](const char* name, uint32_t mesh, vec3 at, float yaw, float scale) {
        auto world = glm::translate(glm::mat4(1),at);
        world = glm::scale(glm::rotate(world,yaw,up),vec3(scale));
        if (animation) {
            const auto& plant = nursery.at(mesh);
            mesh = plant.append(scene);
            plant.bind(*animation,scene.meshes.at(mesh),world);
        }
        cosmic::cache::Instance node{world,mesh,uint32_t(scene.bindings.size()),uint32_t(scene.nodes.size())};
        std::snprintf(node.name.data(),node.name.size(),"Cosmic_%s_%u",name,node.sourceId);
        scene.nodes.push_back(node);
        scene.bindings.insert(scene.bindings.end(),{palette.solid,palette.foliage});
    };
    if (selection == Garden::Citrus || selection == Garden::Both) {
        const auto azur = shape(citrus(28382,Turquoise,Faience,animation != nullptr));
        const auto clay = shape(citrus(71560,Clay,Ivory,animation != nullptr));
        const auto white = shape(citrus(91904,Limestone,Cobalt,animation != nullptr));
        place("Citrus",azur,{4.25f,0,1.84f},-0.4f,1.07f);
        place("Citrus",clay,{0.15f,0,-1.85f},-1.42f,0.97f);
        place("Citrus",white,{-4.12f,0,1.84f},0.81f,1.f);
        place("Citrus",azur,{-8.1f,0,-1.85f},1.95f,0.87f);
        place("Citrus",white,{8.2f,0,-1.95f},-2.37f,0.94f);
    }
    if (selection == Garden::Ivy || selection == Garden::Both) {
        const auto ruby = shape(ivy(23676,Clay,Cerise,animation != nullptr));
        const auto blush = shape(ivy(50531,Turquoise,Pink,animation != nullptr));
        const auto rose = shape(ivy(80144,Clay,Rose,animation != nullptr));
        auto balcony = [&](uint32_t shape, float x, float side, float scale) {
            place("Ivy",shape,{x,6.08f,side*3.08f},side > 0 ? 0.f : pi,scale);
        };
        balcony(blush,-6.99f,1,1.04f);
        balcony(ruby,-2.95f,1,0.95f);
        balcony(rose,-0.78f,1,1.05f);
        balcony(ruby,3.21f,1,1.07f);
        balcony(blush,5.09f,1,0.93f);
        balcony(ruby,7.01f,-1,0.98f);
        balcony(rose,2.88f,-1,0.92f);
        balcony(blush,0.97f,-1,1.08f);
        balcony(rose,-4.95f,-1,1.04f);
        balcony(ruby,-6.98f,-1,0.91f);
    }
}
} // namespace sponza
