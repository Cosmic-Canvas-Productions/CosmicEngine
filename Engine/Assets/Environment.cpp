#include "Environment.hpp"
#include <Core/Paths.hpp>
#include "SurfaceResponse.hpp"
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <numbers>
#include <stdexcept>

namespace cosmic {

Environment Environment::withResponse() {
    Environment result;
    static_assert(std::size(generated::response)==brdfWords);
    result.brdf.assign(std::begin(generated::response),std::end(generated::response));
    return result;
}

Environment Environment::uniform() {
    // A uniform radiance L integrates to pi*L lux over a cosine hemisphere.
    // Populate every cube mip for the standard path and the ray sampler.
    auto result=withResponse();
    constexpr float value = 1.f / std::numbers::pi_v<float>;
    result.header.diffuse[0] = glm::vec4(value,value,value,0);
    const auto rg = glm::packHalf2x16({value,value}), ba = glm::packHalf2x16({value,1});
    result.radiance.resize(cubeWords);
    for (size_t i = 0; i < cubeWords; i += 2) {
        result.radiance[i] = rg;
        result.radiance[i+1] = ba;
    }
    return result;
}

Environment Environment::load(const std::filesystem::path& path) {
    Environment result;
    auto& h = result.header;
    std::ifstream input(path,std::ios::binary);
    const auto legacy=legacyBytes;
    auto* address=reinterpret_cast<char*>(&h);
    try {
        input.exceptions(std::ios::failbit | std::ios::badbit);
        input.read(address,legacy);
        if (h.authored()) input.read(address+legacy,sizeof(h)-legacy);
        const auto count=h.radianceWords();
        const auto bytes=(h.authored() ? sizeof(h) : legacy)+sizeof(uint32_t)*(count+brdfWords);
        if (std::filesystem::file_size(path)!=bytes) throw std::invalid_argument("Invalid sky data length");
        result.radiance.resize(count);
        result.brdf.resize(brdfWords);
        input.read(reinterpret_cast<char*>(result.radiance.data()),std::streamsize(count*sizeof(uint32_t)));
        input.read(reinterpret_cast<char*>(result.brdf.data()),std::streamsize(brdfWords*sizeof(uint32_t)));

        result.validate();
    } catch (const std::exception& error) {
        throw std::runtime_error(std::string(error.what())+" in "+pathToUtf8(path));
    }

    return result;
}

} // namespace cosmic
