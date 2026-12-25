#include "SkinDecode.h"

#include <cstring>

namespace cosmic::content::detail {

// The converter emits one output vertex per original polygon corner.
// Normal owners are vertex IDs in polygon order, independent of material
// order. Compact them once so a pose only needs one accumulator per group.
MorphNormals readMorphNormals(Bytes payload,std::span<const uint32_t> remap,std::stop_token stop) {
    MorphNormals result;
    const auto count=payload.size()/sizeof(MorphCorner);
    require(count && count<MorphCorner::end && payload.size()==count*sizeof(MorphCorner) &&
            (remap.empty() || remap.size()==count),"Invalid morph normal layout");
    std::vector<uint32_t> owners(count,UINT32_MAX);
    result.corners.resize(count);
    std::memcpy(result.corners.data(),payload.data(),payload.size());
    size_t i{};
    for (auto& corner:result.corners) {
        if (!(i++&65535)) checkStop(stop);
        const auto vertex=corner.index(),owner=corner.group;
        const bool stroke=owner==UINT32_MAX;
        require(vertex<count && (stroke || owner<count) && owners[vertex]==UINT32_MAX,
                "Unknown or repeated polygon corner");
        if (stroke) {
            // A point or line has no polygon normal to generate. Reserve
            // its place in the vertex permutation without creating a group.
            owners[vertex]=UINT32_MAX-1;
        } else if (vertex==owner) {
            corner.group=result.groups++;
            owners[vertex]=corner.group;
        } else {
            require(owners[owner]<result.groups,"A smoothing group needs an earlier, direct owner");
            corner.group=owners[owner];
            owners[vertex]=UINT32_MAX-1;
        }
        if (!remap.empty()) corner.vertex=remap[vertex]|(corner.vertex&MorphCorner::end);
    }
    return result;
}

namespace {
void inspect(const MorphNormals& normals,size_t vertices,uint64_t indices,const Geometry* mesh,std::stop_token stop) {
    if (normals.corners.empty()) {
        require(!normals.groups,"Missing polygon corners");
        return;
    }
    require(vertices==normals.corners.size() && vertices<MorphCorner::end &&
            normals.groups && normals.groups<=vertices,"Invalid polygonal normal dimensions");
    struct Face { uint32_t width,remaining; };
    std::vector<uint32_t> faces(vertices,UINT32_MAX);
    std::vector<Face> layout;
    uint32_t face{},next{},count{},visited{};
    uint64_t expected{};
    bool stroke{};
    for (const auto& corner:normals.corners) {
        const auto vertex=corner.index();
        if (!(visited++&65535)) checkStop(stop);
        const bool marker=corner.group==UINT32_MAX;
        require(vertex<vertices && faces[vertex]==UINT32_MAX && (marker || corner.group<=next) &&
                (!count || stroke==marker),"Invalid polygonal normal corner or smoothing group");
        if (corner.group==next) ++next;
        stroke=marker;
        faces[vertex]=face;
        ++count;
        if (corner.last()) {
            require(stroke ? count<=2 : count>=3,"Invalid morph primitive width");
            // A point or line has one source element. Each polygon triangulates
            // to (N-2) faces while retaining its pre-split smoothing groups.
            const uint32_t width=stroke ? count : 3;
            const uint32_t entries=stroke ? 1 : count-2;
            if (mesh) layout.push_back({width,entries});
            expected+=uint64_t(entries)*width;
            count=0;
            ++face;
        }
    }
    require(!count && next==normals.groups && indices==expected,
            "Incomplete polygon or inconsistent primitive indices");
    if (!mesh) return;
    size_t cursor{};
    for (size_t section=0;section<mesh->sections.size();++section) {
        const auto range=mesh->sections[section];
        const auto mode=mesh->topology(section);
        require(range.firstIndex==cursor && validElements(mode,range.indexCount) &&
                range.indexCount<=mesh->indices.size()-cursor,"Invalid morph normal section");
        const auto width=elementWidth(mode);
        const size_t end=cursor+range.indexCount;
        for (;cursor<end;cursor+=width) {
            if (!(cursor&65535)) checkStop(stop);
            const auto* item=mesh->indices.data()+cursor;
            require(item[0]<vertices,"Invalid morph normal source index");
            const auto polygon=faces[item[0]];
            auto& shape=layout[polygon];
            require(shape.remaining && shape.width==width,"Inconsistent morph normal primitive");
            for (uint32_t j=1;j<width;++j)
                require(item[j]<vertices && faces[item[j]]==polygon &&
                        (width==3 || item[0]!=item[j]),"A primitive crosses source polygons");
            --shape.remaining;
        }
    }
    require(cursor==indices,"Incomplete morph normal index stream");
}

// Evaluate the source face in its original winding before the artist's
// smoothing groups are applied. Triangulation diagonals are irrelevant.
glm::dvec3 faceNormal(std::span<const MorphCorner> face,std::span<const Vertex> vertices) {
    auto point=[&](size_t i) { return glm::dvec3(vertices[face[i].index()].position); };
    if (face.size()==3) return glm::cross(point(1)-point(0),point(2)-point(0));
    if (face.size()==4) return glm::cross(point(2)-point(0),point(3)-point(1));
    glm::dvec3 result{};
    for (size_t i=0;i<face.size();++i) {
        const auto a=point(i),b=point(i+1==face.size() ? 0 : i+1);
        result.x+=(a.y-b.y)*(a.z+b.z);
        result.y+=(a.z-b.z)*(a.x+b.x);
        result.z+=(a.x-b.x)*(a.y+b.y);
    }
    return result;
}
} // namespace

void validateMorphNormals(const MorphNormals& groups,size_t vertices,uint64_t indices,std::stop_token stop) {
    inspect(groups,vertices,indices,nullptr,stop);
}

void validateMorphTopology(const MorphNormals& groups,const Geometry& data,std::stop_token stop) {
    inspect(groups,data.vertices.size(),data.indices.size(),&data,stop);
}

void generateMorphNormals(const MorphNormals& groups,std::span<Vertex> vertices,
                          std::span<glm::dvec3> scratch,std::stop_token stop) {
    if (!groups.groups) return;
    std::vector<glm::dvec3> temporary;
    if (scratch.empty()) {
        temporary.resize(groups.groups);
        scratch=temporary;
    }
    require(scratch.size()==groups.groups,"Wrong morph smoothing workspace size");
    std::ranges::fill(scratch,glm::dvec3(0));
    const auto corners=std::span(groups.corners);
    size_t first{};
    for (size_t i=0;i<corners.size();++i) {
        if (!(i&65535)) checkStop(stop);
        if (!corners[i].last()) continue;
        if (corners[i].group==UINT32_MAX) {
            first=i+1;
            continue;
        }
        const auto polygon=corners.subspan(first,i+1-first);
        const auto area=faceNormal(polygon,vertices);
        for (const auto& corner:polygon) scratch[corner.group]+=area;
        first=i+1;
    }
    size_t visited{};
    for (auto& sum:scratch) {
        if (!(visited++&65535)) checkStop(stop);
        const auto length=glm::length(sum);
        require(std::isfinite(length),"Non-finite polygonal morph normal");
        if (length>0) sum/=length;
    }
    for (const auto& corner:corners) {
        if (!(visited++&65535)) checkStop(stop);
        if (corner.group==UINT32_MAX) continue;
        const auto normal=scratch[corner.group];
        // A collapsed group has no direction. Retain its bound normal.
        if (normal!=glm::dvec3(0)) vertices[corner.index()].normal=glm::vec3(normal);
    }
}
} // namespace cosmic::content::detail
