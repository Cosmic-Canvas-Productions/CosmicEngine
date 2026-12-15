#include <Assets/Environment.hpp>
#include <Core/WorkBatch.hpp>
#include <Renderer/Microfacet.hpp>
#include <Renderer/Sheen.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>

namespace {
using cosmic::Environment;
using glm::vec2;

void bakeBRDF(Environment& env) {
    constexpr unsigned size = Environment::brdfSide;
    env.brdf.resize(Environment::brdfWords);
    cosmic::WorkBatch work(std::clamp(std::thread::hardware_concurrency(),1u,16u));
    work.run(Environment::brdfHeight,[&](size_t index) {
        const auto y = unsigned(index);
        const double rough = double(y%size)/(size-1);
        const auto fibers = y < size ? nullptr : std::make_unique<cosmic::sheen::FiberDistribution>(rough);
        std::array<vec2,size> row;
        for (unsigned x = 0; x < size; ++x) {
            const double u = double(x)/(size-1);
            const auto response = fibers ? fibers->response(u*u) : cosmic::microfacet::response(u*u,rough);
            // Integrate what the shader will actually interpolate.
            row[x] = glm::unpackHalf2x16(glm::packHalf2x16(response));
        }
        glm::dvec2 mean(0);
        constexpr unsigned steps = 4096;
        for (unsigned i = 0; i < steps; ++i) {
            const double mu = (i+0.5)/steps;
            const double coord = std::sqrt(mu)*(size-1);
            const unsigned j = unsigned(coord);
            const auto value = glm::mix(glm::dvec2(row[j]),glm::dvec2(row[j+1]),coord-j);
            mean += value * (2*mu/steps);
        }
        const auto average = glm::packHalf2x16(vec2(mean));
        for (unsigned x = 0; x < size; ++x) {
            const auto word = 2*(y*size+x);
            env.brdf[word] = glm::packHalf2x16(row[x]);
            env.brdf[word+1] = average;
        }
    });
}
} // namespace

// Both image-based lighting and physical daylight use the same material
// integrals. Bake once per build, independently of any environment map.
int main(int argc, char** argv) {
    try {
        if (argc != 2) throw std::runtime_error("Usage: BakeResponse SurfaceResponse.hpp");
        Environment env;
        bakeBRDF(env);
        std::ofstream out(argv[1]);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out << "#pragma once\n#include <cstdint>\nnamespace cosmic::generated {\n"
               "inline constexpr std::uint32_t response[]{\n";
        size_t count = 0;
        for (auto word : env.brdf)
            out << word << "u," << (++count%12 ? ' ' : '\n');
        out << "\n};\n}\n";
        out.close();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Material response bake failed: " << e.what() << '\n';
        return 1;
    }
}
