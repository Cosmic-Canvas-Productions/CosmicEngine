#pragma once

#include <Assets/Environment.hpp>

namespace cosmic {

// Decode a 2:1 Radiance image, integrate diffuse irradiance and prefilter
// GGX reflection mips. A positive peak limit is relative to mean luminance
// for sources where a separately authored solar light replaces the sun.
Environment bakePanorama(const std::filesystem::path& input,float peakLimit=0);
// Preserve the normalized panorama or the authored mip chain at its
// original precision, including rotation, intensity and material response.
void writePanorama(const Environment& source,const std::filesystem::path& destination,bool replace=false);

} // namespace cosmic
