#include "Panorama.hpp"
#include "SurfaceResponse.hpp"
#include <glm/gtc/packing.hpp>
#include <glm/gtc/constants.hpp>
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_ONLY_HDR
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <thread>

namespace {
using cosmic::Environment;
using glm::vec2;
using glm::vec3;
using glm::vec4;
constexpr float pi = glm::pi<float>();
constexpr vec3 luma{0.2126f, 0.7152f, 0.0722f};

template<class F> void parallelRows(unsigned count, F process) {
    std::atomic_uint next{};
    std::vector<std::jthread> workers;
    for (unsigned i = 0; i < std::clamp(std::thread::hardware_concurrency(), 1u, 8u); ++i) {
        workers.emplace_back([&] {
            for (;;) {
                const auto row = next.fetch_add(1);
                if (row >= count) break;
                process(row);
            }
        });
    }
}

struct Level {
    int w, h;
    std::vector<vec3> pixels;
    Level(int width, int height) : w(width), h(height), pixels(size_t(w) * h) {}
    vec3 at(int x, int y) const { return pixels[size_t(std::clamp(y, 0, h-1)) * w + (x+w)%w]; }
    vec3 sample(vec2 uv) const {
        const vec2 p = uv * vec2(w,h) - 0.5f;
        const int x = int(std::floor(p.x)), y = int(std::floor(p.y));
        const auto f = glm::fract(p);
        return glm::mix(glm::mix(at(x,y), at(x+1,y), f.x), glm::mix(at(x,y+1), at(x+1,y+1), f.x), f.y);
    }
};

struct Sky {
    std::vector<Level> levels;
    Sky(const std::filesystem::path& path, Environment& env,float peakLimit) {
        int w{}, h{}, channels{};
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        const auto size = file.tellg();
        if (size <= 0 || size > 512 * 1024 * 1024) throw std::runtime_error("Invalid HDR file size");
        std::vector<stbi_uc> bytes(static_cast<size_t>(size));
        file.seekg(0);
        if (!file.read(reinterpret_cast<char*>(bytes.data()), size)) throw std::runtime_error("Cannot read HDR");
        if (!stbi_is_hdr_from_memory(bytes.data(),int(bytes.size())) ||
            !stbi_info_from_memory(bytes.data(),int(bytes.size()),&w,&h,&channels) ||
            h<2 || h>8192 || w!=2*h)
            throw std::runtime_error("Expected a 2:1 Radiance panorama");
        std::unique_ptr<float, decltype(&stbi_image_free)> src(
            stbi_loadf_from_memory(bytes.data(), int(bytes.size()), &w, &h, &channels, 3), stbi_image_free);
        if (!src || w != 2 * h || h < 2 || h > 8192) throw std::runtime_error("Expected a 2:1 Radiance panorama");
        auto& base = levels.emplace_back(w, h);
        double total = 0;
        for (int y = 0; y < h; ++y) {
            const float weight = std::sin(pi * (y + 0.5f) / h);
            for (int x = 0; x < w; ++x) {
                size_t i = size_t(y) * w + x;
                vec3 rgb{src.get()[3*i], src.get()[3*i+1], src.get()[3*i+2]};
                const float value = glm::dot(rgb, luma);
                if (!std::isfinite(value) || value < 0) throw std::runtime_error("Invalid HDR radiance");
                base.pixels[i] = rgb;
                total += value * weight;
            }
        }
        if (!(total > 0)) throw std::runtime_error("Empty environment");
        // Limit small solar hotspots in the dome. The directional sun is evaluated separately.
        const auto limit = float(peakLimit * total * pi / (2.0 * w * h));
        double illuminance = 0;
        std::array<glm::dvec3, 9> sh{};
        std::vector<vec2> longitude(w);
        for (int x = 0; x < w; ++x) {
            float phi = 2 * pi * ((x + 0.5f) / w - 0.5f);
            longitude[x] = {std::cos(phi), std::sin(phi)};
        }
        for (int y = 0; y < h; ++y) {
            const float theta = pi * (y + 0.5f) / h;
            const float s = std::sin(theta), c = std::cos(theta);
            const double area = 2.0 * pi * pi * s / (w*h);
            for (int x = 0; x < w; ++x) {
                auto& rgb = base.pixels[size_t(y) * w + x];
                if (limit>0) rgb *= limit / std::max(limit, glm::dot(rgb, luma));
                illuminance += area * std::max(0.f, c) * glm::dot(rgb, luma);
                vec3 d{s * longitude[x].x, c, s * longitude[x].y};
                // Real SH basis products including the cosine convolution and 1/pi.
                const float basis[] = {1, 2*d.x, 2*d.y, 2*d.z,
                    3.75f*d.x*d.y, 3.75f*d.y*d.z, 3.75f*d.x*d.z, 0.9375f*(d.x*d.x-d.y*d.y),
                    0.3125f*(3*d.z*d.z-1)};
                for (int j = 0; j < 9; ++j) sh[j] += glm::dvec3(rgb) * (basis[j] * area);
            }
        }
        if (illuminance <= 1e-10) throw std::runtime_error("Missing upper hemisphere");
        for (auto& rgb : base.pixels) {
            rgb /= float(illuminance);
            if (!glm::all(glm::lessThanEqual(rgb,vec3(65504))))
                throw std::runtime_error("Panorama exceeds half-float radiance after normalization");
        }
        for (int j = 0; j < 9; ++j)
            env.header.diffuse[j] = vec4(vec3(sh[j] / (4.0 * pi * illuminance)), 0);
        while (h > 1) {
            w /= 2;
            h /= 2;
            const auto& prev = levels.back();
            Level level(w, h);
            for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x)
                level.pixels[size_t(y)*w+x] = prev.sample({(x+0.5f)/w, (y+0.5f)/h});
            levels.push_back(std::move(level));
        }
    }

