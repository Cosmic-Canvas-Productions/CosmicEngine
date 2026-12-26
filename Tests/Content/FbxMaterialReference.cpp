#include <Content/CharacterView.hpp>
#include <Content/LevelAssets.hpp>
#include <Content/Character.hpp>
#include <Content/MaterialSampling.h>
#include <Renderer/Vulkan/NativeTextures.hpp>
#include <ufbx.h>
#include <bit>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <fstream>
#include <memory>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string_view>
#include <vector>
#include <algorithm>
#include <cmath>

namespace {
namespace cc=cosmic::content;
namespace ca=cosmic::animation;
namespace fs=std::filesystem;
using Scene=std::unique_ptr<ufbx_scene,decltype(&ufbx_free_scene)>;
Scene reference(const fs::path& path) {
    std::ifstream file(path,std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(file),{}};
    ufbx_load_opts options{};
    options.target_unit_meters=1;
    options.target_axes=ufbx_axes_right_handed_y_up;
    options.use_blender_pbr_material=true;
    Scene result(ufbx_load_memory(bytes.data(),bytes.size(),&options,nullptr),ufbx_free_scene);
    if (!result || !result->anim_stacks.count || result->materials.count!=1)
        throw std::runtime_error("Missing source material or animation");
    return result;
}
struct Report {
    size_t checks{},failures{};
    double peak{};
    void compare(double a,double b,const char* field,double seconds) {
        ++checks;
        const double difference=std::abs(a-b);
        peak=std::max(peak,difference);
        if (!(difference<=2e-6*std::max(1.,std::abs(b)))) {
            if (++failures<16) std::cerr<<std::setprecision(9)<<field<<" t="<<seconds<<" got="<<a<<" wanted="<<b<<"\n";
        }
    }
};
// Inspect the actual upload directory without submitting GPU work. A
// static draw uses the complete rest matrix. An actor reads its own
// transform rows followed by the independent per-leaf affine.
void verifyLayerRows(const cosmic::NativeTextures& textures,uint32_t slot,const cosmic::MaterialPose& pose) {
    const auto& layer=textures.layers.at(slot);
    const auto& program=layer.expressions;
    const cosmic::vk::NativeTexturePlan upload(textures,uint32_t(textures.layers.size()),128,1u<<27);
    const auto& rows=upload.directory;
    const auto tagged=rows.at(slot*upload.layerRows).x;
    const auto start=tagged&0x7fffffffu;
    if (!(tagged>>31) || rows.at(start).x!=program.steps.size())
        throw std::runtime_error("Missing native color program");
    const auto matrix=[&](uint32_t at,const auto& expected) {
        for (int i=0;i<6;++i)
            if (std::bit_cast<float>(rows.at(at+i/3)[i%3])!=expected[i])
                throw std::runtime_error("Incorrect native texture placement matrix");
    };
    auto next=uint32_t(layer.factors.transforms.size());
    for (size_t i=0;i<program.steps.size();++i) {
        const auto& step=program.steps[i];
        if (step.op!=cosmic::TextureStep::sample) continue;
        const auto& encoded=rows.at(start+1+i);
        if (encoded.z!=step.sampler.bits || bool(encoded.w)!=(step.transformed() || step.animatedPlacement))
            throw std::runtime_error("Incorrect native texture sample");
        if (!encoded.w) continue;
        matrix(encoded.w,step.restAffine());
        const auto address=rows.at(encoded.w).w;
        if (address!=(step.animatedPlacement ? ++next : 0u))
            throw std::runtime_error("Incorrect native texture pose address");
        if (address) {
            if (pose.transforms.at(address-1).source!=step.vertexStream())
                throw std::runtime_error("Native pose selected another UV stream");
            matrix(encoded.w+2,step.affine);
        }
    }
    if (next!=pose.transforms.size() || upload.poseTransforms.at(slot)!=next)
        throw std::runtime_error("Inconsistent texture pose count");
}

void verify(const ufbx_scene& source,const cc::Character& asset,Report& report,std::string_view policy,
            uint32_t clip) {
    const bool directLayer=policy=="direct";
    const auto matte=directLayer ? std::string_view{} : policy;
    if (asset.rig().clips().size()!=source.anim_stacks.count || asset.parts().size()!=1)
        throw std::runtime_error("Missing source or clip");
    cc::CharacterView view(asset);
    view.add();
    const auto* take=source.anim_stacks.data[clip]->anim;
    const auto duration=take->time_end-take->time_begin;
    // ufbx 0.23.0 collapses the transform of a UV-swapped texture.
    // Evaluate the control placement independently with that one flag
    // overridden. Exchange the source card's coordinates at the vertices
    // according to the actual evaluated property, including at rest.
    const auto path=[](const ufbx_texture* texture,size_t branch) {
        std::vector<const ufbx_texture*> placements;
        for (;;) {
            if (!texture || placements.size()>256) throw std::runtime_error("Invalid source texture stack");
            placements.push_back(texture);
            if (texture->type==UFBX_TEXTURE_FILE) return placements;
            if (texture->type!=UFBX_TEXTURE_LAYERED || branch>=texture->layers.count)
                throw std::runtime_error("Missing nested source texture");
            texture=texture->layers.data[branch].texture;
            branch=0;
        }
    };
    const auto& author=*source.materials.data[0];
    const bool blender=author.shader_type==UFBX_SHADER_BLENDER_PHONG;
    const bool separate=matte=="separate" || matte=="separate-opaque";
    const bool bare=matte=="bare";
    const bool scalarAlpha=bare || matte=="scalar" || matte=="scalar-opaque";
    if (blender!=!matte.empty() || (blender && !separate && !scalarAlpha && matte!="opaque" && matte!="shared"))
        throw std::runtime_error("Unexpected source shader or matte fixture");
    const auto* root=author.pbr.base_color.texture;
    const auto operands=!root ? 0 : root->type==UFBX_TEXTURE_LAYERED ? root->layers.count : 1;
    if (bare!=!operands) throw std::runtime_error("Unexpected source placement count");
    // Enumerate the actual take connections independently of the
    // importer's shader map. Blender's reduced PBR view omits several
    // numeric Phong controls even when a take supplies explicit keys.
    const auto keyed=[&](const char* property) {
        return std::ranges::any_of(source.anim_layers,[&](const ufbx_anim_layer* layer) {
            return ufbx_find_anim_prop(layer,&author.element,property)!=nullptr;
        });
    };
    const bool diffuseKeys=keyed("DiffuseColor"),weightKeys=keyed("DiffuseFactor");
    const bool opacityKeys=keyed("TransparencyFactor");
    const bool specularKeys=keyed("SpecularColor"),reflectivityKeys=keyed("SpecularFactor");
    const bool hasReflection=blender && (specularKeys || reflectivityKeys);
    std::set<const ufbx_texture*> inputs;
    std::vector<bool> animatedUV(operands);
    for (size_t branch=0;branch<operands;++branch) {
        const auto stages=path(root,branch);
        for (const auto* placement:stages) inputs.insert(placement);
        animatedUV[branch]=std::ranges::any_of(stages,[](const auto* t){return t->props.num_animated>0;});
    }
    // The opacity fixtures connect a second sampler to the same
    // embedded video. It can start at exactly the same UV as the color.
    const auto mask=[](const ufbx_material& m) {
        if (m.shader_type==UFBX_SHADER_BLENDER_PHONG && m.pbr.opacity.texture) return m.pbr.opacity.texture;
        return m.fbx.transparency_color.texture ? m.fbx.transparency_color.texture :
                                                  m.fbx.transparency_factor.texture;
    };
    if (blender && bool(mask(author))==scalarAlpha)
        throw std::runtime_error("Unexpected Blender source matte connection");
    if (const auto* t=mask(author)) inputs.insert(t);
    if (hasReflection) {
        if (const auto* t=author.fbx.specular_color.texture) inputs.insert(t);
        if (const auto* t=author.fbx.specular_factor.texture) inputs.insert(t);
    }
    const auto control=[&](bool animated) {
        std::vector<uint32_t> layers;
        if (animated) for (const auto* layer:take->layers) layers.push_back(layer->typed_id);
        std::vector<ufbx_prop_override_desc> controls;
        for (const auto* tex:inputs) {
            auto& overrideSwap=controls.emplace_back();
            overrideSwap.element_id=tex->element_id;
            overrideSwap.prop_name={"UVSwap",6};
        }
        ufbx_anim_opts options{};
        options.layer_ids={layers.data(),layers.size()};
        options.prop_overrides={controls.data(),controls.size()};
        return std::unique_ptr<ufbx_anim,decltype(&ufbx_free_anim)>(
            ufbx_create_anim(&source,&options,nullptr),ufbx_free_anim);
    };
    const auto unanimated=control(false),animated=control(true);
    if (!unanimated || !animated) throw std::runtime_error("Missing UV reference controls");
    auto& scene=view.target();
    if (scene.materialPoses().size()!=1 || view.posedMaterials().size()!=1) throw std::runtime_error("Missing mutable inputs");
    const auto& pixels=*asset.library()->materials()[view.posedMaterials()[0]].data;
    if (directLayer) {
        const auto& first=pixels.native.expressions.steps.at(1);
        if (!first.direct() || !first.animatedPlacement)
            throw std::runtime_error("Missing direct keyed texture placement");
    }
    // Socket ownership survives a later replacement of an initially
    // opaque albedo with a file whose alpha varies.
    const bool rgbOnly=!bare && (separate || scalarAlpha);
    if (pixels.native.expressions.baseColorRGBOnly!=rgbOnly)
        throw std::runtime_error("Incorrect handling of the base texture's independent alpha");
    if (blender) {
        const auto& opacity=pixels.native.maps.at(size_t(cosmic::MaterialMap::Opacity));
        const bool blended=opacityKeys || (matte!="opaque" && matte!="scalar-opaque");
        if (bool(opacity.encoded.size())!=separate || pixels.blend!=blended)
            throw std::runtime_error("Lost or duplicated a Blender alpha input");
        const auto slot=asset.library()->materials()[view.posedMaterials()[0]].storage.slot;
        const auto textures=view.geometry().nativeTextures;
        if (!textures) throw std::runtime_error("Missing native Blender material");
        const cosmic::vk::NativeTexturePlan upload(*textures,uint32_t(textures->layers.size()),128,1u<<27);
        const auto flags=upload.directory.at(slot*upload.layerRows+3).z;
        if (bool(flags&(1u<<13))!=rgbOnly || bool(flags&2u)!=blended)
            throw std::runtime_error("Incorrect native alpha sampling flags");
        if (rgbOnly) {
            const auto alpha=uint8_t(std::lround(255*((scalarAlpha || opacityKeys) ? author.pbr.opacity.value_real : 1.)));
            if (pixels.color.empty()) throw std::runtime_error("Missing working color");
            for (size_t i=3;i<pixels.color.size();i+=4)
                if (pixels.color[i]!=alpha) throw std::runtime_error("Working color multiplied by unbound alpha");
        }
        if (bool(pixels.native.factors.physical.mask&cosmic::MaterialOptics::absoluteSpecular)!=hasReflection)
            throw std::runtime_error("Unexpected Blender reflection model");
        if (hasReflection) {
            const auto checkMap=[&](const ufbx_material_map& map,cosmic::MaterialMap socket) {
                if (bool(map.texture)!=!pixels.native.maps.at(size_t(socket)).encoded.empty())
                    throw std::runtime_error("Lost a Blender reflection texture");
            };
            checkMap(author.fbx.specular_color,cosmic::MaterialMap::SpecularColor);
            checkMap(author.fbx.specular_factor,cosmic::MaterialMap::Specular);
        }
    }
    if (operands>1) {
        const auto& layer=asset.library()->materials()[view.posedMaterials()[0]];
        const auto textures=view.geometry().nativeTextures;
        if (!textures) throw std::runtime_error("Missing layered material directory");
        verifyLayerRows(*textures,layer.storage.slot,scene.materialPoses().front());
    }
    // Coprime with the source key intervals. Check the original rest
    // state, the animated endpoints and interior, then return to rest.
    for (int j=-1;j<=608;++j) {
        const bool rest=j<0 || j>607;
        const double time=duration*double(std::clamp(j,0,607))/607.;
        Scene state(ufbx_evaluate_scene(&source,take,take->time_begin+time,nullptr,nullptr),ufbx_free_scene);
        if (!state) throw std::runtime_error("Reference evaluation failed");
        const auto& m=*(rest ? source.materials.data[0] : state->materials.data[0]);
        if (rest) view.sample({});
        else view.sample({clip,time,ca::Wrap::Clamp});
        const auto& pose=scene.materialPoses()[0];
        const auto& f=pose.factors;
        for (int c=0;c<3;++c) {
            // A linked image replaces an unkeyed Principled default.
            // Numeric curves retain their original property clocks.
            const auto diffuse=blender && root && !diffuseKeys ? 1. : m.pbr.base_color.value_vec3.v[c];
            const auto gain=blender && (diffuseKeys || weightKeys) ? m.fbx.diffuse_factor.value_real :
                                                                     m.pbr.base_factor.value_real;
            report.compare(f[0][c],diffuse*gain,"diffuse",time);
            if (hasReflection) {
                const auto& tint=m.fbx.specular_color;
                const auto& factor=m.fbx.specular_factor;
                const auto color=!tint.has_value || (tint.texture && !specularKeys) ? 1. : tint.value_vec3.v[c];
                const auto scale=!factor.has_value || (factor.texture && !reflectivityKeys) ? 1. : factor.value_real;
                report.compare(f[4][c]*f[4].w,color*scale,"specular reflectance",time);
            }
            report.compare(pose.emission[c],m.pbr.emission_color.value_vec3.v[c]*m.pbr.emission_factor.value_real,"emission",time);
        }
        const auto& p=m.pbr;
        const auto opacity=p.opacity.has_value ? p.opacity.value_real : 1-m.fbx.transparency_factor.value_real;
        auto coverage=f[0].a;
        if (mask(m) && (!blender || separate))
            coverage*=pixels.native.factors.scalarBindings.at(
                size_t(cosmic::MaterialMap::Opacity)-size_t(cosmic::MaterialMap::Roughness)).scale;
        report.compare(coverage,blender && !scalarAlpha && !opacityKeys ? 1. : opacity,"opacity",time);
        if (m.shader_type==UFBX_SHADER_FBX_PHONG) {
            const bool absolute=pixels.native.factors.physical.mask&cosmic::MaterialOptics::absoluteSpecular;
            for (int c=0;c<3;++c)
                report.compare(absolute ? f[4][c]*f[4].w : f[1][c],
                               m.fbx.specular_color.value_vec3.v[c]*m.fbx.specular_factor.value_real,"specular",time);
            const auto power=m.fbx.specular_exponent.value_real;
            report.compare(absolute ? f[1].x : 1-f[1].w,std::pow(2./(power+2),.25),"roughness",time);
        } else if (m.features.pbr.enabled) {
            const auto scalar=[&](float value,const ufbx_material_map& map,const char* name) {
                if (map.has_value) report.compare(value,map.value_real,name,time);
            };
            const bool gloss=m.shader_type==UFBX_SHADER_3DS_MAX_PBR_SPEC_GLOSS;
            if (gloss) {
                const auto& feature=m.features.roughness_as_glossiness;
                const auto raw=feature.enabled ? p.glossiness.value_real : p.roughness.value_real;
                report.compare(f[1].w,feature.is_explicit && !feature.enabled ? 1-raw : raw,"glossiness",time);
            } else {
                report.compare(f[1].x,p.roughness.value_real,"roughness",time);
                scalar(f[1].y,p.metalness,"metallic");
                scalar(f[4].w,p.specular_factor,"specular weight");
            }
            for (int c=0;c<3;++c) {
                if (p.specular_color.has_value)
                    report.compare(f[gloss ? 1 : 4][c],p.specular_color.value_vec3.v[c],"specular tint",time);
                if (p.sheen_color.has_value)
                    report.compare(f[6][c],p.sheen_color.value_vec3.v[c]*p.sheen_factor.value_real,"sheen tint",time);
            }
            scalar(f[2].z,p.coat_factor,"coat");
            if (p.coat_roughness.has_value || p.coat_glossiness.has_value)
                report.compare(f[2].w,p.coat_roughness.value_real,"coat roughness",time);
            scalar(f[3].y,p.transmission_factor,"transmission");
            scalar(f[3].z,p.specular_ior,"ior");
            scalar(f[6].w,p.sheen_roughness,"sheen roughness");
            scalar(f[7].x,p.thin_film_ior,"film ior");
            scalar(f[7].w,p.thin_film_factor,"film weight");
            if (p.thin_film_thickness.has_value) {
                const auto unit=m.shader_type==UFBX_SHADER_OPENPBR_MATERIAL ? 1000. : 1.;
                const auto thickness=unit*p.thin_film_thickness.value_real;
                report.compare(f[7].y,thickness,"film minimum",time);
                report.compare(f[7].z,thickness,"film maximum",time);
            }
            if (p.specular_anisotropy.has_value || p.specular_rotation.has_value) {
                const auto amount=p.specular_anisotropy.value_real;
                report.compare(f[9].x,std::abs(amount),"anisotropy",time);
                const auto angle=2*std::numbers::pi*p.specular_rotation.value_real;
                report.compare(f[9].y,angle+(amount<0 ? std::numbers::pi/2 : 0),"anisotropy angle",time);
            }
        }
        // The card was authored with UV == XY. Read the actual engine
        // vertex stream and pose, including any factored rest rotation.
        Scene unswapped(nullptr,ufbx_free_scene);
        const auto inspect=[&](const ufbx_texture* tex,cosmic::MaterialMap socket,size_t branch) {
            if (!tex) throw std::runtime_error("Lost source texture");
            uint32_t coordinate=cc::detail::mapSampler(pixels,socket).coordinate();
            cosmic::TextureStep extra;
            if (branch) {
                const auto& steps=pixels.native.expressions.steps;
                // This fixture uses a flat sequence of two-input blends.
                if (steps.size()!=2*operands-1) throw std::runtime_error("Lost texture layer");
                extra=steps[2*branch-1];
                if (extra.target!=uint32_t(socket) || extra.op!=cosmic::TextureStep::sample)
                    throw std::runtime_error("Missing secondary texture sampler");
                coordinate=pixels.native.expressions.placementSlot(2*branch-1,pixels.native.factors.transforms.size());
            }
            // Static image placements can live directly in the vertex
            // stream. An animated file can have its own placement even
            // when the sampler addresses the mesh's UV stream directly.
            const bool local=coordinate!=UINT32_MAX && !pose.transforms.empty();
            const bool animatedInput=socket==cosmic::MaterialMap::Color ? animatedUV[branch] : tex->props.num_animated>0;
            if (local ? coordinate>=pose.transforms.size() : animatedInput)
                throw std::runtime_error("Missing animated UV transform");
            const auto stages=path(tex,branch);
            const auto exchange=[](const ufbx_texture* t){return ufbx_find_int(&t->props,"UVSwap",0)!=0;};
            if (std::ranges::any_of(stages,exchange)) {
                if (!unswapped)
                    unswapped.reset(ufbx_evaluate_scene(&source,rest ? unanimated.get() : animated.get(),
                                                       take->time_begin+time,nullptr,nullptr));
                if (!unswapped) throw std::runtime_error("Failed to evaluate UV control");
                const auto& original=*unswapped->materials.data[0];
                switch (socket) {
                case cosmic::MaterialMap::Opacity: tex=mask(original); break;
                case cosmic::MaterialMap::Specular: tex=original.fbx.specular_factor.texture; break;
                case cosmic::MaterialMap::SpecularColor: tex=original.fbx.specular_color.texture; break;
                default: tex=original.pbr.base_color.texture; break;
                }
            }
            const auto placements=path(tex,branch);
            if (placements.size()!=stages.size() || std::ranges::any_of(placements,exchange))
                throw std::runtime_error("Unexpected UV control stack");
            const cosmic::MaterialPose::Transform direct(cosmic::TextureTransform{
                extra.direct() ? extra.vertexStream() : coordinate});
            const auto& xf=local ? pose.transforms[coordinate] : direct;
            if (extra.direct() && xf.source!=extra.vertexStream())
                throw std::runtime_error("Animated texture changed its source stream");
            const auto basis=xf.matrix();
            const auto geo=view.geometry();
            const auto stride=geo.additionalUV.size()/3;
            if (geo.vertices.size()!=3 || stride*3!=geo.additionalUV.size() || xf.source>=stride+2)
                throw std::runtime_error("Unexpected vertex layout");
            for (const auto& vertex:geo.vertices) {
                double u=vertex.position.x,v=vertex.position.y;
                for (size_t i=0;i<placements.size();++i) {
                    if (exchange(stages[i])) std::swap(u,v);
                    const auto& now=placements[i]->uv_to_texture;
                    const auto next=now.m00*u+now.m01*v+now.m03;
                    v=now.m10*u+now.m11*v+now.m13;
                    u=next;
                }
                const auto index=size_t(&vertex-geo.vertices.data());
                const auto uv=xf.source==0 ? vertex.uv : xf.source==1 ? vertex.uv1 :
                              geo.additionalUV[index*stride+xf.source-2];
                const auto x=uv.x*basis.x+uv.y*basis.y+xf.offset[0];
                const auto y=uv.x*basis.z+uv.y*basis.w+xf.offset[1];
                const auto& a=extra.affine;
                report.compare(a[0]*x+a[1]*y+a[2],u,"u",time);
                report.compare(a[3]*x+a[4]*y+a[5],1-v,"v",time);
                if (rest && extra.animatedPlacement) {
                    const auto combined=extra.restAffine();
                    report.compare(combined[0]*uv.x+combined[1]*uv.y+combined[2],u,"rest U",time);
                    report.compare(combined[3]*uv.x+combined[4]*uv.y+combined[5],1-v,"rest V",time);
                }
            }
        };
        for (size_t branch=0;branch<operands;++branch)
            inspect(m.pbr.base_color.texture,cosmic::MaterialMap::Color,branch);
        if (hasReflection) {
            if (const auto* t=m.fbx.specular_color.texture) inspect(t,cosmic::MaterialMap::SpecularColor,0);
            if (const auto* t=m.fbx.specular_factor.texture) inspect(t,cosmic::MaterialMap::Specular,0);
        }
        if (const auto* t=mask(m); t && (!blender || separate)) {
            const auto& scalar=pixels.native.factors.scalarBindings.at(
                size_t(cosmic::MaterialMap::Opacity)-size_t(cosmic::MaterialMap::Roughness));
            const auto* channel=ufbx_find_prop(&t->props,"imfchan");
            auto selected=channel ? std::string_view(channel->value_str.data,channel->value_str.length) :
                                    (blender ? "a" : "l");
            if (selected=="m") selected="a";
            if (scalar.invert==blender || selected.size()!=1 || scalar.channel!=std::string_view("rgbal").find(selected))
                throw std::runtime_error("Lost opacity polarity or scalar channel");
            inspect(t,cosmic::MaterialMap::Opacity,0);
        }
    }
    if (source.anim_stacks.count>1) {
        // A missing component in either take contributes its authored
        // rest value. The alpha-only fallback must leave linear RGB alone.
        const ca::Time a{clip,duration*.37},b{clip ? 0u : 1u,duration*.61};
        view.sample(a);
        const auto first=scene.materialPoses()[0].factors;
        view.sample(b);
        const auto second=scene.materialPoses()[0].factors;
        constexpr float mix=.375f;
        view.sample(a,b,mix);
        for (auto index:{0,4}) for (int c=0;c<4;++c)
            report.compare(scene.materialPoses()[0].factors[index][c],
                           first[index][c]*(1-mix)+second[index][c]*mix,"blend",a.seconds);
    }
}
} // namespace

