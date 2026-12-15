#include "LinearCapture.hpp"
#include "../Samples/Renderer/Sponza.hpp"
#include <Renderer/Lighting.hpp>

#include <algorithm>
#include <iostream>

namespace {
constexpr int side = 256, width = 384, height = 216;

// Project a world-space point onto the solar tangent plane and interpolate
// the measured beam. This calculation uses no rendering-side transforms.
float projected(glm::vec3 p, const LinearCapture& map) {
    const auto sun = glm::normalize(cosmic::Daylight{}.direction);
    const auto across = glm::normalize(glm::cross(sun,glm::vec3(0,1,0)));
    const auto up = glm::cross(across,sun);
    const auto texel = glm::vec2(glm::dot(across,p),glm::dot(up,p)) * (side/512.f) + (side-1)*0.5f;
    const auto cell = glm::ivec2(glm::floor(texel));
    const auto t = glm::fract(texel);
    auto sample = [&](int x,int y) { return map.rgb.at((cell.y+y)*side+cell.x+x).r; };
    return glm::mix(glm::mix(sample(0,0),sample(1,0),t.x),glm::mix(sample(0,1),sample(1,1),t.x),t.y);
}

double relative(const LinearCapture& a, const LinearCapture& b) {
    double sum = 0, power = 0;
    for (size_t i = 0; i < a.rgb.size(); ++i) {
        sum += glm::length(a.rgb[i]-b.rgb[i]);
        power += glm::length(b.rgb[i]);
    }
    if (power < 1e-5) throw std::runtime_error("Missing sky radiance");
    return sum/power;
}

void checkHistory() {
    cosmic::Lighting light;
    auto& sky = light.daylight.atmosphere;
    sky.enabled = true;
    sky.clouds.moving = true;
    sky.clouds.coverage = 0.6f;
    cosmic::LightState prior;
    prior.assign(light);
    sky.clouds.offset = {0.5f,-1};
    if (prior.matches(light) || !prior.tracks(light)) throw std::runtime_error("Wind mixed path and real-time history");
    sky.clouds.offset = {0,3.01f};
    if (prior.tracks(light)) throw std::runtime_error("Weather jump reused history");
    sky.clouds.offset = {1,0};
    sky.clouds.moving = false;
    if (prior.tracks(light)) throw std::runtime_error("Frozen weather reused history");
    sky.clouds.moving = true;
    sky.aerosol += 0.5f;
    if (prior.tracks(light)) throw std::runtime_error("Wind masked an atmosphere edit");
}
} // namespace

int checkWeather(const std::string& prefix) {
    checkHistory();
    auto load = [&](std::string suffix, int w = width, int h = height) {
        return LinearCapture(prefix+"-"+suffix+".exr",w,h);
    };
    const auto beam = load("beam",side,side), half = load("half",side,side);
    double beer = 0, mean = 0;
    float low = 1, high = 0;
    for (size_t i = 0; i < beam.rgb.size(); ++i) {
        const float a = beam.rgb[i].r, b = half.rgb[i].r;
        if (a < 0 || b > 1 || a > b+0.001f) throw std::runtime_error("Nonphysical cloud transmission");
        beer += std::abs(a-b*b);
        mean += a;
        low = std::min(low,a);
        high = std::max(high,a);
    }
    beer /= beam.rgb.size();
    mean /= beam.rgb.size();
    const auto depth = load("depth"), clear = load("clear"), shade = load("shade");
    const auto view = FlyCamera::preset(1).view(0);
    const auto axis = glm::normalize(view.target-view.eye);
    const auto right = glm::normalize(glm::cross(axis,glm::vec3(0,1,0)));
    const auto up = glm::cross(right,axis);
    const float scale = std::tan(view.verticalFovRadians*0.5f)*2/height;
    double sum = 0;
    int count = 0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const size_t k = y*width+x;
            const auto v = clear.rgb[k].r;
            if (v < 0.2f) continue;
            const auto ray = axis + ((x+0.5f-width/2)*right-(y+0.5f-height/2)*up)*scale;
            const auto z = std::exp2(depth.rgb[k].r*std::log2(151.f))-1.f;
            const float expected = v*projected(view.eye+ray*z,beam);
            sum += std::abs(shade.rgb[k].r-expected);
            ++count;
        }
    }
    auto chart = [&](std::string suffix) { return load(suffix,768,384); };
    const auto exact = chart("fixed");
    const double still = relative(chart("zero"),chart("base"));
    const double movement = relative(chart("start"),exact);
    const double error = relative(chart("wind"),exact);
    const double cut = relative(chart("jump"),exact);
    std::cout << "Cloud beam mean " << mean << ", Beer error " << beer << ", projected "
              << count << " shadow samples MAE " << sum/std::max(count,1)
              << ", clear sky change " << still << ", 2s displacement " << movement
              << ", sky reprojection error " << error << ", wind cut error " << cut << '\n';
    if (high-low < 0.25f || beer > 0.0007 || count < 500 || sum > count*0.001)
        throw std::runtime_error("Cloud density and world-space solar shadow disagree");
    if (still > 1e-5 || movement < 0.004 || error > 0.012 || error > movement*0.48 || cut > 1e-5)
        throw std::runtime_error("Sky history is inconsistent with independent full integrations");
    return 0;
}
