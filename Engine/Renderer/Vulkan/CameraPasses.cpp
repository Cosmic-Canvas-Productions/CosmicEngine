#include "CameraPasses.hpp"
#include "PipelineBatch.hpp"

#include <stdexcept>

namespace cosmic::vk {

void CameraPasses::init(Device& device, PipelineBatch& batch, const RendererOptions& options, bool textured, uint32_t count) {
    if (options.motionBlur) {
        if (!textured || options.debug != DebugView::Lit || options.colorChart)
            throw std::invalid_argument("Motion blur requires lit geometry with camera depth");
        motion.init(device,batch,count,options.quality);
    }
    if (options.depthOfField) {
        if (!textured || options.debug != DebugView::Lit || options.colorChart)
            throw std::invalid_argument("Depth of field requires lit geometry with camera depth");
        defocus.init(device,batch,count,options.quality);
    }
    if (options.metering) {
        if (!textured || !options.optics || options.debug != DebugView::Lit || options.colorChart || !device.indirect.compute ||
            device.limits.maxComputeWorkGroupInvocations < 256 || device.limits.maxComputeWorkGroupSize[0] < 256)
            throw std::invalid_argument("Automatic exposure requires scene lighting, optics and 256-thread compute groups");
        metering.init(device,batch,count);
    }
    if (options.localExposure) {
        if (!textured || !options.optics || options.debug != DebugView::Lit || options.colorChart)
            throw std::invalid_argument("Local exposure requires a lit scene with optics");
        exposureGrid.init(device,batch,count);
    }
    if (options.optics && options.debug == DebugView::Lit && !options.colorChart)
        optics.init(device,batch,count,options.metering,options.localExposure);
}

void CameraPasses::initFog(Device& device, PipelineBatch& batch, const RendererOptions& options, uint32_t count,
                           std::span<const VkDescriptorSetLayout> layouts, bool cache, bool software, bool voxels) {
    const bool debugFog = options.debug == DebugView::InScattering || options.debug == DebugView::Transmittance;
    if (!debugFog && !options.volumetrics) return;
    if (layouts.size()<3 || (options.debug != DebugView::Lit && !debugFog) || !Volumetrics::supported(device))
        throw std::invalid_argument("Volumetric fog requires deferred lighting and 3D storage images");
    fog.init(device,batch,layouts,cache,options.quality,count,software,voxels);
}

void CameraPasses::allocate(Device& device, CameraBindings& frame) const {
    if (fog) frame.fogSet = fog.allocate(device);
    if (motion) frame.shutterSet = motion.allocate(device);
    if (defocus) frame.pupilSet = defocus.allocate(device);
    if (exposureGrid) exposureGrid.allocate(device,frame.gridSets);
    if (optics) optics.allocate(device, frame.optical);
    if (metering) metering.allocate(device, frame.meter);
}

void CameraPasses::destroy(Device& device) {
    fog.destroy(device);
    motion.destroy(device);
    defocus.destroy(device);
    exposureGrid.destroy(device);
    optics.destroy(device);
    metering.destroy(device);
}

} // namespace cosmic::vk
