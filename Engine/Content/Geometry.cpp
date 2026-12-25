#include "Accessor.h"
#include "ChannelIO.h"
#include "SkinDecode.h"

namespace cosmic::content::detail {
namespace {
using namespace accessor;

struct SkinStreams {
    Stream joints,weights;
    uint32_t active(uint32_t row) const {
        const auto* w=weights.get(row);
        uint32_t count{};
        for (unsigned i=0;i<4;++i) {
            const auto* value=w+i*weights.width;
            count+=weights.width==4 ? load<float>(value)>0 : integer(value,weights.width)!=0;
        }
        return count;
    }
};

// A single set keeps the original lane order, including inactive lanes.
// With multiple sets, compact only zero weights. Validate and normalize once
// across the entire vertex, including influences after the first four.
Influence decodeInfluence(std::span<const SkinStreams> sets,uint32_t limit,uint32_t row,
                          bool& renormalized,std::span<JointWeight> extra,
                          std::span<uint32_t> seen,uint32_t stamp) {
    Influence out;
    uint32_t nonzero{};
    uint64_t sum{};
    double total{};
    bool floating{};
    for (const auto& [joints,weights]:sets) {
        const auto* j=joints.get(row);
        const auto* w=weights.get(row);
        for (unsigned i=0;i<4;++i) {
            const auto joint=integer(j+i*joints.width,joints.width);
            require(joint<limit,"Joint index outside the skin palette");
            float value{};
            if (weights.width==4) {
                value=load<float>(w+i*4);
                floating=true;
            } else {
                const auto code=integer(w+i*weights.width,weights.width);
                // 255*257=65535. Check even mixed UNORM widths exactly.
                sum+=weights.width==1 ? 257u*code : code;
                value=float(code)/(weights.width==1 ? 255.f : 65535.f);
            }
            require(value>=0 && value<=1,"Invalid skin weight");
            if (sets.size()>1) {
                if (value==0) continue;
                require(seen[joint]!=stamp,"Repeated non-zero joint influence");
                seen[joint]=stamp;
            } else if (value>0) {
                for (unsigned k=0;k<i;++k)
                    require(joint!=out.joints[k] || out.weights[k]==0,"Repeated non-zero joint influence");
            }
            const auto lane=sets.size()==1 ? i : nonzero;
            if (lane<4) {
                out.joints[lane]=joint;
                out.weights[lane]=value;
            } else {
                require(lane-4<extra.size(),"Inconsistent additional skin influences");
                extra[lane-4]={joint,value};
            }
            total+=value;
            nonzero+=value>0;
        }
    }
    require(total>0,"A skinned vertex needs at least one positive weight");
    if (floating) renormalized|=std::abs(total-1.0)>2e-7*nonzero;
    else require(sum==65535,"Integer skin weights must sum to one after normalization");
    out.weights/=float(total);
    for (auto& w:extra) w.weight/=float(total);
    return out;
}

struct Morph {
    float weight{};
    Stream positions, normals, uv, uv1, colors, tangent;
    std::vector<std::pair<int,Stream>> moreUV;
};

// An inactive morph is still part of the selected source. Resolve its
// storage through the same buffer and meshopt paths as an active one,
// without allocating vertex streams or changing the rest-geometry key.
void retainMorph(Gltf& scene,Provenance& origin,const cgltf_accessor& data) {
    if (data.buffer_view) scene.view(*data.buffer_view,origin);
    if (data.is_sparse) {
        scene.view(*data.sparse.indices_buffer_view,origin);
        scene.view(*data.sparse.values_buffer_view,origin);
    }
}

// Auxiliary attributes use exactly the same corner expansion as the
// standard material attributes. This preserves sparse and indexed paint
// when flat normals require duplicating a vertex.
struct ChannelCopy {
    VertexChannel channel;
    Stream source;
    size_t offset{};
    void write(VertexChannels& target,uint32_t dst,uint32_t src) const {
        source.copy(src,channel.rows,channel.columns,
                    target.storage.data()+offset+size_t(dst)*source.width*channel.rows*channel.columns);
    }
};

struct Section {
    Stream positions, normals, uv, uv1, colors, indices;
    std::vector<SkinStreams> skinSets;
    Bytes dual,ordered;
    std::vector<ChannelCopy> channels;
    std::unique_ptr<DecodedPrimitive> compressed;
    std::vector<Morph> morphs;
    cgltf_primitive_type topology{};
    Mapping mapping, alternate;
    Stream tangent;
    std::vector<std::pair<Mapping,Stream>> moreUV;
    uint32_t firstVertex{}, firstIndex{}, count{}, vertices{};
    bool renormalized{},deferFlatNormals{};

    MeshTopology mode() const noexcept {
        switch (topology) {
        case cgltf_primitive_type_points:
            return normals.count ? MeshTopology::Points : MeshTopology::UnlitPoints;
        case cgltf_primitive_type_lines:
        case cgltf_primitive_type_line_strip:
        case cgltf_primitive_type_line_loop:
            return normals.count ? MeshTopology::Lines : MeshTopology::UnlitLines;
        default: return MeshTopology::Triangles;
        }
    }

    bool flat() const noexcept { return !normals.count && mode()==MeshTopology::Triangles; }

