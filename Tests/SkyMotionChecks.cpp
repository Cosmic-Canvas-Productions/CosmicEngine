#include "LinearCapture.hpp"

#include <algorithm>
#include <format>
#include <iostream>

namespace {
void measure(const std::string& base, int frames, double tolerance, double temporal = 0) {
    double worst = 0, change = 0, drift = 0, motion = 0;
    std::vector<double> previous, prior;
    for (int i = 0; i < frames; ++i) {
        const auto suffix = frames > 1 ? std::format("/frame-{:06}.exr",i) : ".exr";
        LinearCapture a(base+"-auto"+suffix,512,256), b(base+"-full"+suffix,512,256);
        std::vector<double> residual(a.rgb.size()), instant(a.rgb.size());
        double energy = 0, error = 0, variance = 0, sum = 0, travel = 0;
        for (size_t j = 0; j < residual.size(); ++j) {
            const double x = LinearCapture::luma(a.rgb[j]);
            const double y = LinearCapture::luma(b.rgb[j]);
            if (x < 0 || y < 0) throw std::runtime_error("Negative cloud radiance");
            energy += y;
            instant[j] = y;
            residual[j] = x-y;
            error += LinearCapture::luma(glm::abs(a.rgb[j]-b.rgb[j]));
            sum += residual[j];
            if (i) {
                const double delta = residual[j]-previous[j];
                variance += delta*delta;
                travel += std::abs(y-prior[j]);
            }
        }
        if (!(energy > 0)) throw std::runtime_error("Empty sky chart");
        if (frames > 1 && !i && error/energy > 1e-5)
            throw std::runtime_error("Cold sky did not receive a full integration");
        worst = std::max(worst,error/energy);
        change = std::max(change,std::sqrt(variance*residual.size())/energy);
        drift = std::max(drift,std::abs(sum)/energy);
        motion = std::max(motion,travel/energy);
        previous.swap(residual);
        prior.swap(instant);
    }
    std::cout << base << " peak relative error " << worst << ", temporal RMS " << change
              << ", energy drift " << drift << ", reference motion " << motion << '\n';
    if (!(worst < tolerance) || (frames > 1 && (change > temporal || motion < 0.0002)))
        throw std::runtime_error("Sky motion mismatch in "+base);
}
} // namespace

int checkSkyMotion(const std::string& dir) {
    measure(dir+"/wind",19,0.008,0.035);
    measure(dir+"/low",19,0.018,0.11);
    measure(dir+"/still",1,0.009);
    measure(dir+"/zenith",1,0.009);
    measure(dir+"/dusk",1,0.018);
    measure(dir+"/ambient",1,0.003);
    measure(dir+"/rough",1,0.003);
    for (auto tag : {"/shadow","/jump","/gust"}) measure(dir+tag,1,1e-5);
    return 0;
}
