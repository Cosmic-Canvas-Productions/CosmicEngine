#include "Fabric.hpp"
#include "DecorationMaps.hpp"
#include <Renderer/Standard.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <stdexcept>

namespace sponza {
namespace {
using glm::vec2;
using glm::vec3;
using namespace cosmic::cache;
constexpr float tau = std::numbers::pi_v<float> * 2;

uint32_t embroider(DecorationScene& scene, bool canopy, float transmission) {
    const auto base = scene.paint.size();
    appendTextileMaps(scene.paint,scene.surface,canopy);
    const auto material = uint32_t(scene.materials.size());
    const float pass = transmission < 0 ? (canopy ? 0.19f : 0.11f) : transmission;
    scene.materials.push_back(cosmic::standard::textile(scene.firstLayer+uint32_t(base/colorBytes),{pass,0.5f}));
    return material;
}

// Both the rigid hardware and the panels are ordinary primitives. The folds
// and edge profile affect silhouettes, ray transport and the shadow map.
constexpr uint32_t flagX = 72, flagY = 60, shadeX = 88, shadeY = 100;

struct Builder {
    DecorationScene& scene;
    size_t firstVertex{}, firstIndex{};
    void begin() {
        firstVertex = scene.vertices.size();
        firstIndex = scene.indices.size();
    }

    cosmic::Bounds finish(uint32_t slot) {
        cosmic::Bounds bounds{vec3(1e30f),vec3(-1e30f)};
        for (size_t i = firstVertex; i < scene.vertices.size(); ++i) {
            bounds.lower = glm::min(bounds.lower,scene.vertices[i].position);
            bounds.upper = glm::max(bounds.upper,scene.vertices[i].position);
        }
        scene.primitives.push_back({{uint32_t(firstIndex),uint32_t(scene.indices.size()-firstIndex)},bounds,slot});
        return bounds;
    }

    uint32_t mesh(cosmic::Bounds a, cosmic::Bounds b) {
        const auto id = uint32_t(scene.meshes.size());
        scene.meshes.push_back({{glm::min(a.lower,b.lower),glm::max(a.upper,b.upper)},id,
                                uint32_t(scene.primitives.size()-2),2,1});
        return id;
    }

    void instance(const char* type, glm::mat4 world, uint32_t shape, uint32_t panel, uint32_t metal) {
        Instance node{world,shape,uint32_t(scene.bindings.size()),uint32_t(scene.nodes.size())};
        std::snprintf(node.name.data(),node.name.size(),"Cosmic_%s_%u",type,node.sourceId);
        scene.nodes.push_back(node);
        scene.bindings.insert(scene.bindings.end(),{panel,metal});
    }

    template<class SurfacePoint>
    void panel(uint32_t width, uint32_t height, SurfacePoint sample) {
        const auto first = uint32_t(scene.vertices.size());
        for (uint32_t y = 0; y <= height; ++y) {
            for (uint32_t x = 0; x <= width; ++x) {
                const vec2 uv(float(x)/float(width),float(y)/float(height));
                constexpr float step = 0.0002f;
                const vec3 du = sample(uv.x+step,uv.y)-sample(uv.x-step,uv.y);
                const vec3 dv = sample(uv.x,uv.y+step)-sample(uv.x,uv.y-step);
                scene.vertices.push_back({sample(uv.x,uv.y),glm::normalize(glm::cross(dv,du)),uv});
                if (y && x) {
                    const uint32_t a = first + (y-1)*(width+1) + x-1, b = a+width+1;
                    scene.indices.insert(scene.indices.end(),{a,b,b+1, a,b+1,a+1});
                }
            }
        }
    }

    // Lathed brass fasteners with planar end caps. Preserve hard edges at
    // shoulders and share normals around the shaft.
    void spindle(vec3 origin, vec3 axis, std::initializer_list<vec2> profile) {
        constexpr uint32_t sides = 16;
        const vec3 s = glm::normalize(glm::cross(axis,vec3(0,1,0)));
        const vec3 t = glm::cross(axis,s);
        auto radial = [&](uint32_t i) {
            const float a = tau*float(i%sides)/float(sides);
            return s * std::cos(a) + t * std::sin(a);
        };
        auto point = [&](vec2 p, vec3 ray) { return origin + axis*p.x + ray*p.y; };
        for (auto it = profile.begin()+1; it != profile.end(); ++it) {
            const vec2 line = glm::normalize(*it - *(it-1));
            const auto first = uint32_t(scene.vertices.size());
            for (uint32_t i = 0; i <= sides; ++i) {
                const vec3 ray = radial(i);
                const vec3 normal = line.x * ray - line.y * axis;
                for (auto p : {*(it-1),*it})
                    scene.vertices.push_back({point(p,ray),normal,{float(i)/float(sides)*0.20f,p.x}});
                if (i) {
                    const auto a = first+2*(i-1);
                    scene.indices.insert(scene.indices.end(),{a,a+2,a+3,a,a+3,a+1});
                }
            }
        }
        for (const int side : {-1,1}) {
            const vec2 p = side < 0 ? *profile.begin() : *(profile.end()-1);
            const auto start = uint32_t(scene.vertices.size());
            for (uint32_t i = 0; i < sides; ++i) {
                const float angle = tau*float(i)/float(sides);
                scene.vertices.push_back({point(p,radial(i)),float(side)*axis,vec2(0.5f)+
                                          p.y*vec2(std::cos(angle),std::sin(angle))});
                if (i >= 2) {
                    const auto a = start+i;
                    if (side < 0) scene.indices.insert(scene.indices.end(),{start,a,a-1});
                    else scene.indices.insert(scene.indices.end(),{start,a-1,a});
                }
            }
        }
    }