    // Enumerate source corners in point, segment or triangle-list order.
    // Keep repeated corners just like an indexed triangle list. Connector
    // triangles consume strip parity, carry auxiliary attributes and may
    // constitute an entire material range, even when they cover no pixels.
    template<class Emit>
    void corners(std::stop_token stop, Emit emit) const {
        const auto size = indices.count ? indices.count : positions.count;
        uint32_t a{}, b{};
        for (uint32_t i=0; i<size; ++i) {
            if (!(i&65535)) checkStop(stop);
            const auto c = indices.count ? integer(indices.get(i),indices.width) : i;
            require(c<positions.count && (!indices.count || c!=(UINT32_MAX>>(32-indices.width*8))),
                    "Invalid glTF primitive index");
            if (topology==cgltf_primitive_type_line_strip || topology==cgltf_primitive_type_line_loop) {
                if (!i) a=c;
                else { emit(b); emit(c); }
                b=c;
                if (i==size-1 && topology==cgltf_primitive_type_line_loop) { emit(b); emit(a); }
                continue;
            }
            if (topology==cgltf_primitive_type_triangles || topology==cgltf_primitive_type_points ||
                topology==cgltf_primitive_type_lines) {
                emit(c);
                continue;
            }
            if (!i) { a=c; continue; }
            if (i>=2) {
                const bool reverse=topology==cgltf_primitive_type_triangle_strip && (i&1);
                emit(reverse ? b : a);
                emit(reverse ? a : b);
                emit(c);
            }
            if (i>1 && topology==cgltf_primitive_type_triangle_strip) a=b;
            b=c;
        }
    }

    // An imported flat-normal section may expand a source point into
    // several vertices. Allocate and map the raw influence ranges before
    // any section starts writing normalized vertex streams in parallel.
    void prepareOrdered(SkinDecode& skin,std::stop_token stop) const {
        if (ordered.empty()) return;
        const auto rowsBytes=size_t(positions.count)*sizeof(OrderedSkin);
        const auto bytes=ordered.subspan(rowsBytes);
        const auto entry=[&](uint32_t src) {
            return load<OrderedSkin>(ordered.data()+size_t(src)*sizeof(OrderedSkin));
        };
        size_t used{};
        for (uint32_t i=0;i<positions.count;++i) {
            if (!(i&65535)) checkStop(stop);
            const auto v=entry(i);
            if (!v.count) require(v==OrderedSkin{},"Invalid empty ordered skin row");
            else {
                require(v.first==used && v.count<=skin.jointCount && v.count<=bytes.size()/sizeof(double)-used,
                        "Invalid ordered skin weight range");
                used+=v.count;
            }
        }
        require(used && used==bytes.size()/sizeof(double),"Invalid ordered skin data length");
        auto& table=skin.influences;
        uint32_t dst=firstVertex;
        auto map=[&](uint32_t src) {
            if (!(dst&65535)) checkStop(stop);
            auto& row=table.ordered[dst++];
            row=entry(src);
            if (!row.count) return;
            require(row.count<=UINT32_MAX-table.rawWeights.size(),"Too many ordered skin weights");
            const auto size=size_t(row.count)*sizeof(double);
            skin.charge(size);
            const auto from=size_t(row.first)*sizeof(double);
            row.first=uint32_t(table.rawWeights.size());
            table.rawWeights.resize(size_t(row.first)+row.count);
            std::memcpy(table.rawWeights.data()+row.first,bytes.data()+from,size);
        };
        if (flat()) corners(stop,map);
        else for (uint32_t i=0;i<vertices;++i) map(i);
    }

    void countAdditional(std::span<uint32_t> ends,uint32_t& offset,std::stop_token stop) const {
        auto row=ends.subspan(firstVertex,vertices);
        if (skinSets.size()<2) {
            std::ranges::fill(row,offset);
            return;
        }
        uint32_t dst{};
        auto countRow=[&](uint32_t source) {
            if (!(dst&65535)) checkStop(stop);
            uint64_t active{};
            for (const auto& set:skinSets) active+=set.active(source);
            if (active>4) {
                require(active-4<=UINT32_MAX-offset,"Too many additional skin influences");
                offset+=uint32_t(active-4);
            }
            row[dst++]=offset;
        };
        if (!flat()) for (uint32_t i=0;i<vertices;++i) countRow(i);
        else corners(stop,countRow);
    }

