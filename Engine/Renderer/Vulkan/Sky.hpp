#pragma once

#include "Device.hpp"
#include <Assets/Environment.hpp>
#include <Renderer/Renderer.hpp>
#include <array>
#include <optional>

namespace cosmic::vk {

// Shared by both frame slots. Regenerate resources on the graphics queue,
// after any older users and before all sky consumers of the new light state.
class Sky {
public:
    void init(Device& owner, PipelineBatch& batch, VkSampler sampler, bool enabled, bool clouds);
    void record(VkCommandBuffer cmd, const Daylight& sun, bool reference, bool reset,glm::vec4 focus);
    void submitted();
    ~Sky();
    Sky() = default;
    Sky(const Sky&) = delete;
    explicit operator bool() const { return bool(layout); }
    Image cube, shadow;
    VkDescriptorImageInfo cloudView() const {
        return {domeSampler,cloudy.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    }
    Buffer coefficients;

private:
    struct Parameters {
        glm::vec4 rayleigh, absorption, ground, source, observer, grade;
        glm::vec4 layer, weather;
        bool operator==(const Parameters&) const = default;
    };
    static_assert(sizeof(Parameters) == 128);
    // Optional optical fields stay fixed to the last full integration
    // while the direction of the incident light changes.
    void prepareColumns();
    struct CloudFields { Image orders, moments; };
    std::array<CloudFields,2> fields{};
    struct Orbit {
        glm::vec2 anchor{};
        glm::vec3 sun{};
        uint32_t slot{};
    };
    std::optional<Orbit> orbit, pendingOrbit;
    Device* device{};
    std::array<Image,3> lookup{};
    Image noise, cloudy, cloudHistory;
    VkSampler noiseSampler{}, domeSampler{};
    std::array<VkImageView,Environment::levels> targets{};
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    VkPipelineLayout layout{};
    enum Pass : uint32_t {
        Transmittance, MultipleScatter, ClearDome, Project, FilterCube, CloudNoise, CloudShadow,
        CloudDome, AdvectDome, IntegrateColumns, AdvectColumns, Relight, Count
    };
    std::array<VkPipeline,Count> passes{};
    std::array<VkDescriptorSet,Environment::levels+3> sets{};
    std::optional<Parameters> previous, pending;
    glm::vec4 cloudFocus{}, pendingFocus{};
    bool moving{}, pendingMoving{};
    bool approximate{}, pendingApproximate{};
    unsigned phase{}, pendingPhase{};
};
} // namespace cosmic::vk
