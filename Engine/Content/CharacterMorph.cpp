#include "SkinDecode.h"

namespace cosmic::content {
namespace detail {
namespace {
using A=MorphAttribute;

void checkValues(std::span<const float> values,std::stop_token stop) {
    for (size_t i=0;i<values.size();++i) {
        if (!(i&65535)) checkStop(stop);
        require(std::isfinite(values[i]),"Invalid morph value");
    }
}

void validateAttribute(const MorphAttribute& a,const MorphShape& shape,const MorphSection& section,
                       size_t targets,std::stop_token stop) {
    require(a.channel<A::uv+2+shape.uvStride && (a.channel!=A::normal || !section.flat) &&
            (a.channel!=A::color || shape.colors) && (a.channel!=A::tangent || shape.tangents) &&
            (a.channel>=A::uv || (a.scale==glm::vec2(1) && a.offset==glm::vec2(0) && a.rotation==0)) &&
            std::isfinite(a.scale.x) && std::isfinite(a.scale.y) && std::isfinite(a.offset.x) &&
            std::isfinite(a.offset.y) && std::isfinite(a.rotation),"Invalid morph attribute");
    require(a.base.size()==size_t(section.vertices)*a.width() && !a.deltas.empty(),"Invalid morph base stream");
    checkValues(a.base,stop);
    uint32_t first{};
    for (const auto& delta:a.deltas) {
        require(delta.target>=first && delta.target<targets && delta.rows.size()<section.vertices,
                "Invalid morph target or sparse vertex count");
        first=delta.target+1;
        const auto count=delta.rows.empty() ? section.vertices : delta.rows.size();
        require(delta.values.size()==count*a.width(),"Invalid morph delta stream");
        uint32_t next{};
        for (auto row:delta.rows) {
            require(row>=next && row<section.vertices,"Invalid sparse morph vertex");
            next=row+1;
        }
        checkValues(delta.values,stop);
    }
}

void checkStreams(const MorphShape& shape,const Mesh& mesh,std::stop_token stop,bool verify=false) {
    require(mesh.data && mesh.id==shape.mesh,"Missing morph mesh");
    const bool page=mesh.origin.inputs==Digest{};
    require(page || mesh.origin.inputs==shape.provenance,"Stale morph geometry revision");
    const auto& data=*mesh.data;
    const auto vertices=data.vertices.size();
    require(data.sections.size()==shape.sections.size() && vertices &&
            data.tangents.size()==(shape.tangents ? vertices : 0) &&
            data.colors.size()==(shape.colors ? vertices : 0) &&
            data.additionalUV.size()==vertices*shape.uvStride,"Wrong morph stream layout");
    size_t cursor{};
    for (size_t i=0;i<shape.sections.size();++i) {
        const auto& range=data.sections[i];
        require(range.firstIndex==cursor && range.indexCount==shape.sections[i].indices,
                "Stale morph section range");
        cursor+=range.indexCount;
    }
    require(cursor==data.indices.size(),"Wrong morph index count");
    // Indexed geometry pages omit authoring metadata. Compare the actual
    // resident arrays before granting the same revision as a full load.
    if (page || verify) require(morphGeometry(data,stop)==shape.geometry,"Stale morph geometry data");
}

void hashArray(Hasher& hash,const auto& data,std::stop_token stop) {
    const auto bytes=std::as_bytes(std::span(data));
    hash.scalar(uint64_t(bytes.size()));
    for (size_t begin=0;begin<bytes.size();begin+=MiB) {
        checkStop(stop);
        hash.raw(bytes.data()+begin,std::min<size_t>(MiB,bytes.size()-begin));
    }
}

// Operate directly in the destination stream. In particular there is no
// target-by-vertex scratch product. Sparse targets only touch listed rows.
template<class Get>
void apply(const MorphAttribute& a,std::span<const float> weights,uint32_t vertices,Get get,std::stop_token stop) {
    const auto width=a.width();
    for (uint32_t i=0;i<vertices;++i) {
        if (!(i&65535)) checkStop(stop);
        auto& dst=get(i);
        for (uint32_t j=0;j<width;++j) dst[j]=a.base[size_t(i)*width+j];
    }
    if (weights.empty()) return;
    for (const auto& delta:a.deltas) {
        const auto weight=weights[delta.target];
        if (!weight) continue;
        const auto count=delta.rows.empty() ? vertices : uint32_t(delta.rows.size());
        for (uint32_t i=0;i<count;++i) {
            if (!(i&65535)) checkStop(stop);
            auto& dst=get(delta.rows.empty() ? i : delta.rows[i]);
            for (uint32_t j=0;j<width;++j) dst[j]+=weight*delta.values[size_t(i)*width+j];
        }
    }
}

template<class T> void checkFinite(const T& value) {
    for (int j=0;j<value.length();++j)
        require(std::isfinite(value[j]),"Non-finite posed morph attribute");
}

void flatNormals(std::span<Vertex> vertices,const MorphAttribute& positions,std::stop_token stop) {
    auto base=[&](size_t i) {
        const auto* p=positions.base.data()+i*3;
        return glm::dvec3(p[0],p[1],p[2]);
    };
    for (size_t i=0;i<vertices.size();i+=3) {
        if (!(i&65535)) checkStop(stop);
        auto point=[&](size_t j){return glm::dvec3(vertices[i+j].position);};
        auto normal=glm::cross(point(1)-point(0),point(2)-point(0));
        // A disappearing face may collapse exactly at an authored key.
        // It has no surface there. Retain the source direction when one
        // exists and keep the unused zero-area triangle's inputs finite.
        if (normal==glm::dvec3(0)) normal=glm::cross(base(i+1)-base(i),base(i+2)-base(i));
        if (normal==glm::dvec3(0)) normal.z=1;
        vertices[i].normal=vertices[i+1].normal=vertices[i+2].normal=glm::vec3(glm::normalize(normal));
    }
}
} // namespace

Digest morphGeometry(const Geometry& data,std::stop_token stop) {
    Hasher hash;
    hash.field("Cosmic.animation.bind.1");
    hashArray(hash,data.vertices,stop);
    hashArray(hash,data.indices,stop);
    hashArray(hash,data.sections,stop);
    hashArray(hash,data.tangents,stop);
    hashArray(hash,data.colors,stop);
    hashArray(hash,data.additionalUV,stop);
    return hash.finish();
}

// Without a complete set of unique names, equal counts and rest weights
// do not identify the controls. Bind saved poses to the ordered target
// deltas, independently of material, clip and project mesh identifiers.
Digest ambiguousMorphTargets(const MorphShape& shape,std::stop_token stop) {
    Hasher hash;
    hash.field("Cosmic.animation.unnamed-targets.1");
    hash.field(shape.targetNames);
    hash.scalar(uint32_t(shape.sections.size()));
    for (const auto& section:shape.sections) {
        hash.scalar(section.vertices);
        hash.scalar(uint32_t(section.attributes.size()));
        for (const auto& attr:section.attributes) {
            hash.scalar(attr.channel);
            hash.scalar(uint32_t(attr.deltas.size()));
            for (const auto& delta:attr.deltas) {
                hash.scalar(delta.target);
                hashArray(hash,delta.rows,stop);
                hashArray(hash,delta.values,stop);
            }
        }
    }
    return hash.finish();
}

// The geometry revision binds the exact animated inputs as well as the
// projected default pose. Equal rest vertices alone do not identify
// a set of shape controls, even when counts and mesh IDs are unchanged.
Digest morphIdentity(const MorphShape& shape,std::span<const float> rest,std::stop_token stop,
                     std::span<const uint32_t> targetOrder) {
    Hasher hash;
    hash.field("Cosmic.animation.shape.1");
    hash.field(shape.sourceInputs);
    hash.field(shape.geometry);
    hash.field(shape.targetNames);
    hash.scalar(shape.mesh);
    hash.scalar(shape.uvStride);
    hash.scalar(uint32_t(shape.colors));
    hash.scalar(uint32_t(shape.tangents));
    auto stream=[&](const auto& data) { hashArray(hash,data,stop); };
    stream(rest);
    if (!targetOrder.empty()) {
        hash.field("Cosmic.animation.target-order.1");
        hashArray(hash,targetOrder,stop);
    }
    if (shape.normals.groups) {
        hash.field("Cosmic.animation.smoothing.1");
        hash.scalar(shape.normals.groups);
        stream(shape.normals.corners);
    }
    hash.scalar(uint32_t(shape.sections.size()));
    for (const auto& section:shape.sections) {
        hash.scalar(section.vertices);
        hash.scalar(section.indices);
        hash.scalar(uint32_t(section.flat));
        hash.scalar(uint32_t(section.attributes.size()));
        for (const auto& a:section.attributes) {
            hash.scalar(a.channel);
            hash.raw(&a.offset,sizeof(glm::vec2));
            hash.raw(&a.scale,sizeof(glm::vec2));
            hash.scalar(a.rotation);
            stream(a.base);
            hash.scalar(uint32_t(a.deltas.size()));
            for (const auto& delta:a.deltas) {
                hash.scalar(delta.target);
                stream(delta.rows);
                stream(delta.values);
            }
        }
    }
    return hash.finish();
}

const MorphShape* MorphAccess::find(const CharacterMotion& motion,scene::AssetId mesh) noexcept {
    const auto& list=shapes(motion);
    const auto found=std::ranges::lower_bound(list,mesh,{},[](const auto& item) { return item->mesh; });
    return found!=list.end() && (*found)->mesh==mesh ? found->get() : nullptr;
}

void validateMorphs(const animation::Rig& rig,std::span<const CharacterPart> parts,const MorphShapes& morphs,
                    std::stop_token stop) {
    if (rig.morphs().rest.empty()) {
        require(morphs.empty(),"Unexpected morph mesh");
        return;
    }
    std::vector<uint8_t> bound(rig.nodes().size());
    for (const auto& clip:rig.clips())
        for (const auto& track:clip.channels)
            if (track.property==animation::Property::Weights) bound[track.node]=1;
    size_t index{};
    for (const auto& part:parts) {
        const auto targets=rig.restWeights(part.rigNode).size();
        if (!targets) continue;
        require(bound[part.rigNode]==1 && targets<=maxSections && index<morphs.size() && morphs[index] &&
                morphs[index]->mesh==part.mesh,"Invalid animated morph placement");
        bound[part.rigNode]=2;
        const auto& shape=*morphs[index++];
        require(shape.uvStride<=maxVertexTextureCoordinates-2 && !shape.sections.empty() &&
                shape.sections.size()<=maxSections,"Invalid animated morph section count");
        uint64_t vertices{},indices{};
        for (const auto& section:shape.sections) {
            checkStop(stop);
            require(section.vertices && section.indices && (!section.flat || section.indices%3==0) &&
                    (!section.flat || section.vertices==section.indices),"Invalid morph section dimensions");
            vertices+=section.vertices;
            indices+=section.indices;
            require(!shape.normals.groups || !section.flat,"Conflicting flat and polygonal morph normals");
            uint32_t first{};
            for (const auto& entry:section.attributes) {
                require(entry.channel>=first,"Duplicate or unordered morph attributes");
                require(!shape.normals.groups || entry.channel!=MorphAttribute::normal,
                        "Conflicting generated and authored morph normals");
                validateAttribute(entry,shape,section,targets,stop);
                first=entry.channel+1;
            }
        }
        require(vertices==part.vertices,"Wrong number of morph vertices");
        validateMorphNormals(shape.normals,vertices,indices,stop);
    }
    require(index==morphs.size(),"Unexpected animated morph placement");
    for (uint32_t i=0;i<bound.size();++i)
        require(bound[i]==2 || rig.restWeights(i).empty(),"Missing animated morph placement");
}

void validateMorphMesh(const MorphShape& shape,const Mesh& mesh,std::stop_token stop) {
    checkStreams(shape,mesh,stop,true);
    const auto& data=*mesh.data;
    size_t base{},cursor{};
    for (size_t i=0;i<shape.sections.size();++i) {
        const auto& section=shape.sections[i];
        const auto& range=data.sections[i];
        require(range.firstIndex==cursor && validElements(data.topology(i),range.indexCount) &&
                (!section.flat || data.topology(i)==MeshTopology::Triangles) &&
                range.indexCount<=data.indices.size()-cursor &&
                (!section.flat || range.indexCount==section.vertices),"Invalid morph section");
        for (uint32_t j=0;j<range.indexCount;++j) {
            if (!(j&65535)) checkStop(stop);
            const auto v=data.indices[cursor++];
            require(v>=base && v<base+section.vertices && (!section.flat || v==base+j),
                    "Morph index outside its source section");
        }
        base+=section.vertices;
    }
    require(cursor==data.indices.size() && base==data.vertices.size(),"Wrong morph topology");
    validateMorphTopology(shape.normals,data,stop);
}

void projectMorph(const MorphShape& shape,std::span<const float> local,MorphStreams result,
                  std::span<glm::vec3> positions,std::stop_token stop) {
    size_t base{};
    const bool narrow=!positions.empty();
    for (const auto& section:shape.sections) {
        checkStop(stop);
        const auto count=section.vertices;
        const auto vertices=narrow ? std::span<Vertex>{} : result.vertices.subspan(base,count);
        for (const auto& a:section.attributes) {
            if (narrow && a.channel!=A::position) break;
            if (a.channel==A::position) {
                auto point=[&](uint32_t i) -> glm::vec3& {
                    return narrow ? positions[base+i] : vertices[i].position;
                };
                apply(a,local,count,point,stop);
                for (uint32_t i=0;i<count;++i) checkFinite(point(i));
                if (!narrow && section.flat) flatNormals(vertices,a,stop);
            } else if (a.channel==A::normal) {
                apply(a,local,count,[&](uint32_t i) -> auto& {return vertices[i].normal;},stop);
                for (uint32_t i=0;i<count;++i) {
                    auto& normal=vertices[i].normal;
                    checkFinite(normal);
                    if (normal==glm::vec3(0)) {
                        const auto* p=a.base.data()+size_t(i)*3;
                        normal={p[0],p[1],p[2]};
                    }
                    require(normal!=glm::vec3(0),"Zero morph base normal");
                    normal=glm::vec3(glm::normalize(glm::dvec3(normal)));
                }
            } else if (a.channel==A::tangent) {
                auto values=result.tangents.subspan(base,count);
                apply(a,local,count,[&](uint32_t i) -> auto& {return values[i];},stop);
                for (const auto& value:values) checkFinite(value);
            } else if (a.channel==A::color) {
                auto values=result.colors.subspan(base,count);
                apply(a,local,count,[&](uint32_t i) -> auto& {return values[i];},stop);
                for (auto& value:values) {
                    checkFinite(value);
                    value=glm::clamp(value,glm::vec4(0),glm::vec4(1));
                }
            } else {
                const auto channel=a.channel-A::uv;
                auto coordinate=[&](uint32_t i) -> glm::vec2& {
                    if (!channel) return vertices[i].uv;
                    if (channel==1) return vertices[i].uv1;
                    return result.additionalUV[(base+i)*shape.uvStride+channel-2];
                };
                apply(a,local,count,coordinate,stop);
                const float c=std::cos(a.rotation),s=std::sin(a.rotation);
                const auto matrix=glm::mat2(c,s,-s,c);
                const bool direct=a.rotation==0 && a.offset==glm::vec2(0) && a.scale==glm::vec2(1);
                for (uint32_t i=0;i<count;++i) {
                    auto& uv=coordinate(i);
                    if (!direct) uv=a.offset+matrix*(a.scale*uv);
                    checkFinite(uv);
                }
            }
        }
        base+=count;
    }
    if (!narrow) generateMorphNormals(shape.normals,result.vertices,result.normalSums,stop);
}

namespace {
void sample(const CharacterMotion& motion,const Mesh& mesh,std::span<const float> weights,MorphStreams result,
            std::span<glm::vec3> positions,bool narrow,std::stop_token stop) {
    checkStop(stop);
    const auto* shape=MorphAccess::find(motion,mesh.id);
    const auto* part=motion.part(mesh.id);
    require(shape && part && mesh.data && mesh.data->vertices.size()==part->vertices,
            "Invalid animated morph mesh");
    checkStreams(*shape,mesh,stop);
    const auto& layout=motion.rig().morphs();
    require(weights.empty() || weights.size()==layout.rest.size(),"Wrong morph pose size");
    const auto rest=motion.rig().restWeights(part->rigNode);
    auto local=weights.empty() ? rest : weights.subspan(layout.offsets[part->rigNode],rest.size());
    checkValues(local,stop);
    const auto& data=*mesh.data;
    if (narrow) {
        require(positions.size()==part->vertices,"Wrong morph position output size");
        for (size_t i=0;i<positions.size();++i) {
            if (!(i&65535)) checkStop(stop);
            positions[i]=data.vertices[i].position;
        }
    } else {
        require(result.normalSums.empty() || result.normalSums.size()==shape->normals.groups,
                "Wrong morph smoothing workspace size");
        auto copy=[](const auto& source,auto out) {
            require(source.size()==out.size() && (source.empty() || source.data()!=out.data()),
                    "Invalid morph attribute output");
            std::ranges::copy(source,out.begin());
        };
        copy(data.vertices,result.vertices);
        copy(data.tangents,result.tangents);
        copy(data.colors,result.colors);
        copy(data.additionalUV,result.additionalUV);
    }
    // The geometry already holds this exact projection, including the
    // normalization and flat-shading pass, for an authored rest pose.
    if (!std::ranges::equal(rest,local)) projectMorph(*shape,local,result,positions,stop);
}
} // namespace
} // namespace detail

bool CharacterMotion::hasMorphs(scene::AssetId mesh) const noexcept {
    return detail::MorphAccess::find(*this,mesh)!=nullptr;
}

uint32_t CharacterMotion::morphNormalCount(scene::AssetId mesh) const noexcept {
    const auto* shape=detail::MorphAccess::find(*this,mesh);
    return shape ? shape->normals.groups : 0;
}

Mesh CharacterMotion::bindMorph(const Mesh& mesh) const {
    const auto* shape=detail::MorphAccess::find(*this,mesh.id);
    detail::require(shape,"Missing animated morph mesh");
    detail::validateMorphMesh(*shape,mesh,{});
    Mesh binding;
    binding.id=mesh.id;
    binding.data=mesh.data;
    binding.origin.inputs=shape->provenance;
    return binding;
}

void CharacterMotion::morph(const Mesh& mesh,std::span<const float> weights,MorphStreams result,
                            std::stop_token stop) const {
    detail::sample(*this,mesh,weights,result,{},false,stop);
}

void CharacterMotion::morphPositions(const Mesh& mesh,std::span<const float> weights,
                                     std::span<glm::vec3> positions,std::stop_token stop) const {
    detail::sample(*this,mesh,weights,{},positions,true,stop);
}
} // namespace cosmic::content
