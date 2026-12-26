#pragma once

#include "CharacterView.hpp"
#include "MaterialSampling.h"

#include <algorithm>
#include <bit>
#include <stdexcept>

namespace cosmic::content {

// Scene material IDs survive reimport and composition. Each active ID
// keeps its original table entry for scenery and gets one numeric row
// set per controller, regardless of how many primitives use that slot.
// No texture, mip chain, vertex stream or sampler is copied per actor.
struct CharacterView::MaterialAnimation {
    using Target=animation::TargetProperty;
    using Motion=NativeTextures::Motion;
    struct Channel {
        uint32_t parameter,coordinate;
        Target target;
    };
    struct Layer {
        MaterialPose rest;
        glm::vec4 light{};
        std::vector<Channel> channels;
    };
    std::vector<uint32_t> slots;
    std::vector<Layer> layers;
    std::vector<MaterialPose> samples;
    uint32_t base{};

    // A selected level may omit every use of a source material. Unlit
    // materials also have lighting-only fallback sockets that cannot
    // influence the base-color path.
    static bool applies(const animation::Parameter& field,const Pixels& pixels) {
        if (field.target==Target::AlphaCutoff) return field.reference.x!=0;
        if (pixels.profile.unlit())
            return field.target==Target::BaseColor || field.target==Target::LinearColor ||
                   field.target==Target::BaseOpacity || (field.texture() &&
                   (field.textureIndex()==0 || field.textureIndex()==uint32_t(MaterialMap::Opacity)));
        return true;
    }

    template<class F>
    static void visit(const animation::Rig& rig,std::span<const Material> materials,F apply) {
        const auto parameters=rig.parameters();
        for (size_t i=0;i<parameters.size();++i) {
            const auto& field=parameters[i];
            if (!field.material()) continue;
            const auto layer=std::ranges::lower_bound(materials,field.resource,{},&Material::id);
            if (layer==materials.end() || layer->id!=field.resource || !applies(field,*layer->data)) continue;
            apply(uint32_t(layer-materials.begin()),uint32_t(i),field);
        }
    }

    static std::vector<Motion> requirements(const animation::Rig& rig,std::span<const Material> materials,
                                             uint32_t streams) {
        std::vector<Motion> features;
        visit(rig,materials,[&](uint32_t slot,uint32_t,const auto& field) {
            if (features.empty()) features.resize(streams);
            auto& out=features.at(materials[slot].storage.slot);
            out.active=true;
            out.cutoff|=field.target==Target::AlphaCutoff;
            out.coat|=field.target==Target::Coat;
            out.transmission|=field.target==Target::Transmission;
            out.thickness|=field.target==Target::Thickness;
        });
        return features;
    }

    static MaterialPose initial(const Pixels& pixels) {
        MaterialPose value;
        const auto& f=pixels.native.factors;
        value.factors[0]=std::bit_cast<glm::vec4>(f.color);
        value.factors[1]=std::bit_cast<glm::vec4>(f.finish);
        value.factors[2]={f.normalScale,f.visibility,f.film.coat,f.film.roughness};
        value.factors[3]={f.film.normalScale,f.film.transmission,f.film.ior,0};
        for (size_t i=0;i<opticalFactors.size();++i)
            value.factors[4+i]=std::bit_cast<glm::vec4>(f.physical.*opticalFactors[i]);
        value.factors[MaterialPose::medium].x=f.physical.scatterAnisotropy;
        value.factors[MaterialPose::medium].y=f.physical.retroreflection;
        value.cutoff=pixels.cutoff;
        value.emission=pixels.emission;
        value.transforms.assign(f.transforms.begin(),f.transforms.end());
        for (const auto& step:pixels.native.expressions.steps)
            if (step.animatedPlacement) value.transforms.emplace_back(*step.animatedPlacement);
        return value;
    }

