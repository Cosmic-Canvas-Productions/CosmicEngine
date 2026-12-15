#pragma once

#include "Fabric.hpp"

namespace sponza {

// Advances coarse physical patches and rotates the fine woven relief
// into the current surface frame. The renderer owns no simulation state.
class TextileMotion {
public:
    TextileMotion(const cosmic::DeformationLayout& layout, std::span<const Panel> panels, glm::vec2 breeze);
    ~TextileMotion();
    void evaluate(size_t index, double seconds);
    void append(std::vector<cosmic::PoseUpdate>& edits, bool reset) const;
    uint32_t particleCount() const;

private:
    struct Patch;
    std::vector<Patch> patches;
};

} // namespace sponza
