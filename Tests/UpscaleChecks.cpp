#include "LinearCapture.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>

namespace {
constexpr unsigned width = 384, height = 216;
using Image = LinearCapture;

double light(const Image& image, int x, int y) {
    auto u = unsigned(std::clamp(x,0,int(image.width)-1));
    auto v = unsigned(std::clamp(y,0,int(image.height)-1));
    return Image::luma(image.rgb.at(size_t(v)*image.width+u));
}

double bilinear(const Image& low, unsigned x, unsigned y) {
    double u = (x+0.5)*low.width/width-0.5, v = (y+0.5)*low.height/height-0.5;
    int a = int(std::floor(u)), b = int(std::floor(v));
    return std::lerp(std::lerp(light(low,a,b),light(low,a+1,b),u-a),
                     std::lerp(light(low,a,b+1),light(low,a+1,b+1),u-a),v-b);
}

double delta(const Image& a, const Image& b) {
    double difference = 0, power = 0;
    for (size_t i = 0; i < a.rgb.size(); ++i) {
        difference += Image::luma(glm::abs(a.rgb[i]-b.rgb[i]));
        power += Image::luma(b.rgb[i]);
    }
    return difference/std::max(1e-10,power);
}

void measure(const std::string& base, const Image& reference, bool moving, bool half) {
    const auto name = base+(half ? "-50" : "-67");
    Image frame(name+(moving ? "-moving.exr" : "-still.exr"),width,height);
    Image low(name+(moving ? "-lowMotion.exr" : "-low.exr"),half?192:256,half?108:144);
    if (frame.samples || frame.gain != low.gain || frame.gain != reference.gain)
        throw std::runtime_error("Mismatched sampling or gain in scale test");
    if (!moving) {
        Image gbuffer(name+"-gbuf.exr",width,height);
        double error = delta(frame,gbuffer);
        std::cout << name << " G-buffer relative error " << error << '\n';
        if (error > 0.008) throw std::runtime_error("Scaled deferred paths disagree");
    }
    double interpolation = 0, reconstruction = 0, actual = 0, power = 0;
    std::vector<double> errors;
    errors.reserve(width*height);
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            double truth = 0;
            for (int j = 0; j < 4; ++j)
                for (int i = 0; i < 4; ++i)
                    truth += light(reference,4*x+i,4*y+j)/16;
            auto error = [&](double value) { return std::abs(std::log2((value+0.004)/(truth+0.004))); };
            double value = light(frame,x,y);
            actual += value;
            power += truth;
            interpolation += error(bilinear(low,x,y));
            reconstruction += error(value);
            errors.push_back(error(value));
        }
    }
    auto tail = errors.begin()+errors.size()*99/100;
    std::nth_element(errors.begin(),tail,errors.end());
    std::cout << name << (moving ? " moving" : " still") << ", bilinear vs temporal MAE in stops "
              << interpolation/errors.size() << ", " << reconstruction/errors.size()
              << ", p99 " << *tail << ", energy ratio " << actual/power << '\n';
    if (!(power > 100 && std::abs(actual/power-1) < 0.035 &&
          reconstruction < interpolation*(moving ? 0.93 : 0.70) &&
          reconstruction/errors.size() < (moving ? 0.165 : 0.098) && *tail < (moving ? 1.36 : 0.85)))
        throw std::runtime_error("Temporal reconstruction lost detail or energy");
}
} // namespace

int checkUpscale(const std::string& base) {
    Image reference(base+"-super.exr",4*width,4*height);
    for (bool moving : {false,true})
        for (bool half : {false,true}) measure(base,reference,moving,half);
    auto odd = [&](std::string suffix) { return Image(base+"-"+suffix+".exr",513,257); };
    auto cut = delta(odd("cut"),odd("reset"));
    auto jitter = delta(odd("shutter"),odd("fixed"));
    std::cout << "Scaled reset delta " << cut << ", stationary shutter delta " << jitter << '\n';
    if (!(cut < 1e-5 && jitter < 1e-5))
        throw std::runtime_error("Scaled reconstruction leaked previous color or jitter");
    return 0;
}
