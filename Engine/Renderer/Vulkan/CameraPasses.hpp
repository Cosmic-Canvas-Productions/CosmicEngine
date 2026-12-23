#pragma once

#include "Defocus.hpp"
#include "ExposureGrid.hpp"
#include "Metering.hpp"
#include "MotionBlur.hpp"
#include "Optics.hpp"
#include "Volumetrics.hpp"

namespace cosmic::vk {

// Each frame needs independent descriptors. The pools belong to the
// passes. Only the meter has persistent per-frame buffers of its own.
struct CameraBindings {
    VkDescriptorSet fogSet{}, pupilSet{}, shutterSet{};
    ExposureGridSets gridSets{};
    OpticalSets optical{};
    MeterFrame meter;
    void destroy(Device& device) { meter.destroy(device); }
};

// Scene geometry and lighting can outlive any number of changes to this
// group. Keep its ownership separate from the per-resolution images.
struct CameraPasses {
    Volumetrics fog;
    Defocus defocus;
    MotionBlur motion;
    ExposureGrid exposureGrid;
    Optics optics;
    Metering metering;

    void init(Device& device, PipelineBatch& batch, const RendererOptions& options, bool textured, uint32_t count);
    void initFog(Device& device, PipelineBatch& batch, const RendererOptions& options, uint32_t count,
                 std::span<const VkDescriptorSetLayout> layouts, bool cache, bool software, bool voxels);
    void allocate(Device& device, CameraBindings& frame) const;
    void destroy(Device& device);
};

} // namespace cosmic::vk
