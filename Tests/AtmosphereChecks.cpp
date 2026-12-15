#include "LinearCapture.hpp"
#include <Renderer/Lighting.hpp>

#include <algorithm>
#include <array>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {
using glm::dvec3;
constexpr int width = 384, height = 192;
constexpr double pi = std::numbers::pi;
constexpr dvec3 Y(0.2126,0.7152,0.0722);
dvec3 direction(int x, int y) {
    const double mu = 1-2*(y+0.5)/height, phi = 2*pi*(x+0.5)/width;
    const auto r = std::sqrt(1-mu*mu);
    return {r*std::cos(phi),mu,r*std::sin(phi)};
}

double edge(dvec3 p, dvec3 d) {
    const double b = glm::dot(p,d);
    return std::sqrt(b*b + 6460.0*6460.0 - glm::dot(p,p))-b;
}

dvec3 extinction(double h) {
    return dvec3(cosmic::rayleighPerKm)*std::exp(-h/8) +
           dvec3(cosmic::ozonePerKm)*std::max(0.0,1.0-std::abs(h-25)/15) + 0.00444*std::exp(-h/1.2);
}

dvec3 transmission(dvec3 p,dvec3 sun) {
    // Direct double-precision integration without a transmittance LUT.
    constexpr int steps = 192;
    const auto dt = edge(p,sun)/steps;
    dvec3 depth(0);
    for (int i = 0; i < steps; ++i)
        depth += extinction(glm::length(p+sun*((i+0.5)*dt))-6360);
    return glm::exp(-depth*dt);
}

dvec3 directSky(dvec3 direction) {
    const dvec3 eye(0,6360.002,0), sun(std::cos(glm::radians(34.0)),std::sin(glm::radians(34.0)),0);
    const double c = glm::dot(sun,direction);
    const double ray = 3/(16*pi)*(1+c*c);
    const double mie = 3/(8*pi)*(1-0.64)*(1+c*c)/(2+0.64)/std::pow(1.64-1.6*c,1.5);
    constexpr int steps = 640;
    const double ds = edge(eye,direction)/steps;
    dvec3 tau(0), light(0);
    for (int j = 0; j < steps; ++j) {
        const dvec3 p = eye+direction*((j+0.5)*ds);
        const double h = glm::length(p)-6360;
        const dvec3 next = extinction(h)*ds;
        const dvec3 scatter = dvec3(cosmic::rayleighPerKm)*(std::exp(-h/8)*ray) +
                              0.00444*0.9*std::exp(-h/1.2)*mie;
        light += glm::exp(-tau-next*0.5)*transmission(p,sun)*scatter*ds;
        tau += next;
    }
    return light*dvec3(cosmic::blackbody(5778.f))*10.0;
}
double irradiance(const LinearCapture& chart) {
    double sum = 0;
    for (int row = 0; row < height/2; ++row) {
        const double cosine = direction(0,row).y;
        for (int x = 0; x < width; ++x)
            sum += LinearCapture::luma(chart.rgb[row*width+x])*cosine;
    }
    return sum*(4*pi*10000.0/(width*height));
}
} // namespace

int checkAtmosphere(const std::string& prefix) {
    const auto image = [&](const char* name) { return LinearCapture(prefix+"-"+name+".exr",width,height); };
    const auto first = image("solo"), many = image("many"), east = image("east");
    const auto tinted = image("tinted"), diffuse = image("sh"), rough = image("rough");
    const auto low = image("low"), dusk = image("dusk");
    double total = 0, error = 0, worst = 0;
    for (int x : {0,9,38,73,113,191}) {
        for (int y : {5,28,42,60,81,91}) {
            const auto reference = directSky(direction(x,y));
            const auto gpu = dvec3(first.rgb[y*width+x]);
            const auto delta = glm::length(reference-gpu);
            error += delta;
            total += glm::length(reference);
            worst = std::max(worst,delta/glm::length(reference));
        }
    }
    const double direct = irradiance(first), sky = irradiance(many), graded = irradiance(tinted);
    const double sunset = irradiance(low), twilight = irradiance(dusk);
    double rotation = 0, energy = 0, roughness = 0, average = 0, mean = 0;
    double delta = 0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const auto k = y*width+x;
            const auto a = many.rgb[k], b = east.rgb[y*width+(x+width/4)%width];
            rotation += glm::length(a-b);
            energy += glm::length(a);
            mean += LinearCapture::luma(a);
            average += LinearCapture::luma(diffuse.rgb[k]);
            roughness += LinearCapture::luma(rough.rgb[k]);
            delta += glm::length(a-rough.rgb[k]);
        }
    }
    std::cout << "Atmosphere single-scatter relative error " << error/total << ", peak " << worst
              << ", integrated sky lux " << direct << " single, " << sky << " multiple, "
              << graded << " graded, " << sunset << " sunset, " << twilight << " twilight"
              << ", rotation " << rotation/energy << ", diffuse flux " << average/mean
              << ", rough flux " << roughness/mean << ", specular change " << delta/energy << '\n';
    if (error/total > 0.016 || worst > 0.05)
        throw std::runtime_error("Atmospheric sky differs from independent single-scatter quadrature");
    if (sky < direct*1.03 || sky > direct*2 || std::abs(graded-7000) > 80 || sunset >= sky ||
        twilight <= 0 || twilight > sunset*0.35 || rotation > 0.002*energy)
        throw std::runtime_error("Atmospheric energy, grading or solar rotation is incorrect");
    if (std::abs(average/mean-1) > 0.012 || std::abs(roughness/mean-1) > 0.02 || delta < energy*0.08)
        throw std::runtime_error("Sky diffuse or reflection convolution changed total energy");
    return 0;
}