int main(int argc,char** argv) try {
    if (argc!=4 && argc!=5) throw std::runtime_error("Expected FBX, project, a fresh pack path and optional input policy");
    const std::string_view policy=argc==5 ? argv[4] : "";
    const auto scene=reference(argv[1]);
    const auto project=fs::path(argv[2]);
    const auto recipe=project/"Game.library.json";
    const auto actor=cc::Character::fromLibrary(cc::Loader(1).open(recipe));
    if (!actor) throw std::runtime_error("No motion");
    Report report;
    const auto editable=cc::Character::openEditable(recipe,actor->motionBytes(),1);
    const auto packed=fs::path(argv[3]);
    actor->saveNew(packed);
    const auto read=cc::Character::openPacked(packed);
    for (uint32_t clip=0;clip<scene->anim_stacks.count;++clip) {
        verify(*scene,*actor,report,policy,clip);
        verify(*scene,*editable,report,policy,clip);
        if (read->clipDigest(clip)!=actor->clipDigest(clip)) throw std::runtime_error("Clip identity changed");
        verify(*scene,*read,report,policy,clip);
    }
    std::cout<<argv[1]<<" scalar comparisons "<<report.checks<<" failures "<<report.failures
             <<" largest error "<<report.peak<<"\n";
    return report.failures!=0;
} catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
