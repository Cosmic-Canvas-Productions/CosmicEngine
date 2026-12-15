#pragma once

#include <cstdint>
#include <vector>

// The offline cooker and the live sample must agree on every input byte,
// regardless of which combinations of vegetation and textiles are enabled.
namespace sponza {
void appendTextileMaps(std::vector<uint8_t>& paint, std::vector<uint8_t>& maps, bool canopy);
namespace garden {
// Two 4x4 atlases. Leaves and bracts use true edge geometry, with q in
// the channel used for metalness on the opaque clay, bark and fruit.
enum Finish : uint32_t {
    Clay, Faience, Turquoise, Limestone, Bark, Twig, Stem, Earth,
    Orange, Citron, Ochre, Pollen, Brass, Olive, Ivory, Cobalt
};
enum Blade : uint32_t {
    Citrus0 = 0, Young = 4, Ivy0 = 8, Pink = 12, Rose = 13, Cerise = 14, White = 15
};

void appendPlantMaps(std::vector<uint8_t>& paint, std::vector<uint8_t>& maps, bool leaf, float thickness);
}
} // namespace sponza
