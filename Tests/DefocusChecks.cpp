#include "LinearCapture.hpp"

#include <algorithm>
#include <iostream>
#include <numbers>

namespace {
using Image = LinearCapture;
constexpr auto pi = std::numbers::pi_v<double>;
constexpr unsigned width = 513, height = 257;
double sum(const Image& image) {
    double y = 0;
    for (auto rgb : image.rgb) y += Image::luma(rgb);
    return y;
}

double difference(const Image& a, const Image& b) {
    double error = 0;
    for (size_t i = 0; i < a.rgb.size(); ++i)
        error += Image::luma(glm::abs(a.rgb[i]-b.rgb[i]));
    return error/std::max(sum(a),1e-8);
}

void pupil(const Image& image, double base, double focus, unsigned blades = 0,
           double degrees = 0, double aspect = 1, bool half = false) {
    double total = sum(image);
    // Construct the exact polygon by intersecting the half-planes of its
    // edges. Compare against a normalized binary raster at pixel centers.
    double radius = 0.04/focus * height * std::sqrt(3.) / 2;
    double arc = 2*pi / std::max(blades,1u);
    double apothem = blades ? radius * std::sqrt(arc/std::sin(arc))*std::cos(arc/2) : radius;
    unsigned lit = 0;
    auto inside = [&](double x, double y) {
        x /= std::sqrt(aspect);
        y *= std::sqrt(aspect);
        if (!blades) return std::hypot(x,y) < radius;
        for (unsigned i = 0; i < blades; ++i) {
            double a = degrees*pi/180 + (i+0.5)*arc;
            if (x*std::cos(a)+y*std::sin(a) > apothem) return false;
        }
        return true;
    };
    for (int j = -80; j <= 80; ++j)
        for (int i = -80; i <= 80; ++i)
            lit += inside(i,j);
    double error = 0, dx = 0, dy = 0, moment = 0;
    if (!lit || !(total > 0) || !(base > 0)) throw std::runtime_error("Missing optical signal");
    for (int j = 0; j < int(height); ++j) {
        for (int i = 0; i < int(width); ++i) {
            double x = i-int(width/2), y = j-int(height/2);
            double value = Image::luma(image.rgb[j*width+i])/total;
            error += std::abs(value - (inside(x,y) ? 1./lit : 0));
            dx += x*value;
            dy += y*value;
            moment += 2*(x*x/aspect+y*y*aspect)*value;
        }
    }
    std::cout << blades << " blades, focus " << focus << " m, power ratio " << total/base
              << ", center error " << std::hypot(dx,dy) << " px, shape L1 " << error
              << ", equivalent radius " << std::sqrt(moment) << " vs " << radius << " px\n";
    if (std::abs(total/base-1) > 0.025 || std::hypot(dx,dy) > 0.2 ||
        std::abs(std::sqrt(moment)/radius-1) > 0.04 || error > (half || focus > 1 ? 0.19 : 0.10))
        throw std::runtime_error("Incorrect finite pupil reconstruction");
}
} // namespace

int checkDefocus(const std::string& prefix) {
    auto load = [&](const char* id) { return Image(prefix+"-"+id+".exr",width,height); };
    auto pin = load("pin"), disk = load("round"), small = load("small");
    const double base = sum(pin);
    if (!(base > 2000 && base < 6000) || base != Image::luma(pin.rgb[width*(height/2)+width/2]))
        throw std::runtime_error("Expected a single central source");
    pupil(disk,base,0.5);
    pupil(load("pent"),base,0.5,5,17,0.65);
    pupil(load("hept"),base,0.5,7,93,1.8,true);
    pupil(small,base,1.5);
    const auto rack = difference(small,load("rack"));
    const auto forward = difference(disk,load("forward"));
    auto manual = load("manual"), physical = load("physical");
    const auto camera = difference(manual,physical);
    std::cout << "Rack end " << rack << ", forward " << forward << ", optical equivalence " << camera << '\n';
    if (rack > 0.0005 || forward > 0.005 || camera > 0.001 || manual.gain != physical.gain ||
        std::abs(manual.gain/pin.gain-2) > 0.0001)
        throw std::runtime_error("Lens controls or exposure regression");
    return 0;
}

// Compare each finite-pupil camera to a path integral at the same pose
// and exposure. The pinhole render uses the same breathing-adjusted FOV.
int checkFocusScenes(const std::string& prefix) {
    auto compare = [&](std::string name, double maximum, double fraction) {
        auto load = [&](std::string suffix) { return Image(prefix+"-"+name+suffix+".exr",512,288); };
        const auto frame = load(""), path = load("-path"), sharp = load("-sharp");
        double power = sum(path);
        if (path.samples < 192 || power < 1 || frame.gain != path.gain || frame.gain != sharp.gain)
            throw std::runtime_error("Mismatched focus reference");
        double error = 0, defocus = 0, pinhole = 0;
        for (size_t i = 0; i < frame.rgb.size(); ++i) {
            double truth = Image::luma(path.rgb[i]), y = Image::luma(frame.rgb[i]);
            error += std::abs(std::log2((y+0.012)/(truth+0.012)));
            pinhole += std::abs(truth-Image::luma(sharp.rgb[i]));
            defocus += std::abs(truth-y);
        }
        error /= frame.rgb.size();
        double gain = sum(frame)/power;
        std::cout << name << " sharp " << pinhole/power << ", finite aperture " << defocus/power
                  << ", exposure ratio " << gain << ", log error " << error << " stops\n";
        if (gain < 0.8 || gain > 1.2 || defocus > power*maximum || defocus > fraction*pinhole || error > 0.4)
            throw std::runtime_error(name+" defocus does not match the path camera");
    };
    compare("front",0.17,0.70);
    compare("back",0.16,0.94);
    compare("lamps",0.23,0.35);
    return 0;
}