    MaterialAnimation(const animation::Rig& rig,std::span<const Material> source,uint32_t controllers,
                      std::vector<SceneMaterial>& table) : base(uint32_t(table.size())) {
        std::vector<uint32_t> indices(source.size(),UINT32_MAX);
        visit(rig,source,[&](uint32_t slot,uint32_t,const auto&) { indices[slot]=0; });
        for (uint32_t i=0;i<indices.size();++i) if (indices[i]!=UINT32_MAX) {
            indices[i]=uint32_t(slots.size());
            slots.push_back(i);
            auto& out=layers.emplace_back();
            out.rest=initial(*source[i].data);
            out.light=glm::vec4(out.rest.emission,1);
        }
        const auto count=slots.size()*controllers;
        if (count>(1u<<24) || base+count>UINT32_MAX)
            throw std::length_error("Animated material table exceeds the device address range");
        visit(rig,source,[&](uint32_t slot,uint32_t index,const animation::Parameter& field) {
            auto& layer=layers[indices[slot]];
            const auto& pixels=*source[slot].data;
            uint32_t coordinate=0;
            if (field.texture()) {
                if (field.textureLayer()) {
                    const auto& program=pixels.native.expressions.steps;
                    const auto group=std::ranges::lower_bound(program,field.textureIndex(),{},&TextureStep::target);
                    if (field.layerStep()>=size_t(program.end()-group))
                        throw std::invalid_argument("Animated texture layer is absent from the material");
                    const auto& step=group[field.layerStep()];
                    if (step.target!=field.textureIndex() || step.op!=TextureStep::sample ||
                        (step.direct() && !step.animatedPlacement))
                        throw std::invalid_argument("Animated texture layer needs an independent UV placement");
                    coordinate=pixels.native.expressions.placementSlot(size_t(&step-program.data()),
                                                                        pixels.native.factors.transforms.size());
                } else coordinate=detail::mapSampler(pixels,MaterialMap(field.textureIndex())).coordinate();
                if (coordinate>=layer.rest.transforms.size())
                    throw std::invalid_argument("Animated texture is missing its authored UV transform");
            }
            if (field.target==Target::Emission || field.target==Target::EmissiveStrength) {
                layer.light=field.reference;
                if (glm::vec3(layer.light)*layer.light.w!=layer.rest.emission) {
                    const auto power=layer.light.w>0 ? layer.light.w : 1.f;
                    layer.light=glm::vec4(layer.rest.emission/power,power);
                }
            }
            layer.channels.push_back({index,coordinate,field.target});
        });
        samples.reserve(count);
        table.reserve(table.size()+count);
        for (uint32_t actor=0;actor<controllers;++actor) {
            for (size_t i=0;i<slots.size();++i) {
                const auto& layer=layers[i];
                auto material=table[slots[i]];
                const auto uses=[&](Target target) {
                    return std::ranges::contains(layer.channels,target,&Channel::target);
                };
                const auto& pixels=*source[slots[i]].data;
                if (uses(Target::Transmission) && !material.transmission) {
                    auto film=standard::transmission(source[slots[i]].storage.slot,pixels.cutoff,pixels.blend);
                    film.emission=material.emission;
                    film.sampling=material.sampling;
                    film.frontOnly=material.frontOnly;
                    material=film;
                }
                material.animatedCutoff=uses(Target::AlphaCutoff);
                const auto& optics=pixels.native.factors.physical;
                if (material.transmission && (uses(Target::Thickness) || optics.surface[2]>0))
                    material.frontOnly=true;
                if (material.parameters.y==float(MaterialKind::opaque) && (optics.mask&MaterialOptics::diffuseBit))
                    material.diffuseTransmission=true;
                table.push_back(material);
                samples.push_back(layer.rest);
            }
        }
    }

    uint32_t resolve(uint32_t slot,uint32_t actor) const {
        const auto it=std::ranges::lower_bound(slots,slot);
        if (it==slots.end() || *it!=slot) return slot;
        return base+actor*uint32_t(slots.size())+uint32_t(it-slots.begin());
    }

