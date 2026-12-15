#pragma once

// Vulkan's FP16 fallback saturates explicitly instead of producing
// infinities. On full-range cameras the entire path stays in linear FP32.
[vk::constant_id(2703)]
const uint wideCamera = 0;
float3 cameraColor(float3 rgb) {
    return wideCamera != 0 ? max(rgb, 0) : clamp(rgb, 0, 65504);
}
