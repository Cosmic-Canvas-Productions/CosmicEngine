#pragma once

#include <Core/BodyRules.hpp>

#include "Body.hpp"
#include "Json.h"

#include <vector>

namespace cosmic::scene::json {

inline CosmicVector3 physicsVector(yyjson_val* value) {
    require(yyjson_is_arr(value) && yyjson_arr_size(value)==3,"Expected a physics vector of three numbers");
    return {scalar(yyjson_arr_get(value,0)),scalar(yyjson_arr_get(value,1)),scalar(yyjson_arr_get(value,2))};
}

class BodyReader {
    std::vector<CosmicColliderPart> parts;
    std::vector<CosmicVector3> vertices;
    std::vector<uint32_t> indices;
    std::vector<CosmicJoint> joints;

    CosmicColliderPart shape(yyjson_val* source) {
        const auto type=text(yyjson_obj_get(source,"type"));
        CosmicColliderPart part{};
        part.rotation.w=1;
        if (type=="box") {
            fields(source,{"type","halfExtents"});
            part.shape=COSMIC_BOX;
            part.size=physicsVector(yyjson_obj_get(source,"halfExtents"));
        } else if (type=="sphere") {
            fields(source,{"type","radius"});
            part.shape=COSMIC_SPHERE;
            part.size.x=scalar(yyjson_obj_get(source,"radius"));
        } else if (type=="capsule") {
            fields(source,{"type","radius","halfCylinderLength"});
            part.shape=COSMIC_CAPSULE;
            part.size.x=scalar(yyjson_obj_get(source,"radius"));
            part.size.y=scalar(yyjson_obj_get(source,"halfCylinderLength"));
        } else if (type=="convexHull" || type=="triangleMesh") {
            if (type=="triangleMesh") {
                fields(source,{"type","vertices","indices"});
                part.shape=COSMIC_TRIANGLE_MESH;
                auto* list=yyjson_obj_get(source,"indices");
                require(yyjson_is_arr(list) && yyjson_arr_size(list)<=body::maxIndices-indices.size(),
                        "Invalid collision index list or collision triangle budget exceeded");
                part.indexCount=uint32_t(yyjson_arr_size(list));
                size_t i{},count{};
                yyjson_val* entry{};
                yyjson_arr_foreach(list,i,count,entry) {
                    require(yyjson_is_uint(entry) && yyjson_get_uint(entry)<=UINT32_MAX,
                            "Expected an unsigned collision index");
                    indices.push_back(uint32_t(yyjson_get_uint(entry)));
                }
            } else {
                fields(source,{"type","vertices"});
                part.shape=COSMIC_CONVEX_HULL;
            }
            auto* positions=yyjson_obj_get(source,"vertices");
            require(yyjson_is_arr(positions) && yyjson_arr_size(positions)<=body::maxVertices-vertices.size(),
                    "Invalid collision positions or collision vertex budget exceeded");
            part.vertexCount=uint32_t(yyjson_arr_size(positions));
            size_t i{},count{};
            yyjson_val* entry{};
            yyjson_arr_foreach(positions,i,count,entry) vertices.push_back(physicsVector(entry));
        } else throw std::invalid_argument("Invalid collider type");
        return part;
    }

