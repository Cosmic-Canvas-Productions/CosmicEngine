#include "LinearCapture.hpp"
#include "../Samples/Renderer/Sponza.hpp"
#include <Renderer/Visibility.hpp>
#include <algorithm>
#include <array>
#include <iostream>

namespace {
constexpr int w = 384, h = 216;

// Project every original leaf triangle in the nearest potted tree. The
// non-leaf parts also write depth so they can hide the back of the crown.
// Use this independent depth image to isolate foliage in all comparisons.
struct Pixel {
    float depth{};
    bool leaf{};
};
std::vector<Pixel> reference() {
    const Sponza scene{sponza::Fabric::Off,-1,true,{},1,0.55f,{sponza::Garden::Both}};
    const cosmic::View view{{-1.42f,0.72f,-2.31f},{0.15f,1.7f,-1.85f},glm::radians(51.f)};
    const auto camera = cosmic::visibility::camera(view,float(w)/h,true);
    const auto packets = scene.scene->draws();
    std::vector<Pixel> result(w*h);
    auto edge = [](glm::vec2 a, glm::vec2 b) { return a.x*b.y-a.y*b.x; };
    int trees = 0, pots = 0, selected = 0;
    for (const auto& [name,key] : scene.instances) {
        const bool tree = name.starts_with("Cosmic_Citrus_");
        const bool vine = name.starts_with("Cosmic_Ivy_");
        if (!(tree || vine)) continue;
        trees += tree;
        pots += vine;
        const auto& world = scene.scene->instance(key).world;
        const bool check = glm::distance(glm::vec3(world[3]),glm::vec3(0.15f,0.f,-1.85f)) < 0.01f;
        selected += check;
        const auto clip = camera*world;
        int surfaces = 0, leaves = 0;
        for (const auto& draw : packets) {
            if (draw.instanceSlot != key.slot) continue;
            const auto& material = scene.scene->materials()[draw.materialIndex];
            bool leaf = material.parameters.y == float(cosmic::cache::Surface::leaf);
            if (leaf != draw.thinSheet || draw.masked || material.alphaBlend || !material.castShadow)
                throw std::runtime_error("Garden mesh has incorrect lighting or visibility flags");
            surfaces++;
            leaves += leaf;
            const auto last = draw.mesh.firstIndex+draw.mesh.indexCount;
            for (auto k = draw.mesh.firstIndex; k < last; k += 3) {
                std::array<glm::vec2,3> pixel;
                glm::vec3 iz;
                std::array<glm::vec3,3> local;
                glm::vec3 n(0);
                glm::ivec2 tile;
                for (int j = 0; j < 3; ++j) {
                    const auto& vertex = scene.vertices.at(scene.indices.at(k+j));
                    local[j] = vertex.position;
                    n += vertex.normal;
                    const auto st = vertex.uv*4.f;
                    const auto cell = glm::ivec2(glm::floor(st));
                    if (!(std::abs(glm::length(vertex.normal)-1) < 0.0001f) ||
                        glm::any(glm::lessThan(cell,glm::ivec2(0))) || glm::any(glm::greaterThan(cell,glm::ivec2(3))) ||
                        (j && tile != cell) || glm::any(glm::greaterThan(glm::abs(glm::fract(st)-0.5f),glm::vec2(0.466f))))
                        throw std::runtime_error("Invalid garden shading basis or UV gutter");
                    tile = cell;
                    if (!check) continue;
                    const auto p = clip*glm::vec4(local[j],1);
                    if (!(p.w > 0)) throw std::runtime_error("Tree crosses the test camera");
                    iz[j] = 1.f/p.w;
                    pixel[j] = (glm::vec2(p)*iz[j]*0.5f+0.5f)*glm::vec2(w,h)-0.5f;
                }
                const auto normal = glm::cross(local[1]-local[0],local[2]-local[0]);
                if (!(glm::dot(normal,normal) >= 1e-22f && glm::dot(normal,n) >= -1e-10f))
                    throw std::runtime_error("Degenerate garden triangle or reversed normal");
                if (!check) continue;
                auto lo = glm::ivec2(glm::ceil(glm::min(pixel[0],glm::min(pixel[1],pixel[2]))));
                auto hi = glm::ivec2(glm::floor(glm::max(pixel[0],glm::max(pixel[1],pixel[2]))));
                auto a = pixel[1]-pixel[0], b = pixel[2]-pixel[0];
                const float area = edge(a,b);
                if (std::abs(area) < 1e-8f) continue;
                for (int y = std::max(0,lo.y); y <= std::min(h-1,hi.y); ++y) {
                    for (int x = std::max(0,lo.x); x <= std::min(w-1,hi.x); ++x) {
                        auto d = glm::vec2(x,y)-pixel[0];
                        float u = edge(d,b)/area, v = edge(a,d)/area;
                        if (u < 0 || v < 0 || u+v > 1) continue;
                        const float depth = 1.f/glm::dot(iz,glm::vec3(1-u-v,u,v));
                        auto& sample = result[y*w+x];
                        if (sample.depth == 0 || depth < sample.depth) sample = {depth,leaf};
                    }
                }
            }
        }
        if (surfaces != 2 || leaves != 1) throw std::runtime_error("Missing garden materials");
    }
    if (trees != 5 || pots != 10 || selected != 1) throw std::runtime_error("Incorrect garden instances");
    return result;
}
} // namespace

