#include "LinearCapture.hpp"

#include <algorithm>
#include <format>
#include <iostream>

namespace {
using Image = LinearCapture;
constexpr unsigned width = 512, height = 288;

Image load(const std::string& base, const std::string& frame) {
    return Image(base+"/"+frame+".exr",width,height);
}

double delta(const Image& a, const Image& b) {
    double sum = 0, power = 0;
    for (size_t i = 0; i < a.rgb.size(); ++i) {
        sum += Image::luma(glm::abs(a.rgb[i]-b.rgb[i]));
        power += Image::luma(b.rgb[i]);
    }
    return sum/std::max(power,1e-10);
}

void measure(const std::string& dir, const std::string& shot) {
    const auto still = load(dir,shot+"-still");
    const auto result = load(dir,shot);
    const auto moving = load(dir,shot+"-moving");
    std::vector<double> reference(still.rgb.size());
    for (int i = 0; i < 25; ++i) {
        auto frame = load(dir,std::format("{}/frame-{:06}",shot,i));
        if (frame.gain != result.gain || frame.samples) throw std::runtime_error("Mismatched shutter sample");
        for (size_t j = 0; j < reference.size(); ++j)
            reference[j] += Image::luma(frame.rgb[j])/25;
    }
    double energy = 0, signal = 0, sharp = 0, blur = 0, dynamic = 0;
    for (size_t i = 0; i < reference.size(); ++i) {
        double truth = reference[i];
        double y = Image::luma(result.rgb[i]);
        energy += truth;
        signal += y;
        sharp += std::abs(Image::luma(still.rgb[i])-truth);
        blur += std::abs(y-truth);
        dynamic += std::abs(Image::luma(moving.rgb[i])-truth);
    }
    const double velocity = delta(moving,result);
    std::cout << shot << " pinhole, fixed pose, geometry velocity " << sharp/energy << ", "
              << blur/energy << ", " << dynamic/energy << ". Energy " << signal/energy
              << ", dynamic vs fixed " << velocity << '\n';
    if (!(energy > 100 && sharp > 0.015*energy && std::abs(signal/energy-1) < 0.018 &&
          std::max(blur,dynamic) < std::min(0.048*energy,0.64*sharp) && velocity < 0.003))
        throw std::runtime_error(shot+" shutter differs from temporal supersampling");
}
} // namespace

int checkShutter(const std::string& dir) {
    double jitter = delta(load(dir,"jitter"),load(dir,"jitter-raw"));
    double cut = delta(load(dir,"cut"),load(dir,"cut-raw"));
    double forward = delta(load(dir,"forward"),load(dir,"arc"));
    double gbuffer = delta(load(dir,"gbuf"),load(dir,"arc"));
    std::cout << "Stationary shutter delta " << jitter << ", edit " << cut
              << ", forward " << forward << ", G-buffer " << gbuffer << '\n';
    if (jitter > 1e-5 || cut > 3e-4 || forward > 0.009 || gbuffer > 0.003)
        throw std::runtime_error("Camera jitter, cuts or motion input differs");
    for (auto shot : {"arc","chain","fall"}) measure(dir,shot);
    const auto path = load(dir,"path"), moving = load(dir,"open"), still = load(dir,"closed");
    double motion = delta(moving,path), sharp = delta(still,path);
    std::cout << "Path-traced exposure, pinhole time vs shutter " << sharp << ", " << motion << '\n';
    if (path.samples != 256 || path.gain != moving.gain || motion >= 0.96*sharp || motion > 0.155)
        throw std::runtime_error("Time sampling in reference camera");
    return 0;
}
