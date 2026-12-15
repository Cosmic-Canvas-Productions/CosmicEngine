#include "LinearCapture.hpp"

#include <algorithm>
#include <array>
#include <iostream>

namespace {
constexpr int width = 385, height = 217, stride = 8, layers = 64;
constexpr int nx = (width + stride - 1)/stride, ny = (height + stride - 1)/stride;
using Grid = std::vector<glm::dvec4>;

int index(int x, int y, int z) {
    return (std::clamp(y,0,ny-1)*nx + std::clamp(x,0,nx-1))*layers + std::clamp(z,0,layers-1);
}

double gridZ(const glm::vec3& color) {
    double stops = std::log2(std::max(LinearCapture::luma(color),1e-12) / 0.18);
    return std::clamp((stops + 24.) / 0.75,0.,63.);
}

// Reference computed directly from the raw camera readback. Double-precision
// samples, continuous splat weights and explicit convolution taps exercise the
// integer workgroup reduction, FP16 volumes and hardware trilinear filtering.
Grid reference(const LinearCapture& scene) {
    Grid a(nx*ny*layers), b(a.size());
    std::array<glm::dvec2,nx*ny> broad{};
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        double f = gridZ(scene.rgb[y*width+x]);
        int base = int(f), cell = y/stride * nx + x/stride;
        double value = f*0.75 - 24;
        broad[cell] += glm::dvec2(value,1);
        for (int k = 0; k < 2; ++k) {
            double weight = k ? f-base : 1+base-f;
            auto& bin = a[index(x/stride,y/stride,base+k)];
            bin.x += weight * value;
            bin.y += weight;
        }
    }
    for (int i = 0; i < nx*ny; ++i) for (int z = 0; z < layers; ++z) {
        auto& m = b[i*layers+z];
        for (int j = std::max(-5,-z); j <= std::min(5,layers-1-z); ++j)
            m += a[i*layers+z+j] * std::exp2(-0.2*j*j);
        m.z = broad[i].x;
        m.w = broad[i].y;
    }
    for (int axis = 0; axis < 2; ++axis) {
        for (int y = 0; y < ny; ++y) for (int x = 0; x < nx; ++x) for (int z = 0; z < layers; ++z) {
            glm::dvec4 v{};
            for (int j = -6; j <= 6; ++j)
                v += b[index(axis ? x : x+j,axis ? y+j : y,z)] * std::exp(-j*j/8.0);
            a[index(x,y,z)] = v;
        }
        a.swap(b);
    }
    return b;
}

double slice(const Grid& grid, int x, int y, const glm::vec3& color) {
    glm::dvec3 p{(x+0.5)/stride-0.5,(y+0.5)/stride-0.5,gridZ(color)};
    const auto lo = glm::floor(p), f = p-lo;
    glm::dvec4 data{};
    for (int i = 0; i < 8; ++i) {
        auto w = glm::mix(1.-f,f,glm::bvec3(i&1,i&2,i&4));
        data += w.x*w.y*w.z * grid[index(int(lo.x)+(i&1),int(lo.y)+((i>>1)&1),int(lo.z)+(i>>2))];
    }
    const double mean = data.z/data.w;
    const double narrow = data.y > 0 ? data.x/data.y : mean;
    const double amount = glm::smoothstep(0.01,0.22,data.y/data.w);
    return glm::mix(mean,narrow,0.35 + amount*0.45);
}

double correct(double ev, double retained, double limit, double strength) {
    const double t = std::max(ev-0.5,0.);
    const double gain = strength * (1-retained) * t*t/(t+0.5);
    return gain * limit / std::hypot(limit,gain);
}

void compare(const char* name, const Grid& grid, const LinearCapture& scene, const LinearCapture& result,
             double strength, double shadows, double highlights) {
    const double global = result.gain/scene.gain;
    double sum{}, worst{}, chroma{}, count{}, lifted{}, dimmed{};
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        auto color = scene.rgb[y*width+x], after = result.rgb[y*width+x];
        const double before = LinearCapture::luma(color) * global;
        const double actual = LinearCapture::luma(after);
        if (before < 1e-4 || before > 50000) continue;
        const double base = slice(grid,x,y,color) + std::log2(global);
        const double expected = correct(-base,shadows,3,strength) - correct(base,highlights,4,strength);
        const double observed = std::log2(actual/before);
        const double error = std::abs(observed-expected);
        sum += error;
        worst = std::max(worst,error);
        chroma += glm::length(glm::dvec3(after)/actual - glm::dvec3(color)*(global/before));
        lifted += observed > 0.05;
        dimmed += observed < -0.05;
        count += 1;
    }
    std::cout << name << " average and max EV error " << sum/count << ' ' << worst
              << ", chroma " << chroma/count << ", lighter/darker " << lifted << '/' << dimmed << '\n';
    if (!(count > 50000 && sum/count < 0.0025 && worst < 0.08 && chroma/count < 0.0015 &&
          (shadows < 1 ? lifted > 50 : lifted == 0) && (highlights < 1 ? dimmed > 50 : dimmed == 0)))
        throw std::runtime_error("Local exposure deviated from the camera reference");
}
} // namespace

int checkLocalExposure(const std::string& prefix) {
    auto load = [&](const char* n) { return LinearCapture(prefix + "-" + n + ".exr",width,height); };
    const auto scene = load("source"), bypass = load("neutral"), raw = load("raw");
    const auto normal = load("auto"), adjusted = load("local");
    if (scene.rgb != bypass.rgb || scene.rgb != raw.rgb || raw.gain != scene.gain ||
        normal.gain != adjusted.gain || normal.gain == scene.gain)
        throw std::runtime_error("Local exposure affected raw capture, neutral optics or metering");
    const auto grid = reference(scene);
    compare("Automatic",grid,scene,adjusted,1,0.68,0.42);
    compare("Manual",grid,scene,load("manual"),0.72,0.4,0.24);
    compare("Highlights",grid,scene,load("highlights"),1,1,0.25);
    compare("Shadows",grid,scene,load("shadows"),1,0.35,1);
    return 0;
}