    void write(Geometry& out, SkinDecode* skin, std::stop_token stop) {
        const auto transform=[](const Mapping& m) {
            const float cosine=std::cos(m.rotation), sine=std::sin(m.rotation);
            const auto matrix=glm::mat2(cosine,sine,-sine,cosine);
            const bool direct=m.rotation==0 && m.offset==glm::vec2(0) && m.scale==glm::vec2(1);
            return [=](glm::vec2 uv) { return direct ? uv : m.offset+matrix*(m.scale*uv); };
        };
        const auto primaryUV=transform(mapping), secondaryUV=transform(alternate);
        std::vector<uint32_t> seen(skinSets.size()>1 ? skin->jointCount : 0);
        std::vector<decltype(transform(mapping))> uvTransforms;
        for (const auto& entry:moreUV) uvTransforms.push_back(transform(entry.first));
        const auto stride=out.uvStride();
        const auto writeAttributes=[&](uint32_t dst, uint32_t src) {
            for (const auto& channel:channels) channel.write(out.channels,dst,src);
            if (skin) {
                auto& table=skin->influences;
                const auto index=firstVertex+dst;
                std::span<JointWeight> extra;
                if (!table.ends.empty()) {
                    const auto first=index ? table.ends[index-1] : 0u;
                    extra=std::span(table.extra).subspan(first,table.ends[index]-first);
                }
                table.rows[index]=decodeInfluence(skinSets,skin->jointCount,src,renormalized,extra,seen,dst+1);
                if (!dual.empty()) table.dual[index]=load<float>(dual.data()+size_t(src)*sizeof(float));
                if (!ordered.empty()) table.validateOrdered(index,skin->jointCount);
            }
            if (tangent.count) {
                const auto attribute=tangent.color(src);
                glm::vec3 direction(attribute);
                for (const auto& morph:morphs)
                    if (morph.tangent.count) direction+=morph.weight*morph.tangent.xyz(src);
                require(std::isfinite(glm::dot(direction,direction)) && std::abs(attribute.w)==1,
                        "Invalid tangent direction or handedness");
                // Preserve exact authored vectors. Normalize and orthogonalize
                // only after interpolation in the transformed surface frame.
                out.tangents[firstVertex+dst]=glm::vec4(direction,attribute.w);
            }
            for (size_t k=0;k<moreUV.size();++k) {
                const auto& [coordinates,stream]=moreUV[k];
                auto value=stream.uv(src);
                for (const auto& morph:morphs)
                    for (const auto& [set,delta]:morph.moreUV)
                        if (set==coordinates.texcoord) value+=morph.weight*delta.uv(src);
                out.additionalUV[size_t(firstVertex+dst)*stride+k]=uvTransforms[k](value);
            }
            if (!out.colors.empty()) {
                auto color=colors.color(src);
                for (const auto& morph:morphs)
                    if (morph.colors.count) color+=morph.weight*morph.colors.color(src,0.f);
                for (int i=0;i<4;++i) require(std::isfinite(color[i]),"Invalid morphed vertex color");
                out.colors[firstVertex+dst]=glm::clamp(color,glm::vec4(0),glm::vec4(1));
            }
        };
        const auto vertex = [&](uint32_t index) {
            auto p = positions.xyz(index);
            auto n = normals.count ? normals.xyz(index) : glm::vec3(0,0,1);
            auto source=uv.uv(index), secondary=uv1.uv(index);
            for (const auto& morph:morphs) {
                if (morph.positions.count) p+=morph.weight*morph.positions.xyz(index);
                if (morph.normals.count) n+=morph.weight*morph.normals.xyz(index);
                if (morph.uv.count) source+=morph.weight*morph.uv.uv(index);
                if (morph.uv1.count) secondary+=morph.weight*morph.uv1.uv(index);
            }
            if (normals.count && (normals.width<4 || !morphs.empty())) {
                // A morphed direction can cancel at an exact key. Use
                // the same undeformed basis as animated shape sampling.
                if (n==glm::vec3(0) && !morphs.empty()) n=normals.xyz(index);
                const auto square=glm::dot(n,n);
                if (square>0 && std::isfinite(square)) n=glm::normalize(n);
                else {
                    require(n!=glm::vec3(0),"Zero glTF source normal");
                    n=glm::vec3(glm::normalize(glm::dvec3(n)));
                }
            }
            if (alternate.texcoord==mapping.texcoord) secondary=source;
            return Vertex{p,n,primaryUV(source),secondaryUV(secondary)};
        };
        auto* data = out.vertices.data()+firstVertex;
        if (!flat())
            for (uint32_t i = 0; i < vertices; ++i) {
                if (!(i&65535)) checkStop(stop);
                data[i] = vertex(i);
                writeAttributes(i,i);
            }
        uint32_t corner{};
        corners(stop,[&](uint32_t index) {
            const auto i=corner++;
            out.indices[firstIndex+i] = firstVertex+(flat() ? i : index);
            if (flat()) {
                // glTF specifies flat normals when the attribute is absent.
                // Split shared corners so adjacent faces remain independent.
                data[i] = vertex(index);
                writeAttributes(i,index);
                if (i%3 != 2 || deferFlatNormals) return;
                const auto p = data[i-2].position;
                const auto cross = glm::cross(data[i-1].position-p,data[i].position-p);
                const auto length = glm::length(cross);
                glm::vec3 direction;
                if (length>0 && std::isfinite(length)) direction=cross/length;
                else {
                    // Compute again before declaring a collapsed face.
                    // Finite float positions can underflow or overflow
                    // during cross products and squared-length tests.
                    const auto origin=glm::dvec3(p);
                    const auto wide=glm::cross(glm::dvec3(data[i-1].position)-origin,
                                               glm::dvec3(data[i].position)-origin);
                    // A truly zero-area face contributes no samples. Keep
                    // its corners addressable, including in skinned meshes.
                    direction=wide==glm::dvec3(0) ? glm::vec3(0,0,1) : glm::vec3(glm::normalize(wide));
                }
                data[i].normal = data[i-1].normal = data[i-2].normal = direction;
            }
        });
    }
};

// Keep source-space bases for affected attributes. Reversing an authored
// rest pose would lose precision, clamped color, normalized directions or
// zero texture scales. The same projection runs at import and at playback.
struct MorphCapture {
    SkinDecode& skin;
    const Section& source;
    MorphSection& section;
    std::stop_token stop;
    std::vector<uint32_t> corners;
    std::vector<std::pair<uint32_t,uint32_t>> bySource;

    uint32_t original(uint32_t row) const { return corners.empty() ? row : corners[row]; }

