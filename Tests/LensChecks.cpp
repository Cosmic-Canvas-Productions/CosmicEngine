#include "LinearCapture.hpp"

#include <iostream>
#include <numbers>

int checkLens(const std::string& prefix) {
    constexpr int width = 385, height = 217;
    auto load = [&](const char* name) { return LinearCapture(prefix + "-" + name + ".exr", width, height); };
    auto scene = load("source"), unprocessed = load("raw"), neutral = load("neutral");
    auto full = load("full"), part = load("part"), wide = load("wide"), stop = load("stop");
    auto cool = load("cool"), corners = load("corners");
    if (scene.rgb != unprocessed.rgb || scene.rgb != neutral.rgb)
        throw std::runtime_error("Neutral lens or raw scene readback modified the source");
    if (stop.gain != 2 * full.gain)
        throw std::runtime_error("Optical exposure metadata mismatch");

    double original{}, glare{}, broad{}, mixError{}, stopError{}, vignetteError{};
    double originalPower{}, glarePower{}, broadPower{}, blue{}, red{};
    constexpr double rad = 35.0 * std::numbers::pi / 180;
    const auto luma = LinearCapture::luma;
    for (size_t i = 0; i < scene.rgb.size(); ++i) {
        const auto color = scene.rgb[i];
        original += luma(color);
        glare += luma(full.rgb[i]);
        broad += luma(wide.rgb[i]);
        originalPower += std::pow(luma(color), 2);
        glarePower += std::pow(luma(full.rgb[i]), 2);
        broadPower += std::pow(luma(wide.rgb[i]), 2);
        mixError += luma(glm::abs(part.rgb[i] - glm::mix(color, full.rgb[i], 0.125f)));
        stopError += luma(glm::abs(full.rgb[i]*2.f - stop.rgb[i]));
        const double x = (2 * double(i % width) + 1 - width) / height;
        const double y = (2 * double(i / width) + 1 - height) / height;
        const double cos2 = 1 / (1 + std::pow(std::tan(rad), 2) * (x*x + y*y));
        vignetteError += luma(glm::abs(corners.rgb[i] - color * float(0.2 + 0.8*cos2*cos2)));
        blue += cool.rgb[i].b;
        red += cool.rgb[i].r;
    }
    std::cout << "Lens relative flux " << glare/original << " and " << broad/original
              << ", linear mix error " << mixError/original << ", +1 stop error " << stopError/original
              << ", cos^4 error " << vignetteError/original << '\n';
    if (!(original > 100 && std::abs(glare / original - 1) < 0.009 && std::abs(broad / original - 1) < 0.02 &&
          glarePower < 0.9*originalPower && broadPower < 0.9*glarePower && mixError < 0.001 * original &&
          stopError < 0.001*original && vignetteError < 0.001*original && blue > 2*red && red > 0))
        throw std::runtime_error("Glare energy, angular extent, exposure, white balance or falloff incorrect");
    return 0;
}
