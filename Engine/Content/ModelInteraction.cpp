#include "ModelInteraction.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace cosmic::content {
namespace {

using glm::dvec3;

bool finite(dvec3 p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

struct Probe {
    dvec3 start,dir;
    double radius,limit;
    std::optional<NodeHit> best;

    bool touches(const InstanceData& row) const {
        double enter=0,exit=limit;
        for (int i=0;i<3;++i) {
            const double lo=double(row.lower[i])-radius,hi=double(row.upper[i])+radius;
            if (dir[i]==0) {
                if (start[i]<lo || start[i]>hi) return false;
                continue;
            }
            const double a=(lo-start[i])/dir[i],b=(hi-start[i])/dir[i];
            enter=std::max(enter,std::min(a,b));
            exit=std::min(exit,std::max(a,b));
            if (enter>exit) return false;
        }
        return true;
    }

    void accept(NodeHit hit,double distance) {
        if (!(distance>=0 && distance<=limit) || !std::isfinite(distance)) return;
        if (best && distance==limit && best->object<=hit.object) return;
        limit=hit.distance=distance;
        hit.point=start+distance*dir;
        best=hit;
    }

    // Work in world space so mirrored, nonuniform or zero scales do
    // not require inverse transforms. A collapsed face has no area.
    void triangle(NodeHit hit,dvec3 a,dvec3 b,dvec3 c) {
        const dvec3 ab=b-a,ac=c-a,perp=glm::cross(dir,ac);
        const double det=glm::dot(ab,perp);
        if (!det) return;
        const dvec3 delta=start-a;
        const double u=glm::dot(delta,perp)/det;
        if (!(u>=0 && u<=1)) return;
        const dvec3 edge=glm::cross(delta,ab);
        const double v=glm::dot(dir,edge)/det;
        if (!(v>=0 && u+v<=1)) return;
        accept(hit,glm::dot(ac,edge)/det);
    }

    void point(NodeHit hit,dvec3 a) {
        const dvec3 delta=a-start;
        const double center=glm::dot(delta,dir);
        const dvec3 offset=delta-center*dir;
        const double chord=radius*radius-glm::dot(offset,offset);
        if (chord<0) return;
        const double half=std::sqrt(chord);
        if (center+half>=0) accept(hit,std::max(0.,center-half));
    }

    void line(NodeHit hit,dvec3 a,dvec3 b) {
        point(hit,a);
        point(hit,b);
        const dvec3 edge=b-a;
        const double extent=glm::length(edge);
        if (!extent) return;
        const auto axis=edge/extent;
        const auto offset=start-a;
        const double slope=glm::dot(dir,axis),base=glm::dot(offset,axis);
        const auto radial=offset-base*axis,travel=dir-slope*axis;
        const double c=glm::dot(radial,radial)-radius*radius;
        if (c<=0 && base>=0 && base<=extent) {
            accept(hit,0);
            return;
        }
        const double rate=glm::dot(travel,travel);
        if (rate==0) return;
        const double center=-glm::dot(travel,radial)/rate;
        const auto near=radial+center*travel;
        const double chord=(radius*radius-glm::dot(near,near))/rate;
        if (chord<0) return;
        const double distance=center-std::sqrt(chord),along=base+slope*distance;
        if (along>=0 && along<=extent) accept(hit,distance);
    }
};
} // namespace

std::optional<NodeHit> interact(const NodeRay& query,const scene::Session& scene,
                                const scene::Publication& publication,const RenderScene& target,
                                std::span<const Mesh> meshes) {
    const auto& d=query.direction;
    const auto length=std::hypot(d.x,d.y,d.z);
    if (!finite(query.origin) || !std::isfinite(length) || !length || !(query.reach>=0) ||
        !(query.radius>=0 && query.radius<=std::numeric_limits<float>::max()) ||
        (query.action!=NodeAction::Select && query.action!=NodeAction::Hover))
        throw std::invalid_argument("Invalid interaction ray");
    if (!publication.matches(scene,target)) throw std::logic_error("Publish the current scene before hit testing");
    Probe probe{query.origin,query.direction/length,query.radius,query.reach,{}};
    const auto disabled=query.action==NodeAction::Select ? scene::Object::unselectable : scene::Object::unhoverable;
    const auto& rows=scene.document().objects;
    const auto visibility=scene.visibilityFlags();
    for (size_t i=0;i<rows.size();++i) {
        const auto& object=rows[i];
        if (!object.mesh || (!visibility.empty() && visibility[i])) continue;
        const auto id=object.transform.id;
        const auto handle=target.find({id,0});
        if (!handle) throw std::logic_error("Missing mesh publication");
        const auto& instance=target.instance(*handle);
        if (!probe.touches(instance) || (publication.nodeFlags(id)&disabled)) continue;
        const auto asset=object.mesh->asset;
        const auto entry=std::ranges::lower_bound(meshes,asset,{},&Mesh::id);
        if (entry==meshes.end() || entry->id!=asset || !entry->data)
            throw std::invalid_argument("Missing interaction geometry");
        const auto& data=*entry->data;
        const auto& mesh=target.meshAsset(instance.identity.z);
        if (mesh.primitiveCount!=data.sections.size())
            throw std::invalid_argument("Wrong section count in interaction geometry");
        for (uint32_t j=0;j<mesh.primitiveCount;++j) {
            const auto part=mesh.firstPrimitive+j;
            const auto section=data.sections[j];
            const auto width=elementWidth(data.topology(j));
            const auto* layout=target.deformation();
            const auto* shape=layout ? layout->section(part) : nullptr;
            const auto pose=shape ? target.posedSection(part) : std::span<const Vertex>{};
            if (!width || section.indexCount%width || target.primitive(part).range.indexCount!=section.indexCount)
                throw std::invalid_argument("Wrong interaction topology");
            const auto point=[&](uint32_t k) {
                const auto& v=shape ? pose[shape->indices.at(k)-shape->firstVertex] :
                                    data.vertices.at(data.indices.at(section.firstIndex+k));
                return dvec3(instance.world*glm::vec4(v.position,1));
            };
            for (uint32_t k=0;k<section.indexCount;k+=width) {
                const NodeHit hit{id,j,k/width};
                if (width==3) probe.triangle(hit,point(k),point(k+1),point(k+2));
                else if (width==2) probe.line(hit,point(k),point(k+1));
                else probe.point(hit,point(k));
            }
        }
    }
    return probe.best;
}

} // namespace cosmic::content
