#include "Environment.hpp"
#include <Core/Paths.hpp>
#include "SurfaceResponse.hpp"
#include <glm/gtc/packing.hpp>

#include <cmath>
#include <fstream>
#include <numbers>
#include <stdexcept>

namespace cosmic {

Environment Environment::uniform() {
    // A uniform radiance L integrates to pi*L lux over a cosine hemisphere.
    // Populate every cube mip for the standard path and the ray sampler.
    Environment result;
    constexpr float value = 1.f / std::numbers::pi_v<float>;
    result.header.diffuse[0] = glm::vec4(value,value,value,0);
    const auto rg = glm::packHalf2x16({value,value}), ba = glm::packHalf2x16({value,1});
    result.radiance.resize(cubeWords);
    for (size_t i = 0; i < cubeWords; i += 2) {
        result.radiance[i] = rg;
        result.radiance[i+1] = ba;
    }
    static_assert(std::size(generated::response) == brdfWords);
    result.brdf.assign(std::begin(generated::response),std::end(generated::response));
    return result;
}

Environment Environment::load(const std::filesystem::path& path) {
    Environment result;
    auto& h = result.header;
    constexpr auto bytes = sizeof(Header) + 4*(cubeWords + brdfWords);
    std::ifstream input(path,std::ios::binary);
    if (!input.read(reinterpret_cast<char*>(&h),sizeof(h)) || h.version != Header{}.version ||
        h.faceSize != side || h.integrationSize != brdfSide || std::filesystem::file_size(path) != bytes)
        throw std::runtime_error("Missing or invalid environment cache " + pathToUtf8(path));
    for (auto v : h.diffuse)
        for (int i = 0; i < 4; ++i)
            if (!std::isfinite(v[i])) throw std::runtime_error("Non-finite sky lighting coefficients");
    input.exceptions(std::ios::failbit | std::ios::badbit);
    auto read = [&](std::vector<uint32_t>& data, size_t count) {
        data.resize(count);
        input.read(reinterpret_cast<char*>(data.data()),std::streamsize(4*count));
        // Reject half-float infinities and NaNs before texture upload.
        for (const auto word : data) {
            if ((word & 0x7c00u) == 0x7c00u || (word & 0x7c000000u) == 0x7c000000u)
                throw std::runtime_error("Non-finite environment texture in " + pathToUtf8(path));
        }
    };
    read(result.radiance,cubeWords);
    read(result.brdf,brdfWords);
    return result;
}

} // namespace cosmic