    vec3 sample(vec3 d, float area) const {
        float theta = std::acos(std::clamp(d.y, -1.f, 1.f));
        vec2 uv{std::atan2(d.z, d.x) / (2*pi) + 0.5f, theta/pi};
        const auto& base = levels.front();
        float texel = (2*pi*pi / (base.w*base.h)) * std::max(std::sin(theta), 0.001f);
        float lod = std::clamp(0.5f * std::log2(area / texel), 0.f, float(levels.size()-1));
        size_t first = size_t(lod);
        return glm::mix(levels[first].sample(uv), levels[std::min(first+1, levels.size()-1)].sample(uv), glm::fract(lod));
    }
};

vec3 faceDirection(unsigned face, float s, float t) {
    const vec3 directions[] = {{1,-t,-s}, {-1,-t,s}, {s,1,t}, {s,-1,-t}, {s,-t,1}, {-s,-t,-1}};
    return glm::normalize(directions[face]);
}

// Importance sample GGX half vectors with a deterministic Hammersley sequence.
vec3 halfVector(unsigned i, float alpha, unsigned count) {
    float u = glm::bitfieldReverse(i) * 2.3283064365386963e-10f;
    float phi = 2*pi * (i+0.5f) / count;
    float c = std::sqrt((1-u) / (1 + (alpha*alpha-1)*u));
    float s = std::sqrt(std::max(0.f, 1-c*c));
    return {s*std::cos(phi), s*std::sin(phi), c};
}

void bakeCube(Environment& env, const Sky& sky) {
    env.radiance.reserve(Environment::cubeWords);
    for (unsigned level = 0; level < Environment::levels; ++level) {
        const unsigned side = Environment::side >> level;
        const float rough = float(level) / (Environment::levels-1);
        const float alpha = rough*rough;
        const auto base = env.radiance.size();
        env.radiance.resize(base + 12*side*side);
        const unsigned count = level == 0 ? 1 : (level < 3 ? 128 : 512);
        std::vector<vec4> taps;
        float weight = 0;
        for (unsigned i = 0; i < count; ++i) {
            const vec3 h = halfVector(i, alpha, count);
            const vec3 d = 2*h.z*h - vec3(0,0,1);
            if (d.z <= 0) continue;
            const float term = h.z*h.z*(alpha*alpha-1)+1;
            const float area = level ? 4*pi*term*term / (alpha*alpha*count) : 4*pi / (6*side*side);
            taps.emplace_back(d, area);
            weight += d.z;
        }
        parallelRows(6*side, [&](unsigned row) {
            for (unsigned x = 0; x < side; ++x) {
                vec3 n = faceDirection(row / side, 2*(x+0.5f)/side-1, 2*(row%side+0.5f)/side-1);
                vec3 t = glm::normalize(glm::cross(std::abs(n.y) < 0.999f ? vec3(0,1,0) : vec3(1,0,0), n));
                vec3 b = glm::cross(n,t);
                vec3 sum(0);
                for (const auto& tap : taps)
                    sum += sky.sample(t*tap.x + b*tap.y + n*tap.z, tap.w) * tap.z;
                sum /= weight;
                size_t i = base + 2*(row*side+x);
                env.radiance[i] = glm::packHalf2x16({sum.r, sum.g});
                env.radiance[i+1] = glm::packHalf2x16({sum.b, 1});
            }
        });
    }
}

} // namespace

namespace cosmic {
Environment bakePanorama(const std::filesystem::path& input,float peakLimit) {
    if (!(peakLimit>=0 && std::isfinite(peakLimit))) throw std::invalid_argument("Invalid luminance limit");
    Environment result;
    Sky sky(input,result,peakLimit);
    bakeCube(result,sky);
    static_assert(std::size(generated::response)==Environment::brdfWords);
    result.brdf.assign(std::begin(generated::response),std::end(generated::response));
    return result;
}

void writePanorama(const Environment& source,const std::filesystem::path& destination,bool replace) {
    source.validate();
    std::ofstream out(destination,std::ios::binary | (replace ? std::ios::trunc : std::ios::noreplace));
    out.exceptions(std::ios::badbit | std::ios::failbit);
    const auto headerBytes=source.header.authored() ? sizeof(source.header) : Environment::legacyBytes;
    out.write(reinterpret_cast<const char*>(&source.header),std::streamsize(headerBytes));
    out.write(reinterpret_cast<const char*>(source.radiance.data()),std::streamsize(source.radiance.size()*4));
    out.write(reinterpret_cast<const char*>(source.brdf.data()),std::streamsize(source.brdf.size()*4));
    out.close();
}
} // namespace cosmic