int checkGarden(const std::string& prefix) {
    const auto pixels = reference();
    auto read = [&](std::string suffix) { return LinearCapture(prefix+"-"+suffix+".exr",w,h); };
    const bool hardware = !prefix.ends_with("-software");
    const auto cards = read("cards");
    for (const std::string mode : {"raster","gbuffer","hw","sw"}) {
        if (!hardware && mode == "hw") continue;
        auto depths = read(mode);
        int tested = 0, wrong = 0, uncovered = 0;
        for (size_t i = 0; i < pixels.size(); ++i) {
            if (!pixels[i].leaf) continue;
            const float z = std::log2(1.f+pixels[i].depth)/std::log2(151.f);
            ++tested;
            wrong += std::abs(depths.rgb[i].r-z) > 0.0004f;
            uncovered += cards.rgb[i].g < 0.6f;
        }
        std::cout << mode << " foliage pixels " << tested << ", depth mismatches " << wrong
                  << ", missing surface texels " << uncovered << '\n';
        if (tested < 13000 || wrong > tested/240 || uncovered > tested/100)
            throw std::runtime_error("Folded leaf geometry, ray visibility or atlas coverage mismatch");
    }
    const auto soft = read("soft"), dense = read("dense");
    const auto gbuffer = read("gsoft"), forward = read("fsoft");
    const auto gi = read("gi"), paths = read("pt");
    double source = 0, thick = 0, other = 0, change = 0, gb = 0, fw = 0;
    double sum = 0, target = 0, error = 0;
    int count = 0, backlit = 0;
    auto luma = LinearCapture::luma;
    for (size_t i = 0; i < pixels.size(); ++i) {
        double a = luma(soft.rgb[i]), b = luma(dense.rgb[i]);
        if (!pixels[i].leaf) {
            other += std::abs(a-b);
            continue;
        }
        ++count;
        backlit += a-b > 0.002;
        source += a;
        thick += b;
        change += std::abs(a-b);
        gb += std::abs(a-luma(gbuffer.rgb[i]));
        fw += std::abs(a-luma(forward.rgb[i]));
        double y = luma(gi.rgb[i]), t = luma(paths.rgb[i]);
        target += t;
        sum += y;
        error += std::abs(std::log2((y+0.01)/(t+0.01)));
    }
    std::cout << "Backlit foliage " << backlit << " of " << count << ", direct " << source/count
              << ", thick " << thick/count << ", response " << change/count << ", outside " << other/count
              << ", G-buffer " << gb/source << ", forward " << fw/source << '\n';
    std::cout << "Leaf radiance " << sum/count << ", traced " << target/count << ", log error " << error/count << '\n';
    if (!(backlit > 3000 && source > 4*thick && other < change*0.05 && gb < 0.01*source && fw < 0.03*source &&
          target > 0 && std::abs(sum-target) < 0.13*target && error < 0.30*count))
        throw std::runtime_error("Inconsistent leaf transmission or indirect light");
    return 0;
}
