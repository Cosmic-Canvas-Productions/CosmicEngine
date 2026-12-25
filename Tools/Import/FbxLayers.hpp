#pragma once

#include <Assets/TextureExpression.hpp>
#include <ufbx.h>
#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

namespace cosmic::authoring::fbx {

// Keep files as individual operands. Encoding to postfix order prevents
// cycles or pointers from crossing the content/runtime boundary.
struct LayerPlan {
    bool visiting{true};
    ufbx_texture* result{};
    std::vector<ufbx_texture_layer> inputs;
};

template<class Domain>
struct LayerOperation {
    const ufbx_texture* texture{};
    Domain domain;
    uint32_t op{};
    float opacity{1};
    bool primary{};
    std::vector<const ufbx_texture*> placements;
};

// File transforms apply inside group transforms. A named file set wins
// over an inherited group default. Flip V only after the composed affine
// transform, at the same point as for ordinary FBX inputs.
template<class Domain>
Domain compose(Domain inside,const Domain& outside) {
    if (inside.set.empty()) inside.set=outside.set;
    const auto a=inside.transform;
    const auto& b=outside.transform;
    for (size_t r:{0u,3u}) for (size_t c=0;c<3;++c)
        inside.transform[r+c]=a[r]*b[c]+a[r+1]*b[c+3]+(c==2 ? a[r+2] : 0);
    return inside;
}

template<class Domain>
std::vector<LayerOperation<Domain>> compileLayers(const ufbx_texture& source,const auto& plans,
                                                 auto coordinates,auto animated) {
    static_assert(UFBX_BLEND_TRANSLUCENT==0 && UFBX_BLEND_OVERLAY+1==TextureStep::lastBlend);
    std::vector<LayerOperation<Domain>> steps;
    const auto append=[&](LayerOperation<Domain> step) {
        if (steps.size()>=TextureExpressions::maxSteps)
            throw std::invalid_argument("FBX material exceeds the texture operation budget");
        steps.push_back(std::move(step));
    };
    std::vector<const ufbx_texture*> path;
    const auto visit=[&](auto& self,const ufbx_texture& current,const Domain& parent,uint32_t depth,bool moving)->uint32_t {
        if (depth>256) throw std::invalid_argument("FBX texture graph exceeds its nesting limit");
        const bool changed=animated(current);
        const bool placed=current.has_uv_transform || changed;
        if (placed) path.push_back(&current);
        moving|=changed;
        auto domain=compose(coordinates(current),parent);
        if (current.type==UFBX_TEXTURE_FILE) {
            append({&current,std::move(domain),0,1,steps.empty()});
            // A shared image can occur under several independently
            // moving groups. Store the path per use, never per file.
            if (moving) steps.back().placements=path;
            if (placed) path.pop_back();
            return 1;
        }
        const size_t start=steps.size();
        uint32_t live{};
        for (const auto& layer:plans.at(&current).inputs) {
            const size_t middle=steps.size();
            const auto need=self(self,*layer.texture,domain,depth+1,moving);
            auto op=uint32_t(layer.blend_mode)+1u;
            if (op<TextureStep::firstBlend || op>TextureStep::lastBlend)
                throw std::invalid_argument("Invalid FBX texture blend mode");
            if (!live) {
                live=need;
                if (layer.alpha==1 && layer.blend_mode!=UFBX_BLEND_DISSOLVE) continue;
                op|=TextureStep::isolated;
            } else if (need>live) {
                // Evaluate the deeper subtree first, then reverse the
                // two operands at the blend. The visual order is fixed.
                std::rotate(steps.begin()+start,steps.begin()+middle,steps.end());
                op|=TextureStep::reverse;
                live=need;
            } else if (need==live) ++live;
            append({nullptr,{},op,float(layer.alpha)});
        }
        if (!live || live>TextureExpressions::maxStack)
            throw std::invalid_argument("Invalid FBX texture operation depth");
        if (placed) path.pop_back();
        return live;
    };
    visit(visit,source,Domain{},0,false);
    return steps;
}

// Track potential transparency conservatively without sampling a
// preview. Opaque over opaque remains opaque, including with a partial
// layer weight. A replacement can restore coverage or remove it.
inline bool transparent(uint32_t op,float weight,bool under,bool over) {
    if (op&TextureStep::isolated) return over || weight<1;
    const auto mode=op&31u;
    if (mode==UFBX_BLEND_REPLACE+1) return over || (weight<1 && under);
    if (mode==UFBX_BLEND_DISSOLVE+1) return over || (weight<1 && under);
    return under && (over || weight<1);
}

} // namespace cosmic::authoring::fbx
