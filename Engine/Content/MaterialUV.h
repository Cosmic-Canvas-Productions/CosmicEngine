#pragma once

#include "Detail.h"

namespace cosmic::content::detail {

// A direct leaf addresses the source accessor. Compose a local material
// transform before its own optional affine, preserving off-axis shear.
// Negative and singular scales are valid texture mappings.
inline void bindVertexStream(TextureStep& step,const TextureTransform& input) {
    require(input.valid(),"Invalid texture expression UV mapping");
    step.bindVertexStream(input.source);
    if (step.animatedPlacement) step.animatedPlacement=input;
    else step.affine=step.compose(input);
}

// A standalone material binds a pre-existing mesh. Reserve slots until
// all inputs have been read so that a transformed input cannot overwrite
// another input that references the same set without a transform.
struct StandaloneCoordinates {
    std::array<bool,maxTextureCoordinates> occupied{};
    uint32_t bind(Paint& paint,const Mapping& mapping,uint32_t preferred,uint32_t limit,
                  TextureStep* extra=nullptr,bool direct=false) {
        const TextureTransform t{uint32_t(mapping.texcoord),{mapping.offset.x,mapping.offset.y},
                                 {mapping.scale.x,mapping.scale.y},mapping.rotation};
        require(t.valid(),"Invalid standalone material UV mapping");
        uint32_t slot=preferred;
        if (slot>=limit || (occupied[slot] && paint.transforms[slot]!=t)) {
            slot=limit;
            for (uint32_t i=0;i<limit;++i) {
                if (occupied[i] && paint.transforms[i]==t) { slot=i; break; }
                if (!occupied[i] && slot==limit) slot=i;
            }
        }
        if (extra && (direct || slot>=limit)) {
            bindVertexStream(*extra,t);
            return 0;
        }
        require(slot<limit,"Too many independent texture inputs");
        while (paint.transforms.size()<=slot)
            paint.transforms.push_back(TextureTransform{uint32_t(paint.transforms.size())});
        paint.transforms[slot]=t;
        occupied[slot]=true;
        return slot;
    }
};

// Remove redundant identity tables when every source coordinate fits
// directly into its sampler. This also preserves legacy sparse UV IDs.
void simplifyCoordinates(Paint& paint);

} // namespace cosmic::content::detail