    void readJoints(yyjson_val* list) {
        require(yyjson_is_arr(list) && yyjson_arr_size(list) && yyjson_arr_size(list)<=body::maxJoints,
                "Invalid joint array or joint budget exceeded");
        size_t i{},count{};
        yyjson_val* item{};
        yyjson_arr_foreach(list,i,count,item) {
            CosmicJoint joint{};
            const auto type=text(yyjson_obj_get(item,"type"));
            if (type=="hinge" || type=="slider") {
                fields(item,{"type","other","pivot","axis","minimum","maximum","friction","collideConnected"});
                joint.kind=type=="hinge" ? COSMIC_HINGE : COSMIC_SLIDER;
                joint.axis=physicsVector(yyjson_obj_get(item,"axis"));
                joint.minimum=scalar(yyjson_obj_get(item,"minimum"));
                joint.maximum=scalar(yyjson_obj_get(item,"maximum"));
                if (auto* friction=yyjson_obj_get(item,"friction")) joint.friction=scalar(friction);
            } else {
                fields(item,{"type","other","pivot","collideConnected"});
                joint.kind=type=="point" ? COSMIC_POINT : type=="fixed" ? COSMIC_FIXED :
                    throw std::invalid_argument("Unknown joint type");
            }
            joint.pivot=physicsVector(yyjson_obj_get(item,"pivot"));
            if (auto* other=yyjson_obj_get(item,"other")) joint.other=readId(other);
            if (auto* value=yyjson_obj_get(item,"collideConnected")) {
                require(yyjson_is_bool(value),"Expected a boolean joint collision flag");
                if (yyjson_get_bool(value)) joint.flags=COSMIC_COLLIDE_CONNECTED;
            }
            joints.push_back(joint);
        }
    }

public:
    CosmicRigidBody read(yyjson_val* source,CosmicMotion motion,uint64_t version) {
        auto* collider=yyjson_obj_get(source,"collider");
        auto* attachments=yyjson_obj_get(source,"joints");
        const auto type=text(yyjson_obj_get(collider,"type"));
        require(version>=7 || (!attachments && (type=="box" || type=="sphere" || type=="capsule")),
                "Joints and complex collision require scene version 7 or later");
        if (attachments) readJoints(attachments);
        if (type!="compound") {
            const auto part=shape(collider);
            if (part.shape>COSMIC_CAPSULE) parts.push_back(part);
            return bodyDefaults(motion,CosmicShape(part.shape),part.size);
        }
        fields(collider,{"type","parts"});
        auto* list=yyjson_obj_get(collider,"parts");
        require(yyjson_is_arr(list) && yyjson_arr_size(list) && yyjson_arr_size(list)<=body::maxParts,
                "Invalid collision part list or part budget exceeded");
        size_t i{},count{};
        yyjson_val* item{};
        yyjson_arr_foreach(list,i,count,item) {
            fields(item,{"position","rotation","shape"});
            auto part=shape(yyjson_obj_get(item,"shape"));
            if (auto* p=yyjson_obj_get(item,"position")) part.position=physicsVector(p);
            if (auto* q=yyjson_obj_get(item,"rotation")) {
                require(yyjson_is_arr(q) && yyjson_arr_size(q)==4,"Expected a collision part rotation [x,y,z,w]");
                part.rotation={scalar(yyjson_arr_get(q,0)),scalar(yyjson_arr_get(q,1)),
                               scalar(yyjson_arr_get(q,2)),scalar(yyjson_arr_get(q,3))};
            }
            parts.push_back(part);
        }
        return bodyDefaults(motion,COSMIC_COMPOUND,{});
    }

