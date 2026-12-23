#include "LinearCapture.hpp"

#include <algorithm>
#include <bit>
#include <iostream>

namespace {
double stopError(glm::vec3 a, glm::vec3 b) {
    return std::abs(std::log2((LinearCapture::luma(a)+0.002)/(LinearCapture::luma(b)+0.002)));
}
}

int checkSampling(const std::string& base) {
    for (std::string shot : {"cut","fixedBudget","still","motion"}) {
        auto load = [&](const char* variant) {
            return LinearCapture(base+"-"+shot+"-"+variant+".exr",385,217);
        };
        const auto fixed = load("fixed"), adaptive = load("adaptive");
        if (fixed.samples || adaptive.samples || fixed.gain != adaptive.gain)
            throw std::runtime_error("Mismatched sampling controls");
        if (shot == "cut") {
            const auto one = load("single"), target = load("ref");
            double error = 0, raw = 0, flux = 0, reference = 0;
            for (size_t i = 0; i < fixed.rgb.size(); ++i) {
                error += stopError(adaptive.rgb[i],target.rgb[i]);
                raw += stopError(one.rgb[i],target.rgb[i]);
                flux += LinearCapture::luma(adaptive.rgb[i]);
                reference += LinearCapture::luma(target.rgb[i]);
            }
            std::cout << "Cut log error " << error/fixed.rgb.size() << ", raw " << raw/fixed.rgb.size()
                      << ", brightness ratio " << flux/reference << '\n';
            if (!(target.samples == 384 && reference > 0 && std::abs(flux/reference-1) < 0.08 &&
                  error < raw && error < 0.33*fixed.rgb.size()))
                throw std::runtime_error("Insufficient quality on an indirect lighting cut");
            const auto balanced = load("balanced"), reduced = load("balancedSpatial");
            double uniformError = 0, reducedError = 0, uniformPower = 0, reducedPower = 0;
            for (size_t i = 0; i < fixed.rgb.size(); ++i) {
                uniformError += stopError(balanced.rgb[i],target.rgb[i]);
                reducedError += stopError(reduced.rgb[i],target.rgb[i]);
                uniformPower += LinearCapture::luma(balanced.rgb[i]);
                reducedPower += LinearCapture::luma(reduced.rgb[i]);
            }
            std::cout << "Balanced cut error " << uniformError/fixed.rgb.size() << " to "
                      << reducedError/fixed.rgb.size() << ", brightness ratio " << reducedPower/reference << '\n';
            if (balanced.samples || reduced.samples || reduced.gain != fixed.gain || balanced.gain != fixed.gain ||
                reduced.rgb == balanced.rgb || !(std::abs(reducedPower/reference-1) < 0.08 &&
                std::abs(reducedPower/uniformPower-1) < 0.01 && reducedError < 0.33*fixed.rgb.size() &&
                reducedError <= uniformError+0.013*fixed.rgb.size()))
                throw std::runtime_error("Adaptive Balanced camera cut lost lighting accuracy");
            const auto spatial = load("spatial");
            double spatialError = 0, spatialFlux = 0;
            for (size_t i = 0; i < fixed.rgb.size(); ++i) {
                spatialError += stopError(spatial.rgb[i],target.rgb[i]);
                spatialFlux += LinearCapture::luma(spatial.rgb[i]);
            }
            std::cout << "Spatial cut log error " << spatialError/fixed.rgb.size()
                      << ", brightness ratio " << spatialFlux/reference << '\n';
            if (spatial.samples || spatial.gain != fixed.gain || spatial.rgb == fixed.rgb ||
                !(std::abs(spatialFlux/reference-1) < 0.08 && std::abs(spatialFlux/flux-1) < 0.01 &&
                  spatialError < 0.33*fixed.rgb.size() && spatialError <= error+0.013*fixed.rgb.size()))
                throw std::runtime_error("Adaptive cut outside reference error or energy limits");
        }
        if (shot == "fixedBudget" && fixed.rgb != load("spatial").rgb)
            throw std::runtime_error("Adaptive cuts changed the Balanced startup sequence");
        if (shot == "cut" || shot == "fixedBudget") {
            if (fixed.rgb != adaptive.rgb)
                throw std::runtime_error("Sample sequence changed on a cut or fixed budget");
            continue;
        }
        const auto ref = load("ref");
        if (ref.samples != 256 || ref.gain != fixed.gain)
            throw std::runtime_error("Invalid sampling reference");
        double sum = 0, power = 0, error = 0, baseline = 0, change = 0;
        const double count = double(fixed.rgb.size());
        for (size_t i = 0; i < fixed.rgb.size(); ++i) {
            power += LinearCapture::luma(fixed.rgb[i]);
            sum += LinearCapture::luma(adaptive.rgb[i]);
            baseline += stopError(fixed.rgb[i],ref.rgb[i]);
            error += stopError(adaptive.rgb[i],ref.rgb[i]);
            change += stopError(adaptive.rgb[i],fixed.rgb[i]);
        }
        std::cout << shot << " fixed vs adaptive MAE in stops " << baseline/count << ", "
                  << error/count << ", change " << change/count << ", energy ratio " << sum/power << '\n';
        if (!(power > 0 && std::abs(sum/power-1) < 0.02 && change/count > 1e-5 &&
              change/count < 0.105 && error <= 1.075*baseline+0.006*count))
            throw std::runtime_error("Adaptive lighting differs from fixed sampling");
    }
    const auto full = LinearCapture(base+"-budget-fixed.exr",385,217);
    // A shared sample must always name a current, independently traced
    // neighbor, even in a partial tile. Balanced can share its single
    // path after warm-up, but must never schedule High's second ray.
    auto checkBudget = [&](const char* name, unsigned phase, bool balanced, bool adaptive) {
        const auto budget = LinearCapture(base+"-budget"+name+".exr",385,217);
        size_t once = 0, twice = 0, shared = 0;
        const auto one = [](glm::vec3 p) { return p.y > 0.7f && p.x < 0.1f && p.z < 0.6f; };
        for (size_t i = 0; i < full.rgb.size(); ++i) {
            const auto ref = full.rgb[i], p = budget.rgb[i];
            if (ref.x < 0.9f) continue;
            if (one(p)) ++once;
            else if (p.x > 0.9f && p.y < 0.5f) ++twice;
            else if (p.x > .5f && p.x < .6f && p.y < .2f && p.z > .9f) {
                const auto source = [](size_t v,unsigned bits) {
                    return (v/2)*2 + size_t(std::popcount((v/2)^bits)&1);
                };
                const size_t x = source(i%385,phase&0x55555555u), y = source(i/385,phase&0xaaaaaaaau);
                if (x >= 385 || y >= 217 || !one(budget.rgb[y*385+x]))
                    throw std::runtime_error("Shared lighting has no traced partner");
                ++shared;
            } else throw std::runtime_error("Invalid adaptive ray budget");
        }
        std::cout << "Indirect pixel counts, one ray " << once << ", two " << twice << ", shared " << shared << '\n';
        // The rotating tile probe can find a stable sample in every
        // tile at phase 34. Phase 35 also exercises the two-ray path.
        if (once <= budget.rgb.size()/3 || (balanced && twice) ||
            (!balanced && phase == 35 && !twice) ||
            (adaptive ? shared <= budget.rgb.size()/100 : shared != 0))
            throw std::runtime_error("Incorrect indirect ray allocation");
    };
    checkBudget("-even",34,false,true);
    checkBudget("",35,false,true);
    checkBudget("-balanced",35,true,true);
    checkBudget("-independent",35,true,false);
    // The full-screen diagnostic must report the ray count that the
    // classifier assigned. Empty pixels and emitters have no gather.
    const auto uniform = LinearCapture(base+"-budget-uniform.exr",385,217);
    const auto spatial = LinearCapture(base+"-budget-cut.exr",385,217);
    const auto material = LinearCapture(base+"-budget-material.exr",385,217);
    size_t broad = 0, interior = 0, boundary = 0;
    for (size_t i = 0; i < uniform.rgb.size(); ++i) {
        const auto q = uniform.rgb[i], p = spatial.rgb[i];
        if (q.x < 0.9f || q.y > 0.2f || q.z < 0.5f) continue;
        if (p.x > 0.9f && p.y > 0.4f && p.z < 0.1f) {
            const size_t x = i%uniform.width, y = i/uniform.width;
            // The diagnostic writes UNORM roughness to a half-float target.
            if (material.rgb[i].r < 0.599f || material.rgb[i].b > 0 ||
                x < 2 || x+2 >= uniform.width || y < 2 || y+2 >= uniform.height)
                throw std::runtime_error("Two-ray cut needs four on-screen taps and a broad base lobe");
            ++broad;
        } else if (p.y > 0.7f && p.z > 0.8f && p.x < 0.1f) ++interior;
        else if (p.x > 0.9f && p.y < 0.2f && p.z > 0.5f) ++boundary;
        else throw std::runtime_error("Unexpected sample count on a camera cut");
    }
    std::cout << "Adaptive cut counts, broad " << broad << ", interior " << interior
              << ", boundary " << boundary << '\n';
    if (broad <= uniform.rgb.size()/5 || interior == 0 || boundary <= uniform.rgb.size()/100)
        throw std::runtime_error("Adaptive cuts did not cover both supported regions and edges");
    return 0;
}