    void read(std::vector<float>& data,const Stream& stream,uint32_t width,
              std::span<const uint32_t> rows,bool base) const {
        const auto count=rows.empty() ? source.vertices : rows.size();
        skin.charge(count*width*sizeof(float));
        data.resize(count*width);
        for (size_t i=0;i<count;++i) {
            if (!(i&65535)) checkStop(stop);
            const auto* p=stream.get(original(rows.empty() ? uint32_t(i) : rows[i]));
            for (uint32_t j=0;j<width;++j) {
                // VEC3 color implies alpha 1 in the base and 0 in a target.
                const auto value=j*stream.width<stream.element ? stream.component(p+j*stream.width)
                                                               : (base ? 1.f : 0.f);
                require(std::isfinite(value),"Non-finite morph attribute");
                data[i*width+j]=value;
            }
        }
    }

    // Sparse accessors without a base buffer contain implicit zeroes.
    // Expand only their edited vertices when flat shading splits corners.
    std::vector<uint32_t> sparseRows(const Stream& stream) {
        if (!corners.empty() && bySource.empty()) {
            bySource.reserve(corners.size());
            for (uint32_t row=0;row<corners.size();++row) bySource.emplace_back(corners[row],row);
            std::ranges::sort(bySource);
        }
        std::vector<uint32_t> rows;
        for (size_t offset=0;offset<stream.keys.size();offset+=stream.keyWidth) {
            if (!(offset&65535)) checkStop(stop);
            const auto vertex=integer(stream.keys.data()+offset,stream.keyWidth);
            if (corners.empty()) rows.push_back(vertex);
            else {
                const auto range=std::ranges::equal_range(bySource,vertex,{},&decltype(bySource)::value_type::first);
                for (auto item:range) rows.push_back(item.second);
            }
        }
        if (!corners.empty()) std::ranges::sort(rows);
        return rows;
    }

    template<class Select> void attribute(uint32_t channel,const Stream& base,Select select,
                                           const Mapping& mapping={}) {
        if (!base.count) return;
        MorphAttribute* capture=nullptr;
        for (uint32_t index=0;index<source.morphs.size();++index) {
            const auto* stream=select(source.morphs[index]);
            if (!stream || !stream->count) continue;
            std::vector<uint32_t> rows;
            if (stream->base.empty()) {
                if (stream->keys.empty()) continue;
                rows=sparseRows(*stream);
                if (rows.empty()) continue;
                if (rows.size()==source.vertices) rows.clear();
            }
            if (!capture) {
                skin.charge(sizeof(MorphAttribute));
                capture=&section.attributes.emplace_back();
                capture->channel=channel;
                capture->offset=mapping.offset;
                capture->scale=mapping.scale;
                capture->rotation=mapping.rotation;
                read(capture->base,base,capture->width(),{},true);
            }
            skin.charge(sizeof(MorphDelta)+rows.size()*sizeof(uint32_t));
            auto& delta=capture->deltas.emplace_back();
            delta.target=index;
            if (!rows.empty()) delta.rows=std::move(rows);
            read(delta.values,*stream,capture->width(),delta.rows,false);
        }
    }

