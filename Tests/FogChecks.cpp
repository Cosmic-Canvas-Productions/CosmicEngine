#include "LinearCapture.hpp"

#include <algorithm>
#include <iostream>
#include <numbers>

namespace {
constexpr int width = 384, height = 216;
constexpr size_t pixels = width * height;

void checkPhase(const std::string& stem, double energyLimit, double absoluteLimit) {
    // Fog inspection encodes each channel as radiance/(0.18+radiance).
    // Compare the clear upper center, away from architectural edges.
    const LinearCapture descend(stem + "-moving.exr", width, height);
    const LinearCapture held(stem + "-held.exr", width, height);
    double moving = 0, steady = 0, error = 0;
    for (int y = height / 8; y < 3 * height / 8; ++y) {
        for (int x = 3 * width / 8; x < 5 * width / 8; ++x) {
            const auto light = [&](const LinearCapture& frame) {
                const double a = frame.rgb[y * width + x].g;
                return 0.18 * a / std::max(1.0 - a, 0.0001);
            };
            const double a = light(descend), b = light(held);
            moving += a;
            steady += b;
            error += std::abs(a - b);
        }
    }
    if (!(steady > 0)) throw std::runtime_error("Scattering control scene was dark");
    std::cout << "Fog " << stem << " moving vs settled phase " << moving / steady
              << ", relative error " << error / steady << '\n';
    if (!(std::abs(moving - steady) < energyLimit * steady && error < absoluteLimit * steady))
        throw std::runtime_error("Scattering retained a previous viewing angle");
}

int checkAbsorption(const std::string& prefix) {
    auto load = [&](const char* name) { return LinearCapture(prefix + "-" + name + ".exr", width, height); };
    const auto depth = load("depth"), uniform = load("uniform"), heightFog = load("height"), empty = load("empty");
    const auto black = load("black"), cut = load("cut"), reset = load("reset");
    double total = 0, peak = 0, largest = 0;
    size_t clipped = 0;
    const double fov = std::tan(35 * std::numbers::pi / 180);
    for (size_t i = 0; i < pixels; ++i) {
        const double x = (2 * double(i % width) + 1 - width) / height * fov;
        const double y = (height - 2 * double(i / width) - 1) / height * fov;
        const double norm = std::sqrt(1 + x*x + y*y);
        const double z = depth.rgb[i].r == 0 ? 150 : std::pow(151., depth.rgb[i].r) - 1;
        const double end = z * norm;
        const double homogeneous = std::exp(-0.02 * std::min(end, 36.0));
        const double mid = 5.2 / norm;
        const double delta = std::sqrt(std::max(0., 9 - 5.2*5.2 + mid*mid));
        const double start = mid - delta;
        const double length = std::clamp(end - start, 0., 2 * delta);
        double tau = 0;
        // Numerical quadrature, independent of the shader's antiderivative.
        constexpr int subdivisions = 128;
        for (int j = 0; j < subdivisions; ++j) {
            double t = start + length * (j + 0.5) / subdivisions;
            double altitude = 1.65 + y * t / norm;
            tau += std::exp(-0.61 * std::max(0., altitude - 1.2));
        }
        const double transmission = std::exp(-0.18 * length * tau / subdivisions);
        if (transmission < 0.85) ++clipped;
        const double error = std::max(std::abs(uniform.rgb[i].r - homogeneous),
                                      std::abs(heightFog.rgb[i].r - transmission));
        total += error;
        peak = std::max(peak, error);
        if (empty.rgb[i] != glm::vec3(1) || black.rgb[i] != glm::vec3(0))
            throw std::runtime_error("Light or extinction outside the active medium");
        auto difference = glm::abs(cut.rgb[i] - reset.rgb[i]);
        largest = std::max(largest, double(std::max({difference.r, difference.g, difference.b})));
    }
    std::cout << "Fog transmission vs quadrature, MAE " << total / pixels << ", peak " << peak
              << ", inside " << clipped << ", camera cut maximum delta " << largest << '\n';
    if (clipped < pixels / 6 || total / pixels > 0.0007 || peak > 0.006 || largest > 0.001)
        throw std::runtime_error("Incorrect extinction integral or stale volume on camera cut");

    checkPhase(prefix + "-sun", 0.04, 0.06);
    checkPhase(prefix + "-sky", 0.06, 0.09);
    return 0;
}

struct Region {
    size_t count = 0;
    double measured{}, expected{}, error{};
    void add(double fog, double ref) {
        ++count;
        measured += fog;
        expected += ref;
        error += std::abs(fog-ref);
    }
    void report(const char* name) const {
        std::cout << "Fog " << name << " delta " << measured/count << ", path " << expected/count
                  << ", MAE " << error/count << '\n';
    }
};

int checkReference(const std::string& prefix) {
    auto load = [&](const char* name) { return LinearCapture(prefix + "-" + name + ".exr", width, height); };
    auto lit = load("lit"), clear = load("clear"), path = load("path"), pathClear = load("pathClear");
    if (lit.gain != clear.gain || lit.gain != path.gain || path.gain != pathClear.gain ||
        path.samples != 384 || pathClear.samples != 384)
        throw std::runtime_error("Invalid volumetric reference capture");
    // One sampled sky direction per cell adds variance to this comparison.
    checkPhase(prefix + "-tracedSky", 0.06, 0.15);
    auto full = load("fullFog"), adaptive = load("interleavedFog");
    double total = 0, delta = 0, absolute = 0;
    for (size_t i = 0; i < pixels; ++i) {
        const double reference = LinearCapture::luma(full.rgb[i]);
        const double change = LinearCapture::luma(adaptive.rgb[i]) - reference;
        total += reference;
        delta += change;
        absolute += std::abs(change);
    }
    std::cout << "Moving fog relative L1 " << absolute/total << ", energy " << 1+delta/total << '\n';
    if (!(total > 0 && absolute < 0.025*total && std::abs(delta) < 0.012*total))
        throw std::runtime_error("Interleaved scattering diverged from full updates");

    Region all{}, arch{}, arcade{}, shadow{};
    const auto luma = LinearCapture::luma;
    for (size_t i = 0; i < pixels; ++i) {
        const double air = luma(lit.rgb[i]) - luma(clear.rgb[i]);
        const double reference = luma(path.rgb[i]) - luma(pathClear.rgb[i]);
        const auto x = i % width, y = i / width;
        all.add(air, reference);
        if (x >= 160 && x < 224 && y >= 104 && y < 160) arch.add(air, reference);
        if (x >= 32 && x < 72 && y >= 96 && y < 148) arcade.add(air, reference);
        if (luma(pathClear.rgb[i]) < 0.06) shadow.add(air, reference);
    }
    all.report("full");
    arch.report("lit arch");
    arcade.report("side arcade");
    shadow.report("shadow");
    if (shadow.count < pixels/4 || shadow.expected < shadow.count * 0.015 ||
        arch.expected < arch.count * 0.08 || all.error > 0.029 * pixels ||
        all.measured < 0.76 * all.expected || all.measured > 1.22 * all.expected ||
        arch.measured < 0.78 * arch.expected || arch.measured > 1.25 * arch.expected ||
        shadow.measured < 0.77 * shadow.expected || shadow.measured > 1.25 * shadow.expected ||
        arcade.measured < 0.55 * arcade.expected || arcade.measured > 1.6 * arcade.expected)
        throw std::runtime_error("Volumetric illumination diverged from the independent path trace");
    return 0;
}
} // namespace

int checkFog(const std::string& prefix) {
    return prefix.ends_with("-reference") ? checkReference(prefix.substr(0, prefix.size()-10)) : checkAbsorption(prefix);
}