    static void evaluate(MaterialPose& value,const Layer& layer,const animation::Pose& pose) {
        const auto& rest=layer.rest;
        value.factors=rest.factors;
        value.cutoff=rest.cutoff;
        std::ranges::copy(rest.transforms,value.transforms.begin());
        auto color=glm::vec3(layer.light);
        auto power=layer.light.w;
        auto& f=value.factors;
        for (const auto& channel:layer.channels) {
            const auto v=pose.parameter(channel.parameter);
            if (!v.influence) continue;
            const auto scalar=[&](float& x) { x=v.apply(x); };
            const auto rgb=[&](glm::vec4& x) { x=glm::vec4(v.apply(glm::vec3(x)),x.w); };
            switch (channel.target) {
            case Target::BaseColor:
            case Target::DiffuseFactor: f[0]=v.apply(f[0]); break;
            case Target::LinearColor: rgb(f[0]); break;
            case Target::BaseOpacity: f[0].a=v.apply(f[0]).a; break;
            case Target::Roughness: scalar(f[1].x); break;
            case Target::Metallic: scalar(f[1].y); break;
            case Target::SpecularFactor: rgb(f[1]); break;
            case Target::Glossiness: scalar(f[1].w); break;
            case Target::NormalScale: scalar(f[2].x); break;
            case Target::OcclusionStrength: scalar(f[2].y); break;
            case Target::Coat: scalar(f[2].z); break;
            case Target::CoatRoughness: scalar(f[2].w); break;
            case Target::CoatNormalScale: scalar(f[3].x); break;
            case Target::Transmission: scalar(f[3].y); break;
            case Target::Ior: scalar(f[3].z); break;
            case Target::SpecularColor: rgb(f[4]); break;
            case Target::SpecularWeight: scalar(f[4].w); break;
            case Target::AttenuationColor: rgb(f[5]); break;
            case Target::AttenuationDistance: scalar(f[5].w); break;
            case Target::SheenColor: rgb(f[6]); break;
            case Target::SheenRoughness: scalar(f[6].w); break;
            case Target::IridescenceIor: scalar(f[7].x); break;
            case Target::IridescenceMin: scalar(f[7].y); break;
            case Target::IridescenceMax: scalar(f[7].z); break;
            case Target::Iridescence: scalar(f[7].w); break;
            case Target::MultiscatterColor:
            case Target::DiffuseColor: rgb(f[8]); break;
            case Target::Retroreflection: scalar(f[MaterialPose::medium].y); break;
            case Target::ScatterAnisotropy: scalar(f[MaterialPose::medium].x); break;
            case Target::ScatterStrength:
            case Target::DiffuseTransmission: scalar(f[8].w); break;
            case Target::Anisotropy: scalar(f[9].x); break;
            case Target::AnisotropyAngle: scalar(f[9].y); break;
            case Target::Thickness: scalar(f[9].z); break;
            case Target::Dispersion: scalar(f[9].w); break;
            case Target::AlphaCutoff: scalar(value.cutoff); break;
            case Target::Emission: color=v.apply(color); break;
            case Target::EmissiveStrength: scalar(power); break;
            default: {
                auto& t=value.transforms.at(channel.coordinate);
                const auto vector=[&](std::array<float,2>& pair) {
                    const auto applied=v.apply(glm::vec2(pair[0],pair[1]));
                    pair={applied.x,applied.y};
                };
                switch (animation::Parameter{0,channel.target}.textureField()) {
                case Target::TextureOffset: vector(t.offset); break;
                case Target::TextureScale: vector(t.scale); break;
                case Target::TextureRotation: scalar(t.rotation); break;
                case Target::TextureBasis: t.basis=v.apply(t.matrix()); break;
                default: throw std::logic_error("Unknown animated material socket");
                }
            }
            }
        }
        value.emission=color*power;
    }

    void sample(size_t actor,const animation::Pose& pose) {
        for (size_t i=0;i<layers.size();++i)
            evaluate(samples[actor*layers.size()+i],layers[i],pose);
    }
};

} // namespace cosmic::content
