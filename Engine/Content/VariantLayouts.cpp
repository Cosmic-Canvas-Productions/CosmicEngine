#include "GltfReader.h"
#include "MaterialUV.h"
#include <numeric>

namespace cosmic::content::detail {
namespace {
// A variant may sample the same primitive with a different UV set or
// transform. Retain all of those coordinates in the common vertex stream.
// Assign one stable slot to each material input across every mesh on which
// it may be selected. Unrelated primitives never need each other's UVs.
using Layout=std::vector<Mapping>;
using Slots=std::array<uint32_t,maxTextureCoordinates>;

void remapSamplers(Paint& paint,const Slots& slots) {
    auto remap=[&](TextureSampler& sampler) {
        const auto slot=slots.at(sampler.coordinate());
        sampler.bits=(sampler.bits&~TextureSampler::coordinateMask)|(slot<<8);
    };
    for (auto* image:{&paint.base,&paint.surface,&paint.normal,&paint.emissive,&paint.occlusion,
                      &paint.coat,&paint.coatRoughness,&paint.coatNormal,&paint.transmission})
        if (image->storage!=Image::Storage::None) remap(image->sampler);
    // Specular-glossiness preserves the sampler of the nonconstant half
    // even when one member of a pair has no image of its own.
    if (paint.specGloss) {
        if (paint.base.storage==Image::Storage::None) paint.base.sampler=paint.surface.sampler;
        if (paint.surface.storage==Image::Storage::None) paint.surface.sampler=paint.base.sampler;
    }
    paint.film.strengthMap=paint.coat.sampler;
    paint.film.roughnessMap=paint.coatRoughness.sampler;
    paint.film.normalMap=paint.coatNormal.sampler;
    paint.film.transmissionMap=paint.transmission.sampler;
    for (size_t i=0;i<scalarMapCount;++i) {
        auto& image=paint.scalarMaps[i];
        if (image.storage==Image::Storage::None) continue;
        remap(image.sampler);
        paint.scalarBindings[i].sampler=image.sampler;
    }
    for (size_t i=0;i<physicalMapCount;++i) {
        auto& image=paint.physicalMaps[i];
        if (image.storage==Image::Storage::None) continue;
        remap(image.sampler);
        paint.physical.samplers[i]=image.sampler;
    }
    size_t input{};
    for (auto& step:paint.expressions.steps) if (step.op==TextureStep::sample) {
        auto& image=paint.expressionMaps.at(input++);
        if (step.direct()) continue;
        remap(image.sampler);
        step.sampler=image.sampler;
    }
}

using Uses=std::vector<Layout*>;

std::array<bool,maxTextureCoordinates> primaryCoordinates(const Paint& paint) {
    std::array<bool,maxTextureCoordinates> primary{};
    const auto mark=[&](const Image& image) {
        if (image.storage!=Image::Storage::None) primary.at(image.sampler.coordinate())=true;
    };
    for (const auto* image:{&paint.base,&paint.surface,&paint.normal,&paint.emissive,&paint.occlusion,
                            &paint.coat,&paint.coatRoughness,&paint.coatNormal,&paint.transmission})
        mark(*image);
    for (const auto& image:paint.scalarMaps) mark(image);
    return primary;
}

bool bakeCoordinates(const Paint& paint,const Uses& uses,Slots& slots) {
    if (!paint.mapping || uses.empty()) return true;
    // There is one local sampler slot per map. Use source accessors
    // for the entire connected group if any file input directly names one.
    if (paint.additional.size()+2>maxTextureCoordinates ||
        std::ranges::any_of(paint.expressions.steps,&TextureStep::direct)) return false;
    const auto primary=primaryCoordinates(paint);
    const auto install=[&](size_t original,const Mapping& mapping) {
        const auto limit=primary.at(original) ? baseMapCount : maxTextureCoordinates;
        // Prefer reusing an existing identical mapping to allocating a
        // new lane. Ties are resolved by slot number, never pointer order.
        uint32_t best=limit;
        size_t matches{};
        for (uint32_t slot=0;slot<limit;++slot) {
            size_t shared{};
            bool compatible=true;
            for (const auto* layout:uses) {
                if (slot>=layout->size() || (*layout)[slot].texcoord<0) continue;
                if ((*layout)[slot]!=mapping) { compatible=false; break; }
                ++shared;
            }
            if (compatible && (best==limit || matches<shared)) {
                best=slot;
                matches=shared;
                if (matches==uses.size()) break;
            }
        }
        if (best==limit) return false;
        slots.at(original)=best;
        for (auto* layout:uses) {
            if (layout->size()<=best) layout->resize(size_t(best)+1,Mapping{-1});
            (*layout)[best]=mapping;
        }
        return true;
    };
    if (!install(0,*paint.mapping)) return false;
    if (paint.secondary && !install(1,*paint.secondary)) return false;
    for (size_t i=0;i<paint.additional.size();++i)
        if (!install(2+i,paint.additional[i])) return false;
    return true;
}

// A variant family can have arbitrarily many transforms of the same
// accessor. Store that accessor once, and let each selected material
// reference it with its own local affine transform. Distinct accessors
// may share a lane on disjoint primitives. Input order is deterministic.
void sourceCoordinates(std::span<const size_t> group,std::span<Paint> paints,
                       const std::vector<Uses>& uses,std::stop_token stop) {
    struct Reference { size_t material,local; };
    std::map<int,std::vector<Reference>> sets;
    std::unordered_map<Layout*,uint32_t> nextFree;
    for (auto index:group) {
        auto& paint=paints[index];
        for (auto* layout:uses[index]) {
            layout->clear();
            nextFree.try_emplace(layout,0u);
        }
        if (!paint.mapping) continue;
        const auto append=[&](const Mapping& mapping) {
            sets[mapping.texcoord].push_back({index,paint.transforms.size()});
            paint.transforms.push_back({0,{mapping.offset.x,mapping.offset.y},
                                          {mapping.scale.x,mapping.scale.y},mapping.rotation});
        };
        append(*paint.mapping);
        if (paint.secondary) append(*paint.secondary);
        for (const auto& mapping:paint.additional) append(mapping);
    }
    for (const auto& [set,refs]:sets) {
        checkStop(stop);
        // Select the lowest free slot usable everywhere this set is
        // sampled. Advancing each layout's cursor avoids rescanning
        // complete prefixes on meshes with many authored UV sets.
        uint32_t slot{};
        for (const auto& ref:refs) for (auto* layout:uses[ref.material])
            slot=std::max(slot,nextFree.at(layout));
        for (;;) {
            const auto prior=slot;
            for (const auto& ref:refs) for (const auto* layout:uses[ref.material])
                while (slot<layout->size() && (*layout)[slot].texcoord>=0) ++slot;
            if (prior==slot) break;
        }
        require(slot<maxVertexTextureCoordinates,"Too many distinct UV sets on a primitive");
        for (const auto& ref:refs) {
            paints[ref.material].transforms[ref.local].source=slot;
            for (auto* layout:uses[ref.material]) {
                if (layout->size()<=slot) layout->resize(size_t(slot)+1,Mapping{-1});
                (*layout)[slot]=Mapping{set};
                auto& first=nextFree.at(layout);
                while (first<layout->size() && (*layout)[first].texcoord>=0) ++first;
            }
        }
    }
    for (auto index:group) {
        auto& paint=paints[index];
        for (auto& step:paint.expressions.steps) if (step.direct())
            bindVertexStream(step,paint.transforms.at(step.vertexStream()));
        if (paint.transforms.size()>maxTextureCoordinates) paint.transforms.resize(maxTextureCoordinates);
        simplifyCoordinates(paint);
    }
}
} // namespace

void simplifyCoordinates(Paint& paint) {
    if (paint.animatedCoordinates || paint.transforms.empty()) return;
    const auto primary=primaryCoordinates(paint);
    Slots slots{};
    for (size_t i=0;i<paint.transforms.size();++i) {
        const auto& t=paint.transforms[i];
        if (t.source>=(primary[i] ? baseMapCount : maxTextureCoordinates) ||
            t!=TextureTransform{t.source}) return;
        slots[i]=t.source;
    }
    remapSamplers(paint,slots);
    paint.transforms.clear();
}

VariantLayouts::VariantLayouts(std::span<const cgltf_mesh* const> meshes,const SelectedMaterials& selected,
                               std::span<Paint> paints,std::stop_token stop) {
    if (meshes.empty()) return;
    std::vector<Uses> uses(paints.size());
    std::vector<bool> involved(paints.size());
    for (size_t i=0;i<paints.size();++i) involved[i]=paints[i].animatedCoordinates;
    // Variant sets can overlap. A material must use the same coordinate
    // policy wherever it appears, including non-variant default slots.
    std::vector<size_t> parent(paints.size());
    std::iota(parent.begin(),parent.end(),size_t{});
    const auto root=[&](size_t i) {
        while (parent[i]!=i) { parent[i]=parent[parent[i]]; i=parent[i]; }
        return i;
    };
    // Each selected source mesh can represent several animated placements.
    // Only its primitive declarations determine the coordinate requirements.
    for (const auto* mesh:meshes)
        for (const auto& p:std::span(mesh->primitives,mesh->primitives_count)) {
            if (!p.mappings_count) continue;
            const auto base=selected.find(p.material);
            require(base!=selected.end(),"Missing base material for named variants");
            involved[base->second]=true;
            for (const auto& mapping:std::span(p.mappings,p.mappings_count)) {
                if (const auto target=selected.find(mapping.material);target!=selected.end()) {
                    involved[target->second]=true;
                    parent[root(target->second)]=root(base->second);
                }
            }
        }
    for (const auto* mesh:meshes)
        for (const auto& p:std::span(mesh->primitives,mesh->primitives_count)) {
            checkStop(stop);
            const auto base=selected.find(p.material);
            if (base==selected.end() || !involved[base->second]) continue;
            auto [entry,fresh]=coordinates.try_emplace(&p);
            if (!fresh) continue;
            auto* layout=&entry->second;
            uses[base->second].push_back(layout);
            for (const auto& mapping:std::span(p.mappings,p.mappings_count)) {
                const auto target=selected.find(mapping.material);
                if (target==selected.end()) continue; // An explicit legacy subset.
                auto& bindings=uses[target->second];
                if (bindings.empty() || bindings.back()!=layout) bindings.push_back(layout);
            }
        }
    std::vector<std::vector<size_t>> groups(paints.size());
    std::vector<Slots> slots(paints.size());
    for (size_t i=0;i<paints.size();++i)
        if (involved[i]) groups[root(i)].push_back(i);
    for (const auto& group:groups) {
        if (group.empty()) continue;
        const auto fits=[&](size_t i) {
            checkStop(stop);
            return !paints[i].animatedCoordinates && bakeCoordinates(paints[i],uses[i],slots[i]);
        };
        if (std::ranges::all_of(group,fits)) {
            for (auto i:group) remapSamplers(paints[i],slots[i]);
        } else sourceCoordinates(group,paints,uses,stop);
    }
    for (auto& [part,layout]:coordinates) {
        if (layout.empty()) continue;
        // A shared material may be the only mapped surface on this part
        // but use a higher slot elsewhere. Fill unused lanes from a set
        // this primitive actually declares, with no synthetic dependency.
        const auto first=std::ranges::find_if(layout,[](const auto& m){return m.texcoord>=0;});
        for (auto& mapping:layout) if (mapping.texcoord<0) mapping=*first;
    }
}

void VariantLayouts::apply(Builder& output,const cgltf_data& data,const Source& source,
                           const Selection& item,const SelectedMaterials& selected,std::span<Part> parts) const {
    if (coordinates.empty()) return;
    std::map<uint32_t,scene::MaterialVariant> variants;
    for (size_t i=0;i<parts.size();++i) {
        auto& part=parts[i];
        const auto pos=coordinates.find(part.primitive);
        if (pos==coordinates.end()) continue;
        const auto& layout=pos->second;
        // Local transforms may collapse several paint inputs to one UV
        // stream. Discard the original per-paint baked layout in full.
        part.mapping.reset();
        part.secondary.reset();
        part.additional={};
        if (!layout.empty()) part.mapping=layout[0];
        if (layout.size()>1) part.secondary=layout[1];
        if (layout.size()>2) part.additional=std::span(layout).subspan(2);
        for (const auto& mapping:std::span(part.primitive->mappings,part.primitive->mappings_count)) {
            const auto mapped=selected.find(mapping.material);
            if (mapped==selected.end()) continue;
            require(mapping.variant<data.variants_count,"Missing named material variant");
            const auto index=uint32_t(mapping.variant);
            auto [entry,fresh]=variants.try_emplace(index);
            auto& variant=entry->second;
            if (fresh) {
                variant.index=index;
                variant.name=data.variants[index].name;
            }
            variant.choices.push_back({uint32_t(i),item.materials[i],source.materials[mapped->second].id});
        }
    }
    if (!variants.empty()) {
        auto& target=output.variants[item.id];
        target.group=source.meshes.front().id;
        for (auto& [index,variant]:variants) target.entries.push_back(std::move(variant));
    }
}

} // namespace cosmic::content::detail