    void mounting(vec3 center, float extent, float direction) {
        spindle(center,{1,0,0},{{-extent,0.023f},{extent,0.023f}});
        for (float end : {-1.f,1.f}) {
            const auto tip = center + vec3(end*extent,0,0);
            spindle(tip,{end,0,0},{{-0.058f,0.024f},{-0.054f,0.034f},{-0.035f,0.034f},
                     {-0.03f,0.023f},{0.f,0.023f},{0.017f,0.048f},{0.042f,0.052f},
                     {0.064f,0.041f},{0.096f,0.012f},{0.106f,0.004f}});
            const auto bracket = center + vec3(end*0.215f,0,0);
            spindle(bracket,{0,0,direction},{{0.f,0.019f},{0.04f,0.031f},{0.07f,0.018f},
                    {0.21f,0.018f},{0.245f,0.055f},{0.27f,0.055f},{0.29f,0.025f},{0.60f,0.025f}});
        }
    }

    uint32_t banner(float phase) {
        begin();
        panel(flagX,flagY,[=](float u,float v) {
            const float d = u-0.5f;
            const float hem = 0.24f*(std::sqrt(d*d+0.001f)-0.5f)+0.026f*std::cos(u*6*tau);
            const float sag = (0.068f+0.045f*std::sin(phase))*std::sin(v*tau*0.52f);
            const float fold = u*4.65f+0.23f*std::sin(v*3.1f+u*5+phase)+0.073f*std::sin(7*v+phase);
            const float lift = 1.f-std::exp(-20*v);
            const float z = (0.039f*std::sin(tau*fold)+0.009f*std::sin(tau*fold*2+phase))*lift;
            return vec3(1.22f*d + v*v*0.085f*std::sin(phase+v*1.72f),
                        -(2.77f+hem*v*v)*v-0.024f*lift*std::sin(tau*fold*0.5f),
                        0.024f+sag+z+v*v*(0.14f+0.18f*d*std::sin(phase)));
        });
        const auto textile = finish(0);
        begin();
        mounting(vec3(0),0.72f,-1.f);
        for (int i = 0; i < 7; ++i)
            spindle({float(i-3)*0.188f,0,0},{1,0,0},{{-0.016f,0.032f},{0.016f,0.032f}});
        return mesh(textile,finish(1));
    }

    uint32_t shade() {
        begin();
        constexpr float span = 2.51f;
        panel(shadeX,shadeY,[](float u,float v) {
            const float w = v*2-1;
            const float hang = 1-w*w;
            const float catenary = 4.65f*(std::cosh(0.54f)-std::cosh(w*0.54f));
            const float fold = std::sin(tau*(u*6+v*0.44f+std::sin(v*4+u*3)*0.21f));
            return vec3((u-0.5f)*(2.24f-0.28f*hang)+0.033f*std::sin(v*tau)*hang,
                        -catenary+hang*(0.04f*fold+0.064f*std::sin(4.5f*u-1.f)) - 0.022f,
                        -span*w);
        });
        const auto textile = finish(0);
        begin();
        for (float side : {-1.f,1.f}) {
            const vec3 center(0,0,side*span);
            mounting(center,1.22f,side);
            for (int i = 0; i < 11; ++i)
                spindle(center+vec3(float(i-5)*0.211f,0,0),{1,0,0},{{-0.027f,0.031f},{0.027f,0.031f}});
        }
        return mesh(textile,finish(1));
    }
};
} // namespace

void addTextiles(DecorationScene& scene, Fabric setting, float transmission, std::vector<Panel>* animation) {
    if (setting == Fabric::Off) return;
    // Reuse the metalwork from the imported scene. Identify the most
    // conductive opaque texture without depending on FBX material indices.
    uint64_t best = 0;
    uint32_t metal = 0;
    for (uint32_t i = 0; i < scene.materials.size(); ++i) {
        if (scene.materials[i].parameters.y != float(Surface::opaque)) continue;
        uint64_t weight = 0;
        if (i < scene.firstLayer) weight = scene.metalWeights[i];
        else for (size_t j = 3; j < surfaceBytes; j += 4*23)
            weight += scene.surface[(i-scene.firstLayer)*surfaceBytes+j];
        if (weight > best) { metal = i; best = weight; }
    }
    Builder builder{scene};
    if (setting == Fabric::Banners || setting == Fabric::Both) {
        const uint32_t fabric = embroider(scene,false,transmission);
        const float centers[] = {-3.87f,0.14f,4.16f};
        for (int column = 0; column < 3; ++column) {
            const float phase = float(column)*2.1f;
            const auto shared = builder.banner(phase);
            for (float side : {-1.f,1.f}) {
                auto world = glm::translate(glm::mat4(1),{centers[column],5.94f,side*2.445f});
                if (side > 0) world = glm::rotate(world,tau*0.5f,vec3(0,1,0));
                // Static mirrors share a mesh. Wind requires independent
                // vertex streams because the two galleries face each other.
                const auto shape = animation && side > 0 ? builder.banner(phase) : shared;
                if (animation) animation->push_back({scene.meshes[shape].firstPrimitive,flagX+1,flagY+1,world,false});
                builder.instance("Banner",world,shape,fabric,metal);
            }
        }
    }
    if (setting == Fabric::Shade || setting == Fabric::Both) {
        const uint32_t canopy = embroider(scene,true,transmission);
        const auto world = glm::translate(glm::mat4(1),{2.16f,8.20f,0});
        const auto shape = builder.shade();
        if (animation) animation->push_back({scene.meshes[shape].firstPrimitive,shadeX+1,shadeY+1,world,true});
        builder.instance("Canopy",world,shape,canopy,metal);
    }
}
} // namespace sponza