    void capture() {
        section.vertices=source.vertices;
        section.indices=source.count;
        section.flat=source.flat();
        if (source.morphs.empty()) return;
        if (section.flat && (source.indices.count || source.topology!=cgltf_primitive_type_triangles)) {
            corners.reserve(source.vertices);
            source.corners(stop,[&](auto index) { corners.push_back(index); });
            require(corners.size()==source.vertices,"Invalid morph corner expansion");
        }
        using A=MorphAttribute;
        attribute(A::position,source.positions,[](const Morph& m){return &m.positions;});
        attribute(A::normal,source.normals,[](const Morph& m){return &m.normals;});
        attribute(A::tangent,source.tangent,[](const Morph& m){return &m.tangent;});
        attribute(A::color,source.colors,[](const Morph& m){return &m.colors;});
        attribute(A::uv,source.uv,[](const Morph& m){return &m.uv;},source.mapping);
        if (source.alternate.texcoord==source.mapping.texcoord)
            attribute(A::uv+1,source.uv,[](const Morph& m){return &m.uv;},source.alternate);
        else attribute(A::uv+1,source.uv1,[](const Morph& m){return &m.uv1;},source.alternate);
        for (uint32_t slot=0;slot<source.moreUV.size();++slot) {
            const auto& [mapping,base]=source.moreUV[slot];
            attribute(A::uv+2+slot,base,[&](const Morph& m) -> const Stream* {
                for (const auto& [set,delta]:m.moreUV) if (set==mapping.texcoord) return &delta;
                return nullptr;
            },mapping);
        }
    }
};
} // namespace

Mesh geometry(Builder& output, Gltf& scene, const Selection& selection,const cgltf_mesh& sourceMesh,
              std::span<const Part> parts,
              SkinDecode* animated, std::span<const float> morphs) {
    auto* skin=animated && animated->jointCount ? animated : nullptr;
    const bool dynamic=animated && animated->morphCount;
    require(!dynamic || animated->morphCount==morphs.size(),"Wrong animated morph rest width");
    Mesh mesh{selection.id,selection.materials};
    mesh.origin.files.push_back(scene.file);
    Hasher hash;
    hash.field(skin ? "Skinned triangle mesh 1" : "Rigid triangle mesh 1");
    // A skinned placement (including a joint-driven rigid attachment)
    // has its own output stream even when the bind vertices are identical.
    if (animated) {
        hash.field("Animated placement 1");
        hash.scalar(mesh.id);
    }
    Reader read{scene,mesh.origin,hash};
    std::vector<Section> sections;
    sections.reserve(parts.size());
    uint32_t vertices{}, indices{};
    bool colored{}, tangents{}, morphed{}, dracoFallback{}, typed{};
    size_t uvStride{};
    uint64_t morphWork{},geometryBytes{},channelBytes{};
    for (auto part : parts) {
        checkStop(output.stop);
        const auto& p = *part.primitive;
        require(p.type>=cgltf_primitive_type_points && p.type<=cgltf_primitive_type_triangle_fan,
                "Invalid glTF primitive mode");
        // A node's static morph deltas act in bind space. Apply them to
        // the vertex attributes before skinning, just as on rigid geometry.
        // Animation channels affecting these weights are checked in decodeRig.
        require(!p.targets_count || (dynamic ? animated->morphCount==p.targets_count :
                (morphs.empty() || morphs.size()==p.targets_count)),"Inconsistent morph weight count");
        morphed|=p.targets_count>0;
        std::vector<std::array<const cgltf_accessor*,2>> pairs;
        for (const auto& a : std::span(p.attributes,p.attributes_count)) {
            const std::string_view name(a.name);
            if (a.type == cgltf_attribute_type_color) {
                require(a.index>=0 && name=="COLOR_"+std::to_string(a.index),"Invalid color attribute name");
            }
            else if (a.type==cgltf_attribute_type_texcoord)
                require(a.index>=0 && name=="TEXCOORD_"+std::to_string(a.index),"Invalid texture attribute name");
            else if (name=="TANGENT") tangents=true;
            else if (a.type==cgltf_attribute_type_joints || a.type==cgltf_attribute_type_weights) {
                const bool joints=a.type==cgltf_attribute_type_joints;
                require(a.index>=0 && size_t(a.index)<p.attributes_count/2 &&
                        name==(joints ? "JOINTS_" : "WEIGHTS_")+std::to_string(a.index),
                        "Invalid skin attribute index");
                if (size_t(a.index)>=pairs.size()) pairs.resize(size_t(a.index)+1);
                auto& input=pairs[a.index][joints ? 0 : 1];
                require(!input,"Duplicate skin attribute");
                input=a.data;
            } else require(name=="POSITION" || name=="NORMAL" || a.type==cgltf_attribute_type_custom,
                           "Unsupported vertex attribute");
        }
        const auto* positions = cgltf_find_accessor(&p,cgltf_attribute_type_position,0);
        const auto* normals = cgltf_find_accessor(&p,cgltf_attribute_type_normal,0);
        const auto mapping=part.mapping.value_or(Mapping{});
        const auto* uv = cgltf_find_accessor(&p,cgltf_attribute_type_texcoord,mapping.texcoord);
        const auto alternate=part.secondary.value_or(Mapping{mapping.texcoord==1 ? 0 : 1});
        const auto* uv1 = cgltf_find_accessor(&p,cgltf_attribute_type_texcoord,alternate.texcoord);
        require(positions && (!part.mapping || uv) && (!part.secondary || uv1),
                "Missing position or selected texture coordinates");
        auto& next = sections.emplace_back();
        if (p.has_draco_mesh_compression) {
            next.compressed=scene.compressed(p,mesh.origin);
            dracoFallback|=!next.compressed;
        }
        read.decoded=next.compressed.get();
        const auto* elements=read.decoded ? &read.decoded->indices : p.indices;
        const auto size = elements ? elements->count : positions->count;
        next.topology = read.decoded ? cgltf_primitive_type_triangles : p.type;
        const auto width=elementWidth(next.mode());
        require(size>=width,"Too few elements to form the requested glTF primitive");
        typed|=width!=3;
        next.mapping = mapping;
        next.alternate = alternate;
        const auto hashMapping=[&](const Mapping& m) {
            hash.scalar(m.texcoord);
            hash.scalar(m.offset.x);
            hash.scalar(m.offset.y);
            hash.scalar(m.scale.x);
            hash.scalar(m.scale.y);
            hash.scalar(m.rotation);
        };
        if (mapping!=Mapping{}) {
            hash.field("Texture mapping 1");
            hashMapping(mapping);
        }
        if (part.secondary) {
            hash.field("Texture mapping 2");
            hashMapping(alternate);
        }
        if (next.topology!=cgltf_primitive_type_triangles) {
            hash.field(width==3 ? "Triangle expansion 2" : "Point and line topology 1");
            hash.scalar(uint32_t(p.type));
        }
        next.positions = read.read(positions,cgltf_type_vec3,Use::Position);
        next.normals = read.read(normals,cgltf_type_vec3,Use::Normal);
        if (const auto* tangent=cgltf_find_accessor(&p,cgltf_attribute_type_tangent,0)) {
            require(tangent->count==positions->count,"Expected a tangent at each vertex");
            hash.field("Vertex tangent 1");
            next.tangent=read.read(tangent,cgltf_type_vec4,Use::Normal);
        }
        if (const auto* colors=cgltf_find_accessor(&p,cgltf_attribute_type_color,0)) {
            require((colors->type==cgltf_type_vec3 || colors->type==cgltf_type_vec4) &&
                    colors->count==positions->count,"Expected an RGB or RGBA color at each vertex");
            hash.field("Vertex color 1");
            hash.scalar(uint32_t(colors->type));
            next.colors=read.read(colors,colors->type,Use::Color);
            // A neutral multiplier needs no storage. Validate the entire
            // source stream, including vertices not used by an index.
            for (uint32_t i=0; i<next.colors.count; ++i) {
                if (!(i&65535)) checkStop(output.stop);
                const auto color=next.colors.color(i);
                require(glm::all(glm::greaterThanEqual(color,glm::vec4(0))) &&
                        glm::all(glm::lessThanEqual(color,glm::vec4(1))),"Invalid glTF vertex color");
                colored|=color!=glm::vec4(1);
            }
        }
        next.uv = read.read(uv,cgltf_type_vec2);
        // Distinct sets can alias their base accessor yet have different
        // morph displacements. Only share when the semantic also matches.
        next.uv1 = read.read(alternate.texcoord==mapping.texcoord ? nullptr : uv1,cgltf_type_vec2);
        if (!part.additional.empty()) {
            hash.field("Additional texture coordinates 1");
            hash.scalar(uint32_t(part.additional.size()));
            uvStride=std::max(uvStride,part.additional.size());
            for (const auto& m:part.additional) {
                const auto* set=cgltf_find_accessor(&p,cgltf_attribute_type_texcoord,m.texcoord);
                require(set && set->count==positions->count,"Missing or incomplete texture coordinates");
                hashMapping(m);
                next.moreUV.emplace_back(m,read.read(set,cgltf_type_vec2));
            }
        }
        next.indices = read.read(elements,cgltf_type_scalar);
        size_t count = size;
        if (next.topology==cgltf_primitive_type_line_loop) count=size*2;
        else if (next.topology==cgltf_primitive_type_line_strip) count=(size-1)*2;
        else if (width==3 && next.topology!=cgltf_primitive_type_triangles) count=(size-2)*3;
        const auto vertexCount = next.flat() ? count : positions->count;
        require(count && count%width==0 && count <= UINT32_MAX-indices && vertexCount <= UINT32_MAX-vertices,
                "Invalid primitive list size");
        checkSize(geometryBytes,vertexCount*sizeof(Vertex)+count*sizeof(uint32_t)+sizeof(MeshRange));
        const auto auxiliary=[&](const cgltf_attribute& a) {
            switch (a.type) {
            case cgltf_attribute_type_texcoord:
                return a.index!=mapping.texcoord && a.index!=alternate.texcoord &&
                       !std::ranges::any_of(part.additional,[&](const auto& m){return m.texcoord==a.index;});
            case cgltf_attribute_type_color: return a.index!=0;
            case cgltf_attribute_type_custom: return true;
            case cgltf_attribute_type_joints:
            case cgltf_attribute_type_weights: return !skin;
            default: return false;
            }
        };
        auto preserve=[&](const cgltf_attribute& a,uint32_t target) {
            require(a.data && a.data->count==positions->count,"Inconsistent auxiliary vertex count");
            const auto shape=a.data->type;
            const auto columns=channelColumns(shape);
            const auto rows=uint32_t(cgltf_num_components(shape))/columns;
            const bool base=target==VertexChannel::base;
            auto usage=Use::Custom;
            if (a.type==cgltf_attribute_type_color) {
                require(shape==cgltf_type_vec3 || shape==cgltf_type_vec4,"Expected RGB or RGBA vertex channel");
                usage=base ? Use::Color : Use::ColorDelta;
            } else if (a.type==cgltf_attribute_type_texcoord) {
                require(shape==cgltf_type_vec2,"Expected a two-component texture coordinate channel");
                usage=base ? Use::Mesh : Use::UvDelta;
            } else if (a.type==cgltf_attribute_type_joints || a.type==cgltf_attribute_type_weights) {
                require(base && shape==cgltf_type_vec4,"Invalid auxiliary skin channel");
                usage=a.type==cgltf_attribute_type_joints ? Use::Joints : Use::Weights;
            } else require(std::string_view(a.name).starts_with("_"),"Invalid custom vertex channel name");
            const VertexChannel channel{uint32_t(sections.size()-1),vertices,uint32_t(vertexCount),target,
                                        channelScalar(a.data->component_type),rows,columns,
                                        a.data->normalized!=0,a.name,{}};
            const auto bytes=channelStorage(channel);
            checkSize(geometryBytes,bytes);
            channelBytes+=bytes;
            hash.field("Auxiliary vertex channel 1");
            hash.field(channel.semantic);
            hash.scalar(target);
            hash.scalar(uint32_t(shape));
            next.channels.push_back({channel,read.read(a.data,shape,usage)});
        };
        for (const auto& a:std::span(p.attributes,p.attributes_count))
            if (auxiliary(a)) preserve(a,VertexChannel::base);
        // The extension encodes the primitive's attributes only. A
        // morph target has its own independent accessor interpretation.
        read.decoded=nullptr;
        for (size_t t=0;t<p.targets_count;++t) {
            checkStop(output.stop);
            const auto& target=p.targets[t];
            const auto attributes=std::span(target.attributes,target.attributes_count);
            for (const auto& a:attributes) if (auxiliary(a)) {
                require(t<VertexChannel::base,"Invalid auxiliary morph target");
                preserve(a,uint32_t(t));
            }
            if (!dynamic && (morphs.empty() || morphs[t]==0)) {
                for (const auto& a:attributes) retainMorph(scene,mesh.origin,*a.data);
                continue;
            }
            if (!dynamic) checkSize(morphWork,vertexCount*sizeof(glm::vec3));
            auto& delta=next.morphs.emplace_back();
            delta.weight=morphs.empty() ? 0.f : morphs[t];
            require(std::isfinite(delta.weight),"Invalid morph weight");
            hash.field(dynamic ? "Animated morph 1" : "Static morph 1");
            hash.scalar(delta.weight);
            for (const auto& a:attributes) {
                if (auxiliary(a)) continue;
                const auto* base=cgltf_find_accessor(&p,a.type,a.index);
                require(base && a.data->count==positions->count,"Missing or inconsistent base for a morph target");
                hash.field(std::string_view(a.name));
                const auto type=a.data->component_type;
                if (a.type!=cgltf_attribute_type_texcoord && a.type!=cgltf_attribute_type_color)
                    require(type==cgltf_component_type_r_32f || (scene.quantized &&
                            (type==cgltf_component_type_r_8 || type==cgltf_component_type_r_16)),
                            "Morph displacements require floating-point or signed quantized values");
                if (a.type==cgltf_attribute_type_position && std::string_view(a.name)=="POSITION")
                    delta.positions=read.read(a.data,cgltf_type_vec3,Use::Position);
                else if (a.type==cgltf_attribute_type_normal && std::string_view(a.name)=="NORMAL")
                    delta.normals=read.read(a.data,cgltf_type_vec3,Use::Normal);
                else if (a.type==cgltf_attribute_type_texcoord) {
                    const bool extra=std::ranges::any_of(part.additional,[&](const auto& m){return m.texcoord==a.index;});
                    if (a.index!=mapping.texcoord && a.index!=alternate.texcoord && !extra) {
                        retainMorph(scene,mesh.origin,*a.data);
                        continue;
                    }
                    auto stream=read.read(a.data,cgltf_type_vec2,Use::UvDelta);
                    if (a.index==mapping.texcoord) delta.uv=stream;
                    else if (a.index==alternate.texcoord) delta.uv1=stream;
                    if (extra) delta.moreUV.emplace_back(a.index,stream);
                } else if (a.type==cgltf_attribute_type_color && std::string_view(a.name)=="COLOR_0") {
                    require(a.data->type==cgltf_type_vec3 || a.data->type==cgltf_type_vec4,
                            "Expected RGB or RGBA color displacements");
                    hash.scalar(uint32_t(a.data->type));
                    delta.colors=read.read(a.data,a.data->type,Use::ColorDelta);
                    colored=true;
                } else if (a.type==cgltf_attribute_type_tangent)
                    delta.tangent=read.read(a.data,cgltf_type_vec3,Use::Normal);
                else throw std::invalid_argument("Invalid morph attribute "+std::string(a.name));
            }
        }
        if (!skin) for (const auto& [joints,weights]:pairs)
            require(joints && weights,"Incomplete auxiliary joints or weights");
        if (const auto* view=scene.orderedWeights(p)) {
            next.ordered=scene.view(*view,mesh.origin);
            hash.field("Ordered skin weights 1");
            hash.field(next.ordered);
        }
        if (const auto* view=scene.dualWeights(p)) {
            next.dual=scene.view(*view,mesh.origin);
            hash.field("Dual quaternion weights 1");
            hash.field(next.dual);
            for (size_t i=0;i<next.dual.size();i+=sizeof(float)) {
                if (!(i&262143)) checkStop(output.stop);
                const auto weight=load<float>(next.dual.data()+i);
                require(weight>=0 && weight<=1,"Invalid dual quaternion weight");
            }
        }
        if (skin) {
            read.decoded=next.compressed.get();
            require(!pairs.empty(),"Missing skin joints and weights");
            skin->charge(vertexCount*sizeof(Influence));
            for (const auto& [joints,weights]:pairs) {
                require(joints && weights && joints->count==positions->count && weights->count==positions->count,
                        "Expected consecutive pairs of joints and weights for each position");
                next.skinSets.push_back({read.read(joints,cgltf_type_vec4,Use::Joints),
                                         read.read(weights,cgltf_type_vec4,Use::Weights)});
            }
        }
        next.firstVertex = vertices;
        next.firstIndex = indices;
        next.count = uint32_t(count);
        next.vertices = uint32_t(vertexCount);
        vertices += next.vertices;
        indices += next.count;
    }
    if (typed) checkSize(geometryBytes,sections.size()*sizeof(MeshTopology));
    if (colored) checkSize(geometryBytes,vertices*sizeof(glm::vec4));
    if (dracoFallback) output.noticeFor(selection.name,"uses the supplied uncompressed Draco fallback.");
    if (morphed && !dynamic) output.noticeFor(selection.name,"bakes the selected rest pose. Morph weights are not editable.");
    if (tangents) checkSize(geometryBytes,vertices*sizeof(glm::vec4));
    if (uvStride) checkSize(geometryBytes,vertices*uvStride*sizeof(glm::vec2));
    Bytes normalPayload;
    bool reordered{};
    if (const auto* view=scene.morphNormals(sourceMesh)) {
        require(view->size==size_t(vertices)*sizeof(MorphCorner),"Wrong morph normal vertex count");
        normalPayload=scene.view(*view,mesh.origin);
        hash.field("Generated polygon normals 1");
        hash.field(normalPayload);
        for (size_t i=0;i<parts.size();++i) {
            const auto original=uint32_t(parts[i].primitive-sourceMesh.primitives);
            reordered|=original!=i;
            hash.scalar(original);
        }
    }
    mesh.origin.inputs = hash.finish();
    // The weights are decoded alongside vertices. Never reuse just one half.
    const auto* old = !skin && !dynamic && output.previous ? output.previous->mesh(mesh.id) : nullptr;
    const bool unchanged=old && old->origin.inputs == mesh.origin.inputs;
    if (!skin && !dynamic && output.shared) {
        const auto& known = output.shared->geometry;
        if (auto it = known.find(mesh.origin.inputs.bytes); it != known.end()) {
            mesh.data = it->second;
            if (unchanged) ++output.stats.meshesReused;
            return mesh;
        }
    }
    // Validate the size of every mesh but only reserve storage for a
    // distinct physical stream. Bindings, provenance and IDs stay separate.
    checkSize(output.used,geometryBytes);
    if (unchanged) {
        mesh.data = old->data;
        ++output.stats.meshesReused;
        if (output.shared) output.shared->geometry.emplace(mesh.origin.inputs.bytes,mesh.data);
        return mesh;
    }
    auto data = std::make_shared<Geometry>();
    if (skin) {
        auto& table=skin->influences;
        table.rows.resize(vertices);
        if (std::ranges::any_of(sections,[](const Section& part){return !part.ordered.empty();})) {
            skin->charge(size_t(vertices)*sizeof(OrderedSkin));
            table.ordered.resize(vertices);
            for (const auto& section:sections) section.prepareOrdered(*skin,output.stop);
            if (table.rawWeights.empty()) table.ordered.clear();
        }
        if (std::ranges::any_of(sections,[](const Section& part){return !part.dual.empty();})) {
            skin->charge(size_t(vertices)*sizeof(float));
            table.dual.resize(vertices);
        }
        if (std::ranges::any_of(sections,[](const Section& part){return part.skinSets.size()>1;})) {
            // Reserve disjoint ranges before parallel decoding, including
            // flat-normal corner splitting. Only positive weights use space.
            std::vector<uint32_t> ends(vertices);
            uint32_t additional{};
            for (const auto& section:sections) section.countAdditional(ends,additional,output.stop);
            if (additional) {
                skin->charge(ends.size()*sizeof(uint32_t)+uint64_t(additional)*sizeof(JointWeight));
                table.ends=std::move(ends);
                table.extra.resize(additional);
            }
        }
    }
    std::shared_ptr<MorphShape> projected;
    if (dynamic) {
        const auto before=animated->used;
        animated->charge(morphShapeCost+sections.size()*sizeof(MorphSection));
        auto shape=std::make_shared<MorphShape>();
        shape->mesh=mesh.id;
        shape->uvStride=uint32_t(uvStride);
        shape->colors=colored;
        shape->tangents=tangents;
        shape->targetNames=animated->targetNames;
        shape->sections.reserve(sections.size());
        for (auto& section:sections) {
            checkStop(output.stop);
            auto& target=shape->sections.emplace_back();
            MorphCapture{*animated,section,target,output.stop}.capture();
            section.deferFlatNormals=target.flat && !target.attributes.empty() &&
                target.attributes.front().channel==MorphAttribute::position;
            section.morphs.clear();
        }
        shape->sourceInputs=mesh.origin.inputs;
        animated->shapeBytes=animated->used-before;
        projected=std::move(shape);
    }
    if (channelBytes) {
        data->channels.storage.reserve(size_t(channelBytes));
        for (auto& section:sections) {
            std::ranges::sort(section.channels,{},[](const auto& c) {
                return std::pair{c.channel.semantic,c.channel.target};
            });
            for (auto& c:section.channels)
                c.offset=writeChannel(data->channels,c.channel);
        }
    }
    data->vertices.resize(vertices);
    if (colored) data->colors.resize(vertices);
    if (tangents) data->tangents.assign(vertices,glm::vec4(0));
    if (uvStride) data->additionalUV.assign(vertices*uvStride,glm::vec2(0));
    data->indices.resize(indices);
    data->sections.reserve(sections.size());
    if (typed) data->topologies.reserve(sections.size());
    for (const auto& section : sections) {
        data->sections.push_back({section.firstIndex,section.count});
        if (typed) data->topologies.push_back(section.mode());
    }
    if (indices >= 65536 && sections.size() > 1)
        output.run(sections.size(),[&](size_t i) { sections[i].write(*data,skin,output.stop); });
    else for (auto& section : sections) section.write(*data,skin,output.stop);
    if (!normalPayload.empty()) {
        if (projected) {
            animated->charge(normalPayload.size());
            animated->shapeBytes+=normalPayload.size();
        }
        std::vector<uint32_t> remap;
        if (reordered) {
            // A reimport can reorder material slots while preserving the
            // project's binding order. Source polygons span those slots.
            std::vector<const Section*> original(parts.size());
            for (size_t i=0;i<parts.size();++i)
                original[parts[i].primitive-sourceMesh.primitives]=&sections[i];
            remap.reserve(vertices);
            for (const auto* part:original)
                for (uint32_t i=0;i<part->vertices;++i) remap.push_back(part->firstVertex+i);
        }
        auto normals=readMorphNormals(normalPayload,remap,output.stop);
        validateMorphTopology(normals,*data,output.stop);
        if (projected) projected->normals=std::move(normals);
        else generateMorphNormals(normals,data->vertices,{},output.stop);
    }
    if (projected) {
        projectMorph(*projected,morphs,{data->vertices,data->tangents,data->colors,data->additionalUV},{},output.stop);
        projected->geometry=morphGeometry(*data,output.stop);
        if (!animated->namedTargets)
            projected->targetNames=ambiguousMorphTargets(*projected,output.stop);
        projected->provenance=morphIdentity(*projected,morphs,output.stop,animated->targetOrder);
        mesh.origin.inputs=projected->provenance;
        animated->shapes.push_back(std::move(projected));
    }
    if (skin && std::ranges::any_of(sections,&Section::renormalized))
        output.noticeFor(selection.name,"normalizes non-unit floating-point skin weights while preserving their ratios.");
    mesh.data = std::move(data);
    if (output.shared) output.shared->geometry.emplace(mesh.origin.inputs.bytes,mesh.data);
    return mesh;
}

} // namespace cosmic::content::detail
