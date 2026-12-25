#include "SkinDecode.h"
#include "OrderedSkinValidation.h"
#include "PackIO.h"
#include "LevelAssets.hpp"

#include <Animation/WeightCurves.hpp>
#include <Platform/PublishFile.hpp>
#include <Platform/FilePath.h>

#include <algorithm>
#include <limits>
#include <random>

namespace cosmic::content {
namespace {
using namespace detail;
using namespace animation;
using pack::Writer;
using pack::Reader;

// Model.cpack stays a normal material/geometry pack. The full model
// checksum binds this motion to that exact pack rather than its filename,
// asset IDs, source list, vertex count or catalog.
constexpr std::array<uint8_t,8> signature{'C','O','S','R','I','G',0,1};
constexpr std::array<uint8_t,8> scenerySignature{'C','O','S','R','I','G',0,2};
constexpr std::array<uint8_t,8> compactSignature{'C','O','S','R','I','G',0,3};
constexpr std::array<uint8_t,8> compactScenerySignature{'C','O','S','R','I','G',0,4};
constexpr std::array<uint8_t,8> partsSignature{'C','O','S','R','I','G',0,5};
constexpr std::array<uint8_t,8> extendedSignature{'C','O','S','R','I','G',0,6};
constexpr std::array<uint8_t,8> composedSignature{'C','O','S','R','I','G',0,7};
// V8 uses the explicit V7 part layout. A single model has zero groups.
// The rig dimensions precede a node weight layout and bind-space streams.
constexpr std::array<uint8_t,8> morphSignature{'C','O','S','R','I','G',0,8};
// V9 requires joint evaluation of authored transform curves. Its flags
// retain V7's extended skin bit and add an optional V8 morph block.
constexpr std::array<uint8_t,8> transformSignature{'C','O','S','R','I','G',0,9};
// V10 adds one float per vertex after any extended joint ranges. The
// preceding rig, morph and multi-source blocks retain their layouts.
constexpr std::array<uint8_t,8> dualSignature{'C','O','S','R','I','G',0,10};
// Bit 5 of either DQ-capable layout retains binary64 inverse bind bases.
// Bit 6 retains sparse local rotation and scale for unanimated joints.
static_assert(sizeof(glm::dvec4)==32 && sizeof(glm::dvec3)==24);
static_assert(sizeof(glm::dmat3)==72 && std::is_trivially_copyable_v<glm::dmat3>);
// V11 preserves independent transform targets alongside any mesh parts.
// Bit 4 records dual-quaternion weights. V1–10 remain readable unchanged.
constexpr std::array<uint8_t,8> trackSignature{'C','O','S','R','I','G',0,11};
// V12 adds typed parameter bindings between the joint and clip blocks.
// A component property on an existing mesh needs no standalone track.
constexpr std::array<uint8_t,8> parameterSignature{'C','O','S','R','I','G',0,12};
// V13 adds ordered per-vertex operations and raw binary64 weights.
// The V12 property count may be zero for ordered rigs with no properties.
constexpr std::array<uint8_t,8> operationSignature{'C','O','S','R','I','G',0,13};
// V14 adds independent node switches to the transform tag. Bit 8 in
// the rig header selects the optional ordered-operation block of V13.
constexpr std::array<uint8_t,8> nodeSignature{'C','O','S','R','I','G',0,14};
// V15 extends ordered skins with sparse additive frames (bit 9) and
// source-precision node or inverse bind translations (bit 10).
constexpr std::array<uint8_t,8> precisionSignature{'C','O','S','R','I','G',0,15};
static_assert(sizeof(JointWeight)==8 && std::is_trivially_copyable_v<JointWeight>);
static_assert(sizeof(glm::vec3)==12 && sizeof(glm::vec4)==16 && sizeof(glm::mat4)==64);
static_assert(std::is_trivially_copyable_v<glm::vec4> && std::is_trivially_copyable_v<glm::mat4>);
static_assert(sizeof(Influence)==32 && offsetof(Influence,weights)==16 && std::is_trivially_copyable_v<Influence>);

void saveMorphs(Writer& w,const CharacterMotion& motion) {
    const auto& layout=motion.rig().morphs();
    w.array(layout.offsets);
    w.array(layout.rest);
    if (!layout.targetOrder.empty()) w.array(layout.targetOrder);
    const auto& shapes=MorphAccess::shapes(motion);
    w.u32(uint32_t(shapes.size()));
    for (const auto& shape:shapes) {
        w.u64(shape->mesh);
        w.u32(shape->uvStride);
        w.u32(uint32_t(shape->colors)+2u*uint32_t(shape->tangents)+(shape->normals.groups ? 4u : 0u));
        w.digest(shape->targetNames);
        w.digest(shape->sourceInputs);
        w.digest(shape->geometry);
        w.digest(shape->provenance);
        if (shape->normals.groups) {
            w.u32(shape->normals.groups);
            w.array(shape->normals.corners);
        }
        w.u32(uint32_t(shape->sections.size()));
        for (const auto& section:shape->sections) {
            w.u32(section.vertices);
            w.u32(section.indices);
            w.u32(uint32_t(section.flat));
            w.u32(uint32_t(section.attributes.size()));
            for (const auto& a:section.attributes) {
                w.u32(a.channel);
                w.raw(&a.offset,sizeof(glm::vec2));
                w.raw(&a.scale,sizeof(glm::vec2));
                w.f32(a.rotation);
                w.array(a.base);
                w.u32(uint32_t(a.deltas.size()));
                for (const auto& delta:a.deltas) {
                    w.u32(delta.target);
                    w.array(delta.rows);
                    w.array(delta.values);
                }
            }
        }
    }
}

void saveMotion(const Character& input, const Digest& packId, std::ostream& out, std::stop_token stop) {
    Writer w{out,stop};
    const bool scenery=input.library()->meshes().size()>1;
    const bool compact=input.node()!=input.rigNode();
    const auto& table=input.influenceTable();
    const bool extended=!table.extra.empty();
    const bool dual=!table.dual.empty();
    const auto bases=input.rig().inverseBindBases();
    const auto rest=input.rig().restBases();
    require(dual || !table.ordered.empty() || (bases.empty() && rest.empty()),
            "Precise bases require dual quaternion or ordered skinning");
    const bool morph=!input.rig().morphs().rest.empty();
    const bool transform=hasTransformCurves(input.rig());
    const bool operations=!table.ordered.empty();
    const bool associates=!table.associates.empty();
    const auto& origins=input.rig().sourceOrigins();
    const bool preciseOrigins=!origins.empty();
    const bool extendedOrder=associates || preciseOrigins;
    require(!extendedOrder || operations,"Relative frames and precise origins require ordered skinning");
    const bool switches=extendedOrder || std::ranges::any_of(input.rig().nodes(),[](const Node& n){ return n.nodeFlags!=0; }) ||
                        std::ranges::any_of(input.rig().parameters(),&Parameter::affectsNode) ||
                        std::ranges::any_of(input.rig().clips(),[](const Clip& clip) {
                            return std::ranges::any_of(clip.channels,[](const Channel& c) {
                                return c.property==Property::Parameter && c.interpolation==Interpolation::WeightCurves;
                            });
                        });
    const bool properties=operations || switches || !input.rig().parameters().empty();
    const bool tracked=properties || !input.nodeTracks().empty();
    const bool elements=std::ranges::any_of(input.rig().clips(),[](const Clip& clip) {
        return std::ranges::any_of(clip.channels,[](const Channel& c){return c.element!=none;});
    });
    const bool multiple=tracked || dual || transform || morph || extended || input.parts().size()!=1 ||
                        input.parts().front().mesh!=Character::legacyMesh;
    const auto& marker=extendedOrder ? precisionSignature : switches ? nodeSignature : operations ? operationSignature :
                            properties ? parameterSignature : tracked ? trackSignature :
                            dual ? dualSignature : transform ? transformSignature : morph ? morphSignature :
                             !input.sources().empty() ? composedSignature :
                            extended ? extendedSignature : multiple ? partsSignature
                               : compact ? (scenery ? compactScenerySignature : compactSignature)
                               : (scenery ? scenerySignature : signature);
    w.raw(marker.data(),marker.size());
    w.digest(packId);
    if (multiple) {
        w.u32(uint32_t(input.library()->meshes().size()));
        w.u32(uint32_t(input.parts().size()));
        if (tracked || dual || transform || morph || !input.sources().empty()) {
            // Version 8 and 9 readers predating the order map reject bit
            // 2 before consuming any variable-sized animation blocks.
            w.u32(uint32_t(extended)+((transform || dual || tracked) && morph ? 2u : 0u)+
                  (input.rig().morphs().targetOrder.empty() ? 0u : 4u)+((dual || tracked) && transform ? 8u : 0u)+
                  (tracked && dual ? 16u : 0u)+(bases.empty() ? 0u : 32u)+(rest.empty() ? 0u : 64u)+(elements ? 128u : 0u)+
                  (switches && operations ? 256u : 0u)+(associates ? 512u : 0u)+(preciseOrigins ? 1024u : 0u));
            w.u32(uint32_t(input.sources().size()));
            for (const auto& source:input.sources()) {
                w.u32(source.firstNode);
                w.u32(source.firstJoint);
                w.u32(source.firstClip);
                w.u32(source.firstPart);
            }
        }
        if (tracked) {
            w.u32(uint32_t(input.nodeTracks().size()));
            for (const auto& target:input.nodeTracks()) {
                w.u64(target.id);
                w.u32(target.node);
                w.u32(target.rigNode);
            }
        }
        for (const auto& part:input.parts()) {
            w.u64(part.mesh);
            w.u64(part.parent);
            w.u32(part.node);
            w.u32(part.rigNode);
            w.u32(part.vertices);
        }
    } else {
        w.u32(input.node());
        if (compact) w.u32(input.rigNode());
        if (scenery) w.u64(input.parts().front().mesh);
    }
    const auto& rig=input.rig();
    w.u32(uint32_t(rig.nodes().size()));
    w.u32(uint32_t(rig.joints().size()));
    w.u32(uint32_t(rig.clips().size()));
    w.u32(uint32_t(input.influences().size()));
    if (morph) saveMorphs(w,input);
    for (const auto& node:rig.nodes()) {
        w.u32(node.parent);
        w.text(node.name);
        w.u32((node.matrix ? 1u : 0u)|(uint32_t(node.nodeFlags)<<1));
        if (node.matrix) w.raw(&*node.matrix,64);
        else {
            w.raw(&node.rest.translation,12);
            w.raw(&node.rest.rotation,16);
            w.raw(&node.rest.scale,12);
        }
    }
    for (const auto& j:rig.joints()) {
        w.u32(j.node);
        w.raw(&j.inverseBind,64);
    }
    if (!bases.empty()) {
        w.u32(uint32_t(bases.size()));
        w.raw(bases.data(),bases.size_bytes());
    }
    if (!rest.empty()) {
        w.u32(uint32_t(rest.size()));
        for (const auto& entry:rest) {
            w.u32(entry.node);
            w.raw(&entry.rotation,sizeof(entry.rotation));
            w.raw(&entry.scale,sizeof(entry.scale));
        }
    }
    if (properties) {
        w.u32(uint32_t(rig.parameters().size()));
        for (const auto& entry:rig.parameters()) {
            w.u32(entry.node);
            w.u32(uint32_t(entry.target));
            w.u64(entry.resource);
            w.raw(&entry.reference,sizeof(entry.reference));
        }
    }
    for (const auto& clip:rig.clips()) {
        w.text(clip.name);
        w.u32(uint32_t(clip.channels.size()));
        for (const auto& channel:clip.channels) {
            w.u32(channel.node);
            w.u32(uint32_t(channel.property));
            w.u32(uint32_t(channel.interpolation));
            if (elements && channel.property==Property::Weights) w.u32(channel.element);
            if (channel.property==Property::Parameter) w.u32(channel.parameter);
            w.array(channel.times);
            if (!channel.curves.empty()) w.array(channel.curves);
            else w.array(channel.values);
        }
    }
    if (!input.influences().empty()) w.raw(input.influences().data(),input.influences().size_bytes());
    if (extended) {
        w.array(table.ends);
        w.array(table.extra);
    }
    if (dual) w.array(table.dual);
    if (operations) {
        w.array(table.ordered);
        w.array(table.rawWeights);
        if (associates) w.array(table.associates);
        if (preciseOrigins) for (const auto* entries:{&origins.nodes,&origins.joints}) {
            w.u32(uint32_t(entries->size()));
            for (const auto& entry:*entries) {
                w.u32(entry.slot);
                w.raw(&entry.value,sizeof(glm::dvec3));
            }
        }
    }
    checkStop(stop);
    const auto footer=w.h.finish();
    out.write(reinterpret_cast<const char*>(footer.bytes.data()),32);
    if (!out) throw std::runtime_error("Cannot finish character motion");
}

std::string readName(Reader& input, SkinDecode& skin) {
    const auto n=input.u32();
    require(n<=1024 && n<=input.left,"Invalid packed animation name");
    skin.charge(n);
    std::string name(n,'\0');
    input.raw(name.data(),n);
    return name;
}

template<class T>
void loadSamples(Reader& input, SkinDecode& skin, std::vector<T>& output, size_t max, size_t expected=0,
                 bool optional=false) {
    const auto count=input.u32();
    require((count || optional) && count<=max && (!expected || count==expected) && count<=input.left/sizeof(T),
            "Wrong packed animation sample count");
    skin.charge(count*sizeof(T));
    output.resize(count);
    input.raw(output.data(),count*sizeof(T));
}

MorphLayout loadMorphs(Reader& input,SkinDecode& skin,std::span<const CharacterPart> parts,uint32_t nodes,
                       bool ordered) {
    MorphLayout layout;
    loadSamples(input,skin,layout.offsets,nodes+1,nodes+1);
    require(!layout.offsets.front() && layout.offsets.back()<=Rig::maxWeights &&
            std::ranges::is_sorted(layout.offsets),"Invalid packed morph offsets");
    loadSamples(input,skin,layout.rest,Rig::maxWeights,layout.offsets.back());
    require(layout.rest.size()==layout.offsets.back(),"Wrong packed morph weight count");
    if (ordered) loadSamples(input,skin,layout.targetOrder,layout.rest.size(),layout.rest.size());
    const auto shapes=input.u32();
    require(shapes && shapes<=parts.size() && shapes<=input.left/164,"Invalid packed morph mesh count");
    skin.charge(shapes*morphShapeCost);
    skin.shapes.reserve(shapes);
    for (const auto& part:parts) {
        require(part.rigNode<nodes,"Invalid packed morph placement");
        const auto width=layout.offsets[part.rigNode+1]-layout.offsets[part.rigNode];
        if (!width) continue;
        require(width<=maxSections && skin.shapes.size()<shapes && input.u64()==part.mesh,
                "Invalid packed morph mesh ID or width");
        auto shape=std::make_shared<MorphShape>();
        shape->mesh=part.mesh;
        shape->uvStride=input.u32();
        const auto flags=input.u32();
        require(shape->uvStride<=maxVertexTextureCoordinates-2 && flags<=7,"Invalid morph flags or UV count");
        shape->colors=(flags&1)!=0;
        shape->tangents=(flags&2)!=0;
        shape->targetNames=input.digest();
        shape->sourceInputs=input.digest();
        shape->geometry=input.digest();
        shape->provenance=input.digest();
        if (flags&4) {
            shape->normals.groups=input.u32();
            require(shape->normals.groups && shape->normals.groups<=part.vertices,"Invalid smoothing group count");
            loadSamples(input,skin,shape->normals.corners,part.vertices,part.vertices);
        }
        const auto sections=input.u32();
        require(sections && sections<=maxSections && sections<=input.left/16 && sections<=part.vertices,
                "Invalid packed morph section count");
        skin.charge(sections*sizeof(MorphSection));
        shape->sections.resize(sections);
        auto available=part.vertices;
        for (auto& section:shape->sections) {
            section.vertices=input.u32();
            section.indices=input.u32();
            const auto flat=input.u32(),attributes=input.u32();
            require(section.vertices && section.vertices<=available && flat<=1 &&
                    attributes<=MorphAttribute::uv+2+shape->uvStride && attributes<=input.left/32,
                    "Invalid packed morph section");
            available-=section.vertices;
            section.flat=flat!=0;
            skin.charge(attributes*sizeof(MorphAttribute));
            section.attributes.resize(attributes);
            for (auto& a:section.attributes) {
                a.channel=input.u32();
                input.raw(&a.offset,sizeof(glm::vec2));
                input.raw(&a.scale,sizeof(glm::vec2));
                a.rotation=input.f32();
                const auto components=size_t(section.vertices)*a.width();
                loadSamples(input,skin,a.base,components,components);
                const auto deltas=input.u32();
                require(deltas && deltas<=width && deltas<=input.left/20,"Invalid packed morph target count");
                skin.charge(deltas*sizeof(MorphDelta));
                a.deltas.resize(deltas);
                for (auto& delta:a.deltas) {
                    delta.target=input.u32();
                    loadSamples(input,skin,delta.rows,section.vertices-1,0,true);
                    const auto values=delta.rows.empty() ? components : delta.rows.size()*a.width();
                    loadSamples(input,skin,delta.values,values,values);
                }
            }
        }
        require(!available,"Wrong packed morph section coverage");
        const auto rest=std::span(layout.rest).subspan(layout.offsets[part.rigNode],width);
        const auto order=ordered ? std::span<const uint32_t>(layout.targetOrder).subspan(layout.offsets[part.rigNode],width)
                                 : std::span<const uint32_t>{};
        require(shape->provenance==morphIdentity(*shape,rest,input.stop,order),"Stale packed morph data");
        skin.shapes.push_back(std::move(shape));
    }
    require(skin.shapes.size()==shapes,"Unexpected packed morph mesh");
    return layout;
}

Rig loadMotion(Reader& input, SkinDecode& skin,std::span<const CharacterPart> parts,uint32_t vertexCount,
               bool extended,bool morph,bool transform,bool ordered,bool dual,bool preciseBinds,bool preciseRest,bool elements,
               bool properties,bool operations,bool switches,bool associates,bool preciseOrigins) {
    const auto n=input.u32(), joints=input.u32(), clips=input.u32(), count=input.u32();
    require(n && n<=Rig::maxNodes && (parts.empty() || parts.front().rigNode<n) &&
            (joints!=0)==!parts.empty() && joints<=n && clips<=Rig::maxClips,
            "Invalid packed character dimensions");
    require((count!=0)==!parts.empty() && (count || (!extended && !morph && !dual && !operations)),
            "Mismatched skin influences in motion file");
    require(!vertexCount || count==vertexCount,
            "Character geometry and motion do not match (skin vertex and influence counts differ)");
    skin.jointCount=joints;
    const auto influences=size_t(count)*sizeof(Influence);
    require(input.left>=influences+52ull*n+68ull*joints+8ull*clips,"Truncated character motion");
    skin.charge(influences+n*sizeof(Node)+joints*sizeof(Joint)+clips*sizeof(Clip));
    MorphLayout layout;
    if (morph) layout=loadMorphs(input,skin,parts,n,ordered);
    std::vector<Node> nodes(n);
    for (auto& node:nodes) {
        node.parent=input.u32();
        node.name=readName(input,skin);
        const auto encoding=input.u32();
        require(encoding<=(switches ? 31u : 1u),"Unknown packed node transform");
        node.nodeFlags=uint8_t(encoding>>1);
        if (encoding&1u) input.raw(&node.matrix.emplace(),64);
        else {
            input.raw(&node.rest.translation,12);
            input.raw(&node.rest.rotation,16);
            input.raw(&node.rest.scale,12);
        }
    }
    std::vector<Joint> skeleton(joints);
    for (auto& joint:skeleton) {
        joint.node=input.u32();
        input.raw(&joint.inverseBind,64);
    }
    std::vector<glm::dmat3> bases;
    if (preciseBinds) loadSamples(input,skin,bases,joints,joints);
    std::vector<RestBasis> rest;
    if (preciseRest) {
        const auto size=input.u32();
        require(size && size<=n && size<=input.left/60,"Wrong packed rest basis count");
        skin.charge(size*sizeof(RestBasis));
        rest.resize(size);
        for (auto& entry:rest) {
            entry.node=input.u32();
            input.raw(&entry.rotation,sizeof(entry.rotation));
            input.raw(&entry.scale,sizeof(entry.scale));
        }
    }
    std::vector<Parameter> parameters;
    if (properties) {
        const auto size=input.u32();
        require((size || operations || switches) && size<=Rig::maxChannels && size<=input.left/32,
                "Invalid packed parameter count");
        skin.charge(size*sizeof(Parameter));
        parameters.resize(size);
        for (auto& entry:parameters) {
            entry.node=input.u32();
            entry.target=TargetProperty(input.u32());
            entry.resource=input.u64();
            input.raw(&entry.reference,sizeof(entry.reference));
            require(entry.node<n && entry.valid() && (switches || !entry.affectsNode()),"Invalid packed animation target");
        }
    }
    std::vector<Clip> animations(clips);
    bool sawTransform{};
    size_t available=Rig::maxChannels,keys=Rig::maxKeys;
    for (auto& clip:animations) {
        clip.name=readName(input,skin);
        const auto channels=input.u32();
        require(channels && channels<=available && channels<=input.left/40,"Invalid packed channel count");
        available-=channels;
        skin.charge(channels*sizeof(Channel));
        clip.channels.resize(channels);
        for (auto& track:clip.channels) {
            track.node=input.u32();
            const auto property=input.u32(),mode=input.u32();
            const bool local=transform && property==uint32_t(Property::Translation) &&
                             mode==uint32_t(Interpolation::TransformCurves);
            const bool scalar=(morph && property==uint32_t(Property::Weights)) ||
                              (switches && property==uint32_t(Property::Parameter));
            const bool curves=local || (scalar && mode==uint32_t(Interpolation::WeightCurves));
            sawTransform|=local;
            require(track.node<n && (property<=uint32_t(morph ? Property::Weights : Property::Scale) ||
                    (properties && property==uint32_t(Property::Parameter))) &&
                    (mode<=uint32_t(Interpolation::Cubic) || curves),
                    "Unknown packed animation channel");
            track.property=Property(property);
            track.interpolation=Interpolation(mode);
            if (elements && track.property==Property::Weights) track.element=input.u32();
            if (track.property==Property::Parameter) {
                track.parameter=input.u32();
                require(track.parameter<parameters.size(),"Missing packed animation parameter");
            }
            loadSamples(input,skin,track.times,curves ? std::min<size_t>(2,keys) : keys);
            keys-=track.times.size();
            const auto width=track.property==Property::Weights && track.element==none ?
                layout.offsets[track.node+1]-layout.offsets[track.node] :
                track.property==Property::Parameter ? parameters[track.parameter].width() : 1u;
            if (curves) {
                require(width && track.times.front()==0 && std::isfinite(track.times.back()) &&
                        (track.times.size()==1 || track.times.back()>0),"Invalid packed animation curve time range");
                loadSamples(input,skin,track.curves,maxSource);
                const auto scalarKeys=local ? validateTransformCurves(track.curves,track.times.back()) :
                                              validateWeightCurves(track.curves,width,track.times.back());
                require(scalarKeys<=keys,"Excessive packed scalar animation keys");
                keys-=scalarKeys;
                continue;
            }
            const size_t values=track.times.size()*(track.interpolation==Interpolation::Cubic ? 3 : 1)*((width+3)/4);
            loadSamples(input,skin,track.values,values,values);
        }
    }
    require(sawTransform==transform,"Transform curve format has no transform curves");
    auto& table=skin.influences;
    require(input.left>=influences,"Truncated packed influences");
    table.rows.resize(count);
    if (influences) input.raw(table.rows.data(),influences);
    if (extended) {
        loadSamples(input,skin,table.ends,count,count);
        require(table.ends.back(),"Empty extended skin weights");
        loadSamples(input,skin,table.extra,table.ends.back(),table.ends.back());
    }
    if (dual) loadSamples(input,skin,table.dual,count,count);
    if (operations) {
        loadSamples(input,skin,table.ordered,count,count);
        loadSamples(input,skin,table.rawWeights,UINT32_MAX);
        if (associates) {
            loadSamples(input,skin,table.associates,joints);
            require(std::ranges::is_sorted(table.associates,{},&AssociateFrame::joint),
                    "Unsorted associate frame table");
        }
    }
    SourceOrigins origins;
    if (preciseOrigins) {
        const auto readOrigins=[&](auto& entries,uint32_t maximum) {
            const auto num=input.u32();
            require(num<=maximum && num<=input.left/(4+sizeof(glm::dvec3)),"Excessive precise origin count");
            skin.charge(num*sizeof(SourceOrigin));
            entries.resize(num);
            for (auto& entry:entries) {
                entry.slot=input.u32();
                input.raw(&entry.value,sizeof(glm::dvec3));
            }
        };
        readOrigins(origins.nodes,n);
        readOrigins(origins.joints,joints);
        require(!origins.empty(),"Empty precise origin table");
    }
    require(!input.left,"Invalid packed influence length");
    input.verify();
    std::vector<uint32_t> seen(extended ? joints : 0);
    size_t rawCursor{};
    for (uint32_t i=0;i<count;++i) {
        if (!(i&65535)) checkStop(input.stop);
        if (dual) require(table.dual[i]>=0 && table.dual[i]<=1,"Invalid packed dual quaternion weight");
        const auto& row=table.rows[i];
        if (extended) require(table.ends[i]<=table.extra.size() && (!i || table.ends[i-1]<=table.ends[i]),
                              "Invalid packed influence range");
        const auto extra=table.additional(i);
        double sum{};
        for (unsigned j=0;j<4;++j) {
            const auto weight=row.weights[j];
            require(row.joints[j]<joints && weight>=0 && weight<=1,"Invalid packed influence");
            if (weight>0) for (unsigned k=0;k<j;++k)
                require(row.joints[k]!=row.joints[j] || row.weights[k]==0,"Repeated packed joint");
            if (!extra.empty()) {
                require(weight>0,"A packed extended row has missing primary weights");
                seen[row.joints[j]]=i+1;
            }
            sum+=weight;
        }
        for (const auto& w:extra) {
            require(w.joint<joints && w.weight>0 && w.weight<=1,"Invalid additional packed influence");
            require(seen[w.joint]!=i+1,"Repeated packed joint");
            seen[w.joint]=i+1;
            sum+=w.weight;
        }
        require(std::abs(sum-1.0)<=4*std::numeric_limits<float>::epsilon(),"Unnormalized packed influence");
        if (operations) {
            const auto& op=table.ordered[i];
            require(!op.count || op.first==rawCursor,"Invalid packed ordered skin range");
            table.validateOrdered(i,joints);
            rawCursor+=op.count;
        }
    }
    require(rawCursor==table.rawWeights.size(),"Unused packed ordered skin weights");
    return {std::move(nodes),std::move(skeleton),std::move(animations),std::move(layout),std::move(bases),
            std::move(rest),std::move(parameters),std::move(origins)};
}

struct Stage {
    const fs::path& path;
    const fs::path& model;
    const fs::path& motion;
    const fs::path& scenery;
    bool active=true;
    ~Stage() {
        if (!active) return;
        std::error_code ec;
        fs::remove(model,ec);
        fs::remove(motion,ec);
        fs::remove(scenery,ec);
        fs::remove(path,ec);
    }
};
} // namespace

namespace {
Digest skeletonIdentity(const CharacterMotion& motion,std::span<const CharacterPart> parts,
                        std::span<const Node> nodes,std::span<const Joint> joints,uint32_t offset,uint32_t root) {
    Hasher identity;
    identity.field("Cosmic.animation.skeleton.1");
    identity.scalar(uint32_t(nodes.size()));
    for (const auto& node:nodes) {
        identity.field(node.name);
        identity.scalar(node.parent==root ? none : node.parent-offset);
        identity.scalar(uint32_t(node.matrix.has_value())|(uint32_t(node.nodeFlags)<<1));
        if (node.matrix) identity.raw(&*node.matrix,sizeof(glm::mat4));
        else {
            identity.raw(&node.rest.translation,sizeof(glm::vec3));
            identity.raw(&node.rest.rotation,sizeof(glm::vec4));
            identity.raw(&node.rest.scale,sizeof(glm::vec3));
        }
    }
    identity.scalar(uint32_t(joints.size()));
    for (const auto& joint:joints) {
        identity.scalar(joint.node-offset);
        identity.raw(&joint.inverseBind,sizeof(glm::mat4));
    }
    const auto& origins=motion.rig().sourceOrigins();
    const auto identifyOrigins=[&](const auto& entries,uint32_t start,size_t count,const char* key) {
        auto at=std::ranges::lower_bound(entries,start,{},&SourceOrigin::slot);
        for (;at!=entries.end() && at->slot-start<count;++at) {
            identity.field(key);
            identity.scalar(at->slot-start);
            identity.raw(&at->value,sizeof(at->value));
        }
    };
    identifyOrigins(origins.nodes,offset,nodes.size(),"Cosmic.animation.restOrigin.1");
    if (!joints.empty() && !origins.joints.empty())
        identifyOrigins(origins.joints,uint32_t(joints.data()-motion.rig().joints().data()),joints.size(),
                        "Cosmic.animation.bindOrigin.1");
    const auto& frames=motion.influenceTable().associates;
    if (!frames.empty() && !joints.empty()) {
        const auto start=uint32_t(joints.data()-motion.rig().joints().data());
        auto frame=std::ranges::lower_bound(frames,start,{},&AssociateFrame::joint);
        for (;frame!=frames.end() && frame->joint-start<joints.size();++frame) {
            identity.field("Cosmic.animation.associate.1");
            identity.scalar(frame->joint-start);
            identity.scalar(frame->reference-start);
            identity.raw(&frame->left,sizeof(frame->left));
            identity.raw(&frame->right,sizeof(frame->right));
        }
    }
    const auto parameters=motion.rig().parameters();
    for (auto it=std::ranges::lower_bound(parameters,offset,{},&Parameter::node);
         it!=parameters.end() && it->node-offset<nodes.size();++it) {
        identity.field("Cosmic.animation.parameter.1");
        identity.scalar(it->node-offset);
        identity.scalar(uint32_t(it->target));
        identity.scalar(it->resource);
        identity.raw(&it->reference,sizeof(it->reference));
    }
    const auto precise=motion.rig().restBases();
    for (auto it=std::ranges::lower_bound(precise,offset,{},&RestBasis::node);
         it!=precise.end() && it->node-offset<nodes.size();++it) {
        identity.field("Cosmic.animation.restBasis.1");
        identity.scalar(it->node-offset);
        identity.raw(&it->rotation,sizeof(it->rotation));
        identity.raw(&it->scale,sizeof(it->scale));
    }
    const auto bases=motion.rig().inverseBindBases();
    if (!bases.empty() && !joints.empty()) {
        const auto first=size_t(joints.data()-motion.rig().joints().data());
        for (size_t i=0;i<joints.size();++i) if (bases[first+i]!=glm::dmat3(joints[i].inverseBind)) {
            identity.field("Cosmic.animation.bindBases.1");
            identity.raw(bases.data()+first,joints.size()*sizeof(glm::dmat3));
            break;
        }
    }
    // Keep established identities byte-for-byte for non-morph sources,
    // including when another model in the same project has weight tracks.
    if (!motion.rig().morphs().rest.empty()) {
        for (const auto& part:parts) {
            const auto* shape=MorphAccess::find(motion,part.mesh);
            if (!shape) continue;
            const auto rest=motion.rig().restWeights(part.rigNode);
            identity.field("Cosmic.animation.morph.1");
            identity.scalar(part.rigNode-offset);
            identity.scalar(uint32_t(rest.size()));
            const auto& layout=motion.rig().morphs();
            if (layout.targetOrder.empty()) identity.raw(rest.data(),rest.size_bytes());
            else {
                const auto first=layout.offsets[part.rigNode];
                for (auto slot:std::span(layout.targetOrder).subspan(first,rest.size()))
                    identity.scalar(rest[slot]);
            }
            identity.raw(shape->targetNames.bytes.data(),shape->targetNames.bytes.size());
        }
    }
    return identity.finish();
}

} // namespace

Digest CharacterMotion::skeletonDigest() const {
    return skeletonIdentity(*this,parts(),rig().nodes(),rig().joints(),0,none);
}

Digest CharacterMotion::sourceSkeletonDigest(uint32_t sourceIndex) const {
    if (sources().empty() && !sourceIndex) return skeletonDigest();
    require(sourceIndex<sources().size(),"Unknown animation source");
    const auto& start=sources()[sourceIndex];
    const auto root=sources()[1].firstNode-1;
    const auto* next=sourceIndex+1<sources().size() ? &sources()[sourceIndex+1] : nullptr;
    const auto lastNode=!sourceIndex ? root : next ? next->firstNode : rig().nodes().size();
    const auto lastJoint=next ? next->firstJoint : rig().joints().size();
    const auto lastPart=next ? next->firstPart : parts().size();
    return skeletonIdentity(*this,parts().subspan(start.firstPart,lastPart-start.firstPart),
                            rig().nodes().subspan(start.firstNode,lastNode-start.firstNode),
                            rig().joints().subspan(start.firstJoint,lastJoint-start.firstJoint),start.firstNode,root);
}

namespace {
void weightKeys(Hasher& identity,const Channel& channel,std::span<const uint32_t> order) {
    if (channel.interpolation==Interpolation::WeightCurves) {
        // FBX drivers may own several in-between targets. Preserve the
        // exact driver once and the ordinal of each target in that driver.
        identity.field("Cosmic.animation.weight-drivers.1");
        WeightCurveLayout payload;
        validateWeightCurves(channel.curves,uint32_t(order.size()),channel.times.back(),&payload);
        identity.raw(payload.clock.data(),payload.clock.size());
        struct Target { Digest driver; uint32_t ordinal; };
        std::vector<Target> targets;
        targets.reserve(order.size());
        for (const auto& group:payload.groups) {
            Hasher bytes;
            bytes.raw(group.bytes.data(),group.bytes.size());
            const auto driver=bytes.finish();
            for (uint32_t slot=0;slot<group.count;++slot) targets.push_back({driver,slot});
        }
        for (auto index:order) {
            identity.field(targets[index].driver);
            identity.scalar(targets[index].ordinal);
        }
        return;
    }
    // Every cubic tangent has the same width and packing as a value.
    // Omit alignment padding so only authored components enter the key.
    identity.field("Cosmic.animation.weight-keys.1");
    const auto stride=(order.size()+3)/4;
    std::vector<float> sample(order.size());
    for (size_t base=0;base<channel.values.size();base+=stride) {
        for (size_t i=0;i<order.size();++i)
            sample[i]=channel.values[base+order[i]/4][int(order[i]%4)];
        identity.raw(sample.data(),sample.size()*sizeof(float));
    }
}

Digest clipIdentity(const animation::Rig& rig,uint32_t index,uint32_t firstNode) {
    const auto clips=rig.clips();
    require(index<clips.size(),"Unknown animation clip");
    const auto& clip=clips[index];
    Hasher identity;
    identity.field("Cosmic.animation.clip.1");
    identity.field(clip.name);
    identity.scalar(uint32_t(clip.channels.size()));
    for (const auto& channel:clip.channels) {
        identity.scalar(channel.node-firstNode);
        identity.field(rig.nodes()[channel.node].name);
        identity.scalar(uint32_t(channel.property));
        if (channel.property==Property::Parameter) {
            const auto& parameter=rig.parameters()[channel.parameter];
            identity.scalar(uint32_t(parameter.target));
            identity.scalar(parameter.resource);
            identity.raw(&parameter.reference,sizeof(parameter.reference));
        }
        if (channel.property==Property::Weights) identity.scalar(uint32_t(rig.restWeights(channel.node).size()));
        identity.scalar(uint32_t(channel.interpolation));
        identity.scalar(uint32_t(channel.times.size()));
        identity.raw(channel.times.data(),channel.times.size()*sizeof(float));
        const auto& layout=rig.morphs();
        if (channel.element!=none) {
            identity.field("Morph element 1");
            auto ordinal=channel.element;
            if (!layout.targetOrder.empty()) {
                const auto first=layout.offsets[channel.node];
                const auto order=std::span(layout.targetOrder).subspan(first,layout.offsets[channel.node+1]-first);
                ordinal=uint32_t(std::ranges::find(order,channel.element)-order.begin());
            }
            identity.scalar(ordinal);
            identity.scalar(uint32_t(channel.values.size()));
            identity.raw(channel.values.data(),channel.values.size()*sizeof(glm::vec4));
        } else if (channel.property==Property::Weights && !layout.targetOrder.empty()) {
            const auto first=layout.offsets[channel.node];
            weightKeys(identity,channel,std::span(layout.targetOrder).subspan(first,layout.offsets[channel.node+1]-first));
        } else if (!channel.curves.empty()) {
            identity.scalar(uint32_t(channel.curves.size()));
            identity.raw(channel.curves.data(),channel.curves.size());
        } else {
            identity.scalar(uint32_t(channel.values.size()));
            identity.raw(channel.values.data(),channel.values.size()*sizeof(glm::vec4));
        }
    }
    return identity.finish();
}
} // namespace

Digest CharacterMotion::clipDigest(uint32_t index) const {
    return clipIdentity(rig(),index,0);
}

Digest CharacterMotion::sourceClipDigest(uint32_t index) const {
    // upper_bound skips any preceding sources without animation keys.
    const auto table=sources();
    const auto next=std::ranges::upper_bound(table,index,{},&CharacterSource::firstClip);
    return clipIdentity(rig(),index,next==table.begin() ? 0u : (next-1)->firstNode);
}

void Character::stageNew(const fs::path& model,const fs::path& motionFile,std::stop_token stop) const {
    checkStop(stop);
    const auto packId=assets->writePack(model,stop);
    platform::writeNew(motionFile,[&](std::ostream& out) { saveMotion(*this,packId,out,stop); });
    checkStop(stop);
}

void Character::stageIndexed(const fs::path& model,const fs::path& motionFile,const fs::path& index,
                             std::span<const fs::path> files,std::stop_token stop) const {
    const auto packId=StreamPack::saveGame(*assets,model,index,files,stop,this);
    platform::writeNew(motionFile,[&](std::ostream& out) { saveMotion(*this,packId,out,stop); });
    checkStop(stop);
}

void Character::saveNew(const fs::path& destination,std::stop_token stop) const {
    checkStop(stop);
    const auto folder=platform::fileIoPath(fs::absolute(destination),true);
    require(!folder.filename().empty() && !fs::exists(folder) && fs::is_directory(folder.parent_path()),
            "Choose a new character folder inside an existing directory");
    auto stage=folder;
    stage+=".cooking-"+std::to_string(std::random_device{}());
    const auto model=stage/"Model.cpack",motionFile=stage/"Motion.crig";
    if (!fs::create_directory(stage)) throw std::runtime_error("Cannot stage character");
    const auto placements=stage/"Scenery.scene.json";
    Stage cleanup{stage,model,motionFile,placements};
    stageNew(model,motionFile,stop);
    if (placed) placed->saveNew(placements);
    checkStop(stop);
    platform::publishNewDirectory(stage,folder);
    cleanup.active=false;
}

CharacterPtr Character::openPacked(const fs::path& folder, uint64_t motionLimitBytes,
                                    unsigned workers, std::stop_token stop) {
    checkStop(stop);
    return load({},fs::absolute(folder)/"Motion.crig",motionLimitBytes,workers,stop);
}

CharacterPtr Character::openMotion(LibraryPtr model,const fs::path& motion,
                                   uint64_t motionLimitBytes,std::stop_token stop) {
    checkStop(stop);
    require(model && model->stats().packed,"Character motion requires a loaded model pack");
    return load(std::move(model),fs::absolute(motion),motionLimitBytes,1,stop);
}

namespace {
// Source-order compaction can skip authored nodes, but cannot duplicate
// a placement or insert extra nodes between two retained source nodes.
// Inverse-bind variants and synthetic roots are appended after that list.
void validateNodeMap(std::span<const CharacterPart> parts,std::span<const CharacterTrack> tracks,
                     uint32_t firstNode,uint32_t endNode) {
    std::vector<uint32_t> placement(endNode-firstNode,none);
    for (const auto& part:parts) {
        require(part.rigNode>=firstNode && part.rigNode<endNode,"Invalid actor node mapping");
        const auto local=part.rigNode-firstNode;
        require(local<=part.node && placement[local]==none,"Invalid actor node mapping");
        placement[local]=part.node;
    }
    for (const auto& track:tracks) {
        require(track.rigNode>=firstNode && track.rigNode<endNode,"Invalid controller node mapping");
        const auto local=track.rigNode-firstNode;
        require(local<=track.node && (placement[local]==none || placement[local]==track.node),
                "Invalid controller mapping");
        placement[local]=track.node;
    }
    uint32_t omitted{};
    for (uint32_t i=0;i<placement.size();++i) if (placement[i]!=none) {
        require(placement[i]-i>=omitted,"Invalid actor node order");
        omitted=placement[i]-i;
    }
}

// A global in-range test is insufficient for a combined library. A corrupt
// record could redirect another actor's keys or vertices to a valid joint.
// Verify each source's original namespace before any motion is exposed.
void validateSources(std::span<const CharacterSource> sources,const Rig& rig,
                     std::span<const CharacterPart> parts,std::span<const CharacterTrack> tracks,
                     const InfluenceTable& weights,std::stop_token stop) {
    require(sources.size()>=2 && sources.front()==CharacterSource{} &&
            sources[1].firstNode>=2 && sources[1].firstNode<rig.nodes().size(),
            "Invalid animation source table");
    const auto root=sources[1].firstNode-1;
    const auto& pivot=rig.nodes()[root];
    require(pivot.parent==none && pivot.name.empty() && pivot.matrix && *pivot.matrix==glm::mat4(1) &&
            !pivot.nodeFlags && rig.parameters(root).empty(),
            "Invalid shared animation root");
    const CharacterSource total{uint32_t(rig.nodes().size()),uint32_t(rig.joints().size()),
                                uint32_t(rig.clips().size()),uint32_t(parts.size())};
    for (size_t i=0;i<sources.size();++i) {
        checkStop(stop);
        const auto start=sources[i];
        auto end=i+1<sources.size() ? sources[i+1] : total;
        if (!i) end.firstNode=root;
        require(start.firstNode<end.firstNode && end.firstNode<=total.firstNode &&
                start.firstJoint<=end.firstJoint && end.firstJoint<=total.firstJoint &&
                start.firstClip<=end.firstClip && end.firstClip<=total.firstClip &&
                start.firstPart<=end.firstPart && end.firstPart<=total.firstPart,
                "Invalid animation source ranges");
        const auto local=[&](uint32_t index){return index>=start.firstNode && index<end.firstNode;};
        const auto joint=[&](uint32_t index){return index>=start.firstJoint && index<end.firstJoint;};
        for (auto k=start.firstJoint;k<end.firstJoint;++k)
            require(local(rig.joints()[k].node),"Joint crosses animation sources");
        auto relative=std::ranges::lower_bound(weights.associates,start.firstJoint,{},&AssociateFrame::joint);
        for (;relative!=weights.associates.end() && relative->joint<end.firstJoint;++relative)
            require(joint(relative->reference),"Associate joint crosses animation sources");
        for (auto k=start.firstClip;k<end.firstClip;++k)
            for (const auto& channel:rig.clips()[k].channels)
                require(local(channel.node),"Channel crosses animation sources");
        const auto members=parts.subspan(start.firstPart,end.firstPart-start.firstPart);
        const auto boundary=std::ranges::lower_bound(tracks,end.firstNode,{},&CharacterTrack::rigNode);
        const auto anchors=tracks.first(size_t(boundary-tracks.begin()));
        tracks=tracks.subspan(anchors.size());
        require((members.empty()==(start.firstJoint==end.firstJoint)) &&
                (!members.empty() || !anchors.empty()),"Animation source without a placement");
        validateNodeMap(members,anchors,start.firstNode,end.firstNode);
        for (const auto& part:members) {
            require(!part.parent || part.parent>=parts[start.firstPart].mesh,"Attachment crosses animation sources");
            for (auto v=part.firstVertex;v<part.firstVertex+part.vertices;++v) {
                if (!(v&65535)) checkStop(stop);
                for (int lane=0;lane<4;++lane)
                    require(joint(weights.rows[v].joints[lane]),"Influence crosses animation sources");
                for (const auto& w:weights.additional(v))
                    require(joint(w.joint),"Additional influence crosses animation sources");
                if (!weights.ordered.empty() && weights.ordered[v].count)
                    require(joint(weights.ordered[v].frame),"Ordered skin frame crosses animation sources");
            }
        }
        for (auto k=start.firstNode;k<end.firstNode;++k) {
            const auto parent=rig.nodes()[k].parent;
            require(parent==root || local(parent),"Parent crosses animation sources");
        }
    }
    require(tracks.empty(),"Controller outside the source rig");
}

template<class Validate,class Construct>
auto decodeMotionPack(const fs::path& sourcePath,uint64_t motionLimitBytes,std::stop_token stop,
                  Validate validate,Construct construct) {
    checkStop(stop);
    const auto path=platform::fileIoPath(sourcePath);
    const auto length=fs::file_size(path);
    require(length>=92 && length<=pack::maxPack,"Invalid motion pack size");
    SkinDecode skin{std::min(motionLimitBytes,maxCooked)};
    require(skin.limit>=sizeof(Node),"Character motion budget exceeded");
    Reader input(path,length,stop);
    auto marker=signature;
    input.raw(marker.data(),marker.size());
    const bool compact=marker==compactSignature || marker==compactScenerySignature;
    const bool scenery=marker==scenerySignature || marker==compactScenerySignature;
    bool extended=marker==extendedSignature;
    const bool composed=marker==composedSignature;
    bool morph=marker==morphSignature;
    bool ordered=false;
    bool dual=marker==dualSignature;
    bool preciseBinds=false,preciseRest=false,elements=false;
    const bool extendedOrder=marker==precisionSignature;
    bool associates=false,preciseOrigins=false;
    const bool switches=extendedOrder || marker==nodeSignature;
    bool operations=marker==operationSignature;
    const bool properties=switches || operations || marker==parameterSignature;
    const bool tracked=properties || marker==trackSignature;
    bool transform=marker==transformSignature;
    const bool multiple=tracked || marker==partsSignature || extended || composed || morph || transform || dual;
    require(marker==signature || scenery || compact || multiple,"Wrong character format or version");
    const auto expected=input.digest();
    const auto shapeCount=multiple ? input.u32() : scenery ? 0u : 1u;
    std::vector<CharacterPart> parts;
    std::vector<CharacterSource> sources;
    uint64_t vertices=0;
    if (multiple) {
        const auto count=input.u32();
        require((count || tracked) && count<=shapeCount && shapeCount<=maxMeshes && count<=input.left/28,
                "Invalid animated mesh count");
        if (composed || morph || transform || dual || tracked) {
            const auto flags=input.u32(),groupCount=input.u32();
            // Bit 7 adds a zero-based element (or none for an entire
            // array) to each weight channel in morph-capable layouts.
            if (switches) operations=(flags&256u)!=0;
            associates=(flags&512u)!=0;
            preciseOrigins=(flags&1024u)!=0;
            require(!extendedOrder || (operations && (associates || preciseOrigins)),"Missing ordered skin payload");
            const auto allowed=extendedOrder ? 2047u : switches ? 511u : tracked ? 255u :
                               dual ? 239u : transform ? 135u : morph ? 133u : 1u;
            ordered=(flags&4u)!=0;
            if (transform || dual || tracked) morph=(flags&2u)!=0;
            if (dual || tracked) transform=(flags&8u)!=0;
            if (tracked) dual=(flags&16u)!=0;
            preciseBinds=(flags&32u)!=0;
            preciseRest=(flags&64u)!=0;
            elements=(flags&128u)!=0;
            require(!(flags&~allowed) && ((!ordered && !elements) || morph) && (dual || operations || (!preciseBinds && !preciseRest)) &&
                    (groupCount>=2 || (!composed && !groupCount)) &&
                    (tracked || groupCount<=count) && groupCount<maxFiles &&
                    input.left>=uint64_t(groupCount)*16+uint64_t(count)*28,"Invalid animation source count or flags");
            extended=(flags&1)!=0;
            skin.charge(groupCount*sizeof(CharacterSource));
            sources.resize(groupCount);
            for (auto& source:sources) source={input.u32(),input.u32(),input.u32(),input.u32()};
        }
        if (tracked) {
            const auto roots=input.u32();
            require((roots || (properties && count)) && roots<=Rig::maxNodes && roots<=input.left/16 &&
                    sources.size()<=uint64_t(count)+roots,"Invalid transform controller count");
            skin.charge(roots*sizeof(CharacterTrack));
            skin.tracks.reserve(roots);
            for (uint32_t i=0;i<roots;++i) {
                const CharacterTrack track{input.u64(),input.u32(),input.u32()};
                require(track.id && track.node<scene::Document::maxObjects && track.rigNode<Rig::maxNodes &&
                        (!i || (skin.tracks.back().id<track.id && skin.tracks.back().rigNode<track.rigNode)),
                        "Invalid transform controller binding");
                skin.tracks.push_back(track);
            }
        }
        skin.charge(count*sizeof(CharacterPart));
        parts.reserve(count);
        for (uint32_t i=0;i<count;++i) {
            CharacterPart part{input.u64(),input.u64(),input.u32(),input.u32(),uint32_t(vertices),input.u32()};
            require(part.mesh && (parts.empty() || parts.back().mesh<part.mesh),"Invalid or repeated skin mesh ID");
            require(part.vertices && part.vertices<=UINT32_MAX-vertices,"Invalid skin vertex count");
            require((!sources.empty() || part.rigNode<=part.node) && part.node<scene::Document::maxObjects,
                    "Invalid actor node mapping");
            if (part.parent) {
                const auto found=std::ranges::lower_bound(parts,part.parent,{},&CharacterPart::mesh);
                require(found!=parts.end() && found->mesh==part.parent,"Unknown actor parent mesh");
                require(!found->parent,"Invalid actor parent mesh");
            }
            parts.push_back(part);
            vertices+=part.vertices;
        }
    } else {
        const auto index=input.u32();
        const auto rigIndex=compact ? input.u32() : index;
        require(!compact || (rigIndex<index && index<scene::Document::maxObjects),"Invalid actor node mapping");
        if (scenery) require(input.u64()==Character::legacyMesh,"Unsupported character mesh ID");
        parts.push_back({Character::legacyMesh,0,index,rigIndex});
    }
    const auto count=validate(expected,shapeCount,std::span<const CharacterPart>(parts),
                              std::span<const CharacterTrack>(skin.tracks));
    if (!multiple) vertices=count;
    require(vertices<=UINT32_MAX,"Character too large");
    auto rig=loadMotion(input,skin,parts,uint32_t(vertices),extended,morph,transform,ordered,dual,preciseBinds,
                        preciseRest,elements,properties,operations,switches,associates,preciseOrigins);
    if (!multiple) parts.front().vertices=uint32_t(skin.influences.rows.size());
    if (!sources.empty()) validateSources(sources,rig,parts,skin.tracks,skin.influences,stop);
    else if (multiple) validateNodeMap(parts,skin.tracks,0,uint32_t(rig.nodes().size()));
    validateOrderedFrames(rig,parts,skin.influences,stop);
    validateMorphs(rig,parts,skin.shapes,stop);
    rig.validateMotion(stop);
    checkStop(stop);
    return construct(std::move(rig),std::move(skin.influences),std::move(parts),skin.used,std::move(sources),
                     std::move(skin.shapes),std::move(skin.tracks));
}
} // namespace

CharacterPtr Character::load(LibraryPtr library,const fs::path& path,uint64_t motionLimitBytes,
                             unsigned workers,std::stop_token stop) {
    return decodeMotionPack(path,motionLimitBytes,stop,[&](const Digest& expected,uint32_t count,
                                                             std::span<const CharacterPart> parts,std::span<const CharacterTrack> tracks) {
        if (!library) library=Library::open(path.parent_path()/"Model.cpack",{},workers,stop);
        const auto shapes=library->meshes();
        for (const auto& track:tracks)
            require(!library->mesh(track.id),"A transform controller collides with a mesh");
        require((count || parts.empty()) ? count==shapes.size() : shapes.size()>1,
                "Character geometry and motion do not match (wrong mesh count)");
        uint64_t vertices{};
        for (const auto& part:parts) {
            const auto* mesh=library->mesh(part.mesh);
            require(mesh,"Character geometry and motion do not match (wrong skin mesh ID)");
            require(mesh->data && !mesh->data->vertices.empty(),"Missing skin vertices");
            require(!part.vertices || mesh->data->vertices.size()==part.vertices,
                    "Character geometry and motion do not match (wrong skin vertex count)");
            vertices+=mesh->data->vertices.size();
        }
        require(library->data->packHash==expected,
                "Character geometry and motion do not match (pack digest differs, recook the pair together)");
        return vertices;
    },[&](Rig rig,InfluenceTable influences,std::vector<CharacterPart> parts,uint64_t bytes,
           std::vector<CharacterSource> sources,MorphShapes morphs,std::vector<CharacterTrack> tracks) {
        for (const auto& shape:morphs) validateMorphMesh(*shape,*library->mesh(shape->mesh),stop);
        return CharacterPtr(new Character(std::move(library),std::move(rig),std::move(influences),
                                          std::move(parts),bytes,std::move(sources),std::move(morphs),std::move(tracks)));
    });
}

std::shared_ptr<const CharacterMotion> CharacterMotion::openIndexed(const StreamPack& store,const fs::path& path,
        uint64_t motionLimitBytes,std::stop_token stop) {
    return decodeMotionPack(path,motionLimitBytes,stop,[&](const Digest& expected,uint32_t count,
                                                         std::span<const CharacterPart> parts,std::span<const CharacterTrack> tracks) {
        const auto entries=store.catalog().entries();
        const auto meshes=size_t(std::ranges::count(entries,scene::AssetKind::Mesh,&scene::Asset::kind));
        for (const auto& track:tracks)
            require(!store.catalog().find(scene::AssetKind::Mesh,track.id),"A transform controller collides with a mesh");
        require((count || parts.empty()) ? count==meshes : meshes>1,
                "Indexed character geometry and motion do not match (wrong mesh count)");
        for (const auto& part:parts)
            require(store.catalog().find(scene::AssetKind::Mesh,part.mesh),
                    "Indexed character geometry and motion do not match (wrong skin mesh ID)");
        require(store.packDigest()==expected,
                "Indexed character geometry and motion do not match (pack digest differs, recook the pair together)");
        // The skin's vertex array may be absent from an entire level.
        // CharacterView performs the exact count check before binding it.
        return size_t{};
    },[&](Rig rig,InfluenceTable influences,std::vector<CharacterPart> parts,uint64_t bytes,
           std::vector<CharacterSource> sources,MorphShapes morphs,std::vector<CharacterTrack> tracks) {
        return std::shared_ptr<const CharacterMotion>(new CharacterMotion(std::move(rig),std::move(influences),
            std::move(parts),bytes,store.packDigest(),std::move(sources),std::move(morphs),std::move(tracks)));
    });
}

} // namespace cosmic::content
