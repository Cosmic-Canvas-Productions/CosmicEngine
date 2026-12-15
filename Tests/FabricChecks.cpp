#include "LinearCapture.hpp"
#include "../Samples/Renderer/Sponza.hpp"
#include <Renderer/Visibility.hpp>
#include <algorithm>
#include <iostream>

namespace {
constexpr int w = 384, h = 216;
struct Sample {
    float z{}, alpha{};
};

// Independent CPU projection of just the overhead textile. Interpolate
// perspective-correct UVs at pixel centers, then sample the source pixels.
std::vector<Sample> panel(const Sponza& scene, bool above) {
    cosmic::View view{{1.94f,above ? 13.42f : 2.4f,-0.5f},{2.16f,7.5f,0},glm::radians(55.f)};
    const auto camera = cosmic::visibility::camera(view,float(w)/h,true);
    const auto record = std::find_if(scene.instances.begin(),scene.instances.end(),
        [](const auto& pair) { return pair.first.starts_with("Cosmic_Canopy_"); });
    if (record == scene.instances.end()) throw std::runtime_error("Missing canopy instance");
    const auto& world = scene.scene->instance(record->second).world;
    const auto clip = camera*world;
    std::vector<Sample> samples(w*h);
    auto edge = [](glm::vec2 a,glm::vec2 b) { return a.x*b.y-a.y*b.x; };
    for (const auto& draw : scene.scene->draws()) {
        if (!draw.masked || draw.instanceSlot != record->second.slot) continue;
        const auto layer = uint32_t(scene.scene->materials()[draw.materialIndex].parameters.x);
        auto opacity = [&](glm::vec2 uv) {
            using namespace cosmic::cache;
            const auto st = glm::fract(uv)*float(colorSize)-0.5f;
            const auto base = glm::ivec2(glm::floor(st));
            const auto f = glm::fract(st);
            auto alpha = [&](int dx,int dy) {
                const auto x = uint32_t(base.x+dx+int(colorSize)) % colorSize;
                const auto y = uint32_t(base.y+dy+int(colorSize)) % colorSize;
                return float(scene.color[layer*colorBytes+4*(y*colorSize+x)+3])/255.f;
            };
            return glm::mix(glm::mix(alpha(0,0),alpha(1,0),f.x),glm::mix(alpha(0,1),alpha(1,1),f.x),f.y);
        };
        for (auto k = draw.mesh.firstIndex; k < draw.mesh.firstIndex+draw.mesh.indexCount; k += 3) {
            glm::vec2 pos[3]{}, uv[3]{};
            glm::vec3 inv{};
            for (int j = 0; j < 3; ++j) {
                const auto& v = scene.vertices[scene.indices[k+j]];
                const auto p = clip*glm::vec4(v.position,1);
                inv[j] = 1.f/p.w;
                pos[j] = (glm::vec2(p)*inv[j]+1.f)*glm::vec2(w,h)*0.5f-0.5f;
                uv[j] = v.uv;
            }
            const auto lo = glm::ivec2(glm::ceil(glm::min(pos[0],glm::min(pos[1],pos[2]))));
            const auto hi = glm::ivec2(glm::floor(glm::max(pos[0],glm::max(pos[1],pos[2]))));
            const auto ab = pos[1]-pos[0], ac = pos[2]-pos[0];
            const float area = edge(ab,ac);
            if (std::abs(area) < 1e-8f) continue;
            for (int y = std::max(lo.y,0); y <= std::min(h-1,hi.y); ++y) {
                for (int x = std::max(lo.x,0); x <= std::min(w-1,hi.x); ++x) {
                    const auto delta = glm::vec2(x,y)-pos[0];
                    const float u = edge(delta,ac)/area, v = edge(ab,delta)/area;
                    if (u < 0 || v < 0 || u+v > 1) continue;
                    const auto b = glm::vec3(1-u-v,u,v)*inv;
                    const float depth = 1.f/(b.x+b.y+b.z);
                    const auto st = (uv[0]*b.x+uv[1]*b.y+uv[2]*b.z)*depth;
                    if (st.y < 0.045f || st.y > 0.955f) continue; // pole and sleeves
                    auto& sample = samples[y*w+x];
                    if (sample.z == 0 || depth < sample.z) sample = {depth,opacity(st)};
                }
            }
        }
    }
    return samples;
}
} // namespace

int checkFabric(const std::string& prefix) {
    const bool hardware = prefix == "lace";
    auto read = [](std::string suffix) { return LinearCapture("lace-"+suffix+".exr",w,h); };
    const Sponza scene{sponza::Fabric::Both};
    const auto lower = panel(scene,false), upper = panel(scene,true);
    const auto front = read("cards"), back = read("upper");
    for (const std::string path : {"raster","gbuffer","sw","hw","upper-depth"}) {
        if (!hardware && path == "hw") continue;
        const bool above = path == "upper-depth";
        const auto& samples = above ? upper : lower;
        const auto& coverage = above ? back : front;
        const auto image = read(path);
        int solid = 0, holes = 0, wrong = 0, missing = 0;
        for (size_t i = 0; i < samples.size(); ++i) {
            const auto [z,alpha] = samples[i];
            if (z <= 0 || std::abs(alpha-0.5f) < 0.04f) continue;
            const auto depth = std::log2(1.f+z)/std::log2(151.f);
            const bool hit = std::abs(image.rgb[i].r-depth) < 0.001f;
            wrong += hit != (alpha > 0.5f);
            if (alpha > 0.5f) {
                solid++;
                missing += coverage.rgb[i].g < 0.6f;
            } else holes++;
        }
        std::cout << path << " cloth " << solid << " holes " << holes << " disagreements " << wrong
                  << " uncovered texels " << missing << '\n';
        if (solid < 6000 || holes < 1200 || wrong > 35 || missing > solid/35)
            throw std::runtime_error("Projected opacity or surface capture differs from the canopy");
    }
    const auto map = read("map"), software = read("sw-sun");
    const auto rt = hardware ? read("hw-sun") : software;
    double parity = 0, shadow = 0;
    int light = 0, dark = 0;
    for (size_t i = 0; i < rt.rgb.size(); ++i) {
        const auto v = rt.rgb[i].r;
        light += v > 0.8f;
        dark += v < 0.2f;
        parity += std::abs(software.rgb[i].r-v);
        shadow += std::abs(map.rgb[i].r-v);
    }
    parity /= rt.rgb.size();
    shadow /= rt.rgb.size();
    std::cout << "Sun visibility software difference " << parity << ", shadow-map difference " << shadow
              << ", lit " << light << ", shadowed " << dark << '\n';
    if (light < 7000 || dark < 7000 || parity > 0.001 || shadow > 0.07)
        throw std::runtime_error("Canopy sunlight differs across visibility paths");
    return 0;
}
