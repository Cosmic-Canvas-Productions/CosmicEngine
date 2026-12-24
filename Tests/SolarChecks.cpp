#include "LinearCapture.hpp"

#include <algorithm>
#include <iostream>

namespace {
constexpr double illuminance = 85000;
using Image = LinearCapture;

double flux(const Image& image, double diameter, double azimuth, double elevation) {
    // The projected ellipse has area pi*f^2*cos(r)*sin(r)^2 /
    // (cos(theta)^2 - sin(r)^2)^(3/2). Multiply by E/(pi*sin(r)^2)
    // and invert to recover normal illuminance from the entire sensor.
    const double r = glm::radians(diameter * 0.5);
    const double c = std::cos(glm::radians(azimuth))*std::cos(glm::radians(elevation));
    const double f = image.height*0.5/std::tan(glm::radians(30.0));
    double sum = 0;
    for (const auto& rgb : image.rgb) {
        if (glm::any(glm::lessThan(rgb,glm::vec3(0)))) throw std::runtime_error("Negative solar intensity");
        sum += Image::luma(rgb);
    }
    return sum * std::pow(c*c - std::sin(r)*std::sin(r),1.5) / (std::cos(r)*f*f*image.gain);
}

double difference(const Image& ref, const Image& test, double multiplier = 1) {
    double sum = 0, error = 0;
    for (size_t i = 0; i < ref.rgb.size(); ++i) {
        const auto expected = ref.rgb[i]*float(multiplier*test.gain/ref.gain);
        error += Image::luma(glm::abs(test.rgb[i]-expected));
        sum += Image::luma(expected);
    }
    return error/sum;
}
} // namespace

int checkSolar(const std::string& prefix) {
    auto load = [&](const char* name, unsigned w = 512, unsigned h = 256) {
        Image frame(prefix + "-" + name + ".exr",w,h);
        if (frame.samples || frame.componentSize != 4) throw std::runtime_error("Expected FP32 camera capture");
        return frame;
    };
    const auto center = load("center"), pin = load("pin",96,64), large = load("large",509,255);
    const auto raw = load("raw"), blur = load("blur"), lens = load("lens");
    const double measured[] = {flux(center,0.53,0,0),flux(pin,0.02,0,0),
                               flux(large,12,-26.5,9.5),flux(raw,0.53,23.5,7),
                               flux(load("scaled",509,255),0.53,23.5,7),
                               flux(load("tiny",97,65),0.02,0,0)};
    const auto glint = flux(load("glint-center",97,65),.02,0,0);
    const auto edge = flux(load("glint-edge",96,65),.02,0,0);
    const auto sharpened = difference(load("glint-control",97,65),load("glint-bloom",97,65));
    std::cout << "Sharpened subpixel lux at center " << glint << " and edge " << edge
              << ", change with bloom " << sharpened << '\n';
    const double bloom = flux(blur,0.53,0,0);
    const double exposure = difference(raw,load("exposure"));
    const double temporal = difference(raw,load("aa"));
    const double fog = difference(raw,load("fog"),std::exp(-0.25));
    const double forward = difference(raw,load("forward"));
    const double response = difference(blur,load("dim"));
    size_t lit = 0;
    double mixture = 0, peak = 0, energy = 0;
    for (const auto& p : pin.rgb) lit += Image::luma(p) > 1;
    for (size_t i = 0; i < center.rgb.size(); ++i) {
        const auto& p = center.rgb[i];
        const auto expected = glm::mix(p,blur.rgb[i],0.125f);
        mixture += Image::luma(glm::abs(lens.rgb[i]-expected));
        energy += Image::luma(p);
        peak = std::max(peak,Image::luma(p));
    }
    std::cout << "Recovered solar lux, center " << measured[0] << ", pin " << measured[1]
              << " (" << lit << " pixels), large " << measured[2] << ", oblique " << measured[3]
              << ", scaled " << measured[4] << ", tiny " << measured[5]
              << ", peak " << peak << ", bloom " << bloom << '\n'
              << "Relative solar image error, EV " << exposure << ", temporal " << temporal
              << ", fog " << fog << ", forward " << forward << ", lens " << mixture/energy
              << ", bloom EV " << response << '\n';
    for (double value : measured)
        if (!(std::abs(value/illuminance - 1) < 0.001)) return 1;
    return std::abs(glint/illuminance-1)<.001 && std::abs(edge/illuminance-1)<.001 &&
           sharpened<.0001 && lit == 4 && peak > 300000 && exposure < 1e-5 && temporal < 0.0005 &&
           fog < 0.0001 && forward < 0.0005 && response < 1e-5 &&
           mixture/energy < 1e-5 && std::abs(bloom/illuminance-1) < 0.035 ? 0 : 1;
}