    BodyComponent finish(CosmicRigidBody value) const {
        const CosmicBodyGeometry data{parts.data(),vertices.data(),indices.data(),joints.data(),
            uint32_t(parts.size()),uint32_t(vertices.size()),uint32_t(indices.size()),uint32_t(joints.size())};
        if (!parts.empty() || !joints.empty()) value.geometry=&data;
        return BodyComponent(value);
    }
};

inline void writeVector(yyjson_mut_doc* doc,yyjson_mut_val* parent,const char* key,CosmicVector3 v) {
    auto* array=allocated(yyjson_mut_obj_add_arr(doc,parent,key));
    for (auto component:{v.x,v.y,v.z}) allocated(yyjson_mut_arr_add_float(doc,array,component));
}

inline void writeCollider(yyjson_mut_doc* doc,yyjson_mut_val* node,const CosmicRigidBody& settings) {
    const auto* data=settings.geometry;
    uint32_t first=0,base=0;
    const auto write=[&](yyjson_mut_val* target,const CosmicColliderPart& part) {
        const auto size=part.size;
        if (part.shape==COSMIC_BOX) {
            allocated(yyjson_mut_obj_add_str(doc,target,"type","box"));
            writeVector(doc,target,"halfExtents",size);
        } else if (part.shape==COSMIC_SPHERE || part.shape==COSMIC_CAPSULE) {
            allocated(yyjson_mut_obj_add_str(doc,target,"type",part.shape==COSMIC_SPHERE ? "sphere" : "capsule"));
            allocated(yyjson_mut_obj_add_float(doc,target,"radius",size.x));
            if (part.shape==COSMIC_CAPSULE) allocated(yyjson_mut_obj_add_float(doc,target,"halfCylinderLength",size.y));
        } else {
            const bool mesh=part.shape==COSMIC_TRIANGLE_MESH;
            allocated(yyjson_mut_obj_add_str(doc,target,"type",mesh ? "triangleMesh" : "convexHull"));
            auto* vertices=allocated(yyjson_mut_obj_add_arr(doc,target,"vertices"));
            for (uint32_t i=0;i<part.vertexCount;++i) {
                const auto point=data->vertices[base++];
                auto* tuple=allocated(yyjson_mut_arr_add_arr(doc,vertices));
                for (auto component:{point.x,point.y,point.z}) allocated(yyjson_mut_arr_add_float(doc,tuple,component));
            }
            if (mesh) {
                auto* indices=allocated(yyjson_mut_obj_add_arr(doc,target,"indices"));
                for (uint32_t i=0;i<part.indexCount;++i)
                    allocated(yyjson_mut_arr_add_uint(doc,indices,data->indices[first++]));
            }
        }
    };
    auto* collider=allocated(yyjson_mut_obj_add_obj(doc,node,"collider"));
    if (settings.shape==COSMIC_COMPOUND) {
        allocated(yyjson_mut_obj_add_str(doc,collider,"type","compound"));
        auto* list=allocated(yyjson_mut_obj_add_arr(doc,collider,"parts"));
        for (uint32_t i=0;i<data->partCount;++i) {
            const auto& part=data->parts[i];
            auto* item=allocated(yyjson_mut_arr_add_obj(doc,list));
            writeVector(doc,item,"position",part.position);
            auto* rotation=allocated(yyjson_mut_obj_add_arr(doc,item,"rotation"));
            const auto q=part.rotation;
            for (auto component:{q.x,q.y,q.z,q.w}) allocated(yyjson_mut_arr_add_float(doc,rotation,component));
            write(allocated(yyjson_mut_obj_add_obj(doc,item,"shape")),part);
        }
    } else if (settings.shape<=COSMIC_CAPSULE)
        write(collider,{settings.shape,settings.size,{},{},0,0});
    else write(collider,data->parts[0]);
    if (!data || !data->jointCount) return;
    auto* list=allocated(yyjson_mut_obj_add_arr(doc,node,"joints"));
    for (uint32_t i=0;i<data->jointCount;++i) {
        const auto& joint=data->joints[i];
        auto* item=allocated(yyjson_mut_arr_add_obj(doc,list));
        const char* type=joint.kind==COSMIC_HINGE ? "hinge" : joint.kind==COSMIC_SLIDER ? "slider" :
                         joint.kind==COSMIC_POINT ? "point" : "fixed";
        allocated(yyjson_mut_obj_add_str(doc,item,"type",type));
        writeVector(doc,item,"pivot",joint.pivot);
        if (joint.other) addId(doc,item,"other",joint.other);
        if (joint.flags&COSMIC_COLLIDE_CONNECTED) allocated(yyjson_mut_obj_add_bool(doc,item,"collideConnected",true));
        if (joint.kind==COSMIC_HINGE || joint.kind==COSMIC_SLIDER) {
            writeVector(doc,item,"axis",joint.axis);
            allocated(yyjson_mut_obj_add_float(doc,item,"minimum",joint.minimum));
            allocated(yyjson_mut_obj_add_float(doc,item,"maximum",joint.maximum));
            if (joint.friction!=0) allocated(yyjson_mut_obj_add_float(doc,item,"friction",joint.friction));
        }
    }
}

} // namespace cosmic::scene::json
