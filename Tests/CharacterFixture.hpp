#pragma once

#include "ContentFixture.hpp"
#include <Content/Character.hpp>
#include <cstring>

namespace character_test {
using namespace content_test;

inline std::string exampleBytes() {
    std::string data;
    auto vec=[&](float x,float y,float z) { append(data,x); append(data,y); append(data,z); };
    vec(-.5f,0,0); vec(.5f,0,0); vec(.5f,2,0); vec(-.5f,2,0);
    for (auto i : {0,1,2,0,2,3}) append(data,uint16_t(i));
    for (unsigned i=0;i<4;++i) {
        append(data,uint32_t(0x00000100));
        append(data,uint32_t(i<2 ? 0x00ff : i==2 ? 0xff00 : 0x807f));
    }
    for (unsigned j=0;j<2;++j) for (unsigned i=0;i<16;++i)
        append(data,i%5==0 ? 1.f : j==1 && i==13 ? -1.f : 0.f);
    append(data,0.f); append(data,2.f);
    append(data,0x7f000000u); append(data,0x007f0000u);
    vec(0,0,0); vec(0,0,0); vec(2,0,0);
    vec(0,0,0); vec(0,1,0); vec(0,0,0);
    for (int i=0;i<4;++i) vec(0,0,1);
    vec(1,1,1); vec(2,2,2);
    append(data,1u); vec(0,4,0);
    check(data.size()==396,"Unexpected animation fixture dimensions");
    return data;
}

// Ten joints, three attribute sets deliberately out of declaration order.
// Per-position counts are ten, five, one in the last set, and one in the
// first. Omitting normals exercises the flat-shaded corner expansion.
inline std::string extendedBytes() {
    auto bytes=exampleBytes().substr(0,60);
    constexpr uint8_t weights[4][12]{
        {16,16,16,16,16,16,16,16,16,111},
        {16,32,32,32,143},
        {0,0,0,0,0,0,0,0,0,255},
        {255}
    };
    for (unsigned first=0;first<12;first+=4) for (const auto& row:weights) {
        for (unsigned i=first;i<first+4;++i) append(bytes,uint8_t(i<10 ? i : 0));
        for (unsigned i=first;i<first+4;++i) append(bytes,row[i]);
    }
    for (float v:{0.f,1.f,.9f,0.f,0.f,1.9f,0.f,0.f}) append(bytes,v);
    return bytes;
}

inline std::string extendedJson() {
    return R"({
 "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],
 "nodes":[{"mesh":0,"skin":0},{"children":[2,3,4,5,6,7,8,9,10]},
    {"translation":[0.1,0,0]},{"translation":[0.2,0,0]},{"translation":[0.3,0,0]},
    {"translation":[0.4,0,0]},{"translation":[0.5,0,0]},{"translation":[0.6,0,0]},
    {"translation":[0.7,0,0]},{"translation":[0.8,0,0]},{"translation":[0.9,0,0]}],
 "meshes":[{"name":"Fan","primitives":[{"attributes":{"POSITION":0,"WEIGHTS_1":5,"JOINTS_2":6,
     "WEIGHTS_0":3,"JOINTS_1":4,"JOINTS_0":2,"WEIGHTS_2":7},"indices":1,"material":0}]}],
 "materials":[{"doubleSided":true}],
 "skins":[{"skeleton":1,"joints":[1,2,3,4,5,6,7,8,9,10]}],
 "animations":[{"name":"Slide","samplers":[{"input":8,"output":9}],
     "channels":[{"sampler":0,"target":{"node":10,"path":"translation"}}]}],
 "buffers":[{"byteLength":188}],
 "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48},
    {"buffer":0,"byteOffset":48,"byteLength":12},
    {"buffer":0,"byteOffset":60,"byteLength":32,"byteStride":8},
    {"buffer":0,"byteOffset":92,"byteLength":32,"byteStride":8},
    {"buffer":0,"byteOffset":124,"byteLength":32,"byteStride":8},
    {"buffer":0,"byteOffset":156,"byteLength":8},
    {"buffer":0,"byteOffset":164,"byteLength":24}],
 "accessors":[{"bufferView":0,"componentType":5126,"type":"VEC3","count":4,"min":[-0.5,0,0],"max":[0.5,2,0]},
    {"bufferView":1,"componentType":5123,"type":"SCALAR","count":6},
    {"bufferView":2,"componentType":5121,"type":"VEC4","count":4},
    {"bufferView":2,"byteOffset":4,"normalized":true,"componentType":5121,"type":"VEC4","count":4},
    {"bufferView":3,"componentType":5121,"type":"VEC4","count":4},
    {"bufferView":3,"byteOffset":4,"normalized":true,"componentType":5121,"type":"VEC4","count":4},
    {"bufferView":4,"componentType":5121,"type":"VEC4","count":4},
    {"bufferView":4,"byteOffset":4,"normalized":true,"componentType":5121,"type":"VEC4","count":4},
    {"bufferView":5,"componentType":5126,"type":"SCALAR","count":2,"min":[0],"max":[1]},
    {"bufferView":6,"componentType":5126,"type":"VEC3","count":2}]
})";
}

inline std::string exampleJson() {
    return R"({
 "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[1,2]}],
 "nodes":[{"name":"Tip","translation":[0,1,0]},
          {"name":"Leaf","mesh":0,"skin":0,"translation":[51,0,0]},
          {"name":"Root","children":[0]}],
 "meshes":[{"name":"Banner","primitives":[{"attributes":{"POSITION":0,"JOINTS_0":2,"WEIGHTS_0":3},
                                              "indices":1,"material":0}]}],
 "materials":[{"name":"Copper","pbrMetallicRoughness":{"baseColorFactor":[0.85,0.28,0.09,1]}}],
 "skins":[{"skeleton":2,"joints":[2,0],"inverseBindMatrices":4}],
 "animations":[{"name":"Bend \u03a9","samplers":[{"input":5,"output":6,"interpolation":"LINEAR"},
                   {"input":5,"output":7,"interpolation":"CUBICSPLINE"},
                   {"input":5,"output":9,"interpolation":"STEP"}],
               "channels":[{"sampler":0,"target":{"node":0,"path":"rotation"}},
                        {"sampler":1,"target":{"node":2,"path":"translation"}},
                        {"sampler":2,"target":{"node":0,"path":"scale"}}]},
               {"name":"Lift","samplers":[{"input":5,"output":10}],
               "channels":[{"sampler":0,"target":{"node":2,"path":"translation"}}]}],
 "buffers":[{"byteLength":396}],
 "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48},
                {"buffer":0,"byteOffset":48,"byteLength":12},
                {"buffer":0,"byteOffset":60,"byteLength":32,"byteStride":8},
                {"buffer":0,"byteOffset":92,"byteLength":128},
                {"buffer":0,"byteOffset":220,"byteLength":8},
                {"buffer":0,"byteOffset":228,"byteLength":8},
                {"buffer":0,"byteOffset":236,"byteLength":72},
                {"buffer":0,"byteOffset":308,"byteLength":48},
                {"buffer":0,"byteOffset":356,"byteLength":24},
                {"buffer":0,"byteOffset":380,"byteLength":1},
                {"buffer":0,"byteOffset":384,"byteLength":12}],
 "accessors":[{"bufferView":0,"componentType":5126,"type":"VEC3","count":4,"min":[-0.5,0,0],"max":[0.5,2,0]},
              {"bufferView":1,"componentType":5123,"type":"SCALAR","count":6},
              {"bufferView":2,"componentType":5121,"type":"VEC4","count":4},
              {"bufferView":2,"byteOffset":4,"normalized":true,"componentType":5121,"type":"VEC4","count":4},
              {"bufferView":3,"componentType":5126,"type":"MAT4","count":2},
              {"bufferView":4,"componentType":5126,"type":"SCALAR","count":2,"min":[0],"max":[2]},
              {"bufferView":5,"normalized":true,"componentType":5120,"type":"VEC4","count":2},
              {"bufferView":6,"componentType":5126,"type":"VEC3","count":6},
              {"bufferView":7,"componentType":5126,"type":"VEC3","count":4},
              {"bufferView":8,"componentType":5126,"type":"VEC3","count":2},
              {"componentType":5126,"type":"VEC3","count":2,"sparse":{"count":1,
                   "indices":{"bufferView":9,"componentType":5121},"values":{"bufferView":10}}}]
})";
}

// Equivalent world geometry using ordinary float positions, a joint-space
// inverse bind, or a mesh-node dequantization transform. The mesh node on a
// skinned binding has an unrelated translation and must not affect its size.
inline std::string chartActor(bool skinned,bool quantized,bool halfSize=false,bool reverseNormals=false) {
    auto json=exampleJson();
    auto bytes=exampleBytes();
    if (halfSize) json=change(json,R"("name":"Root")",R"("name":"Root","scale":[0.5,0.5,0.5])");
    if (!skinned) {
        json=change(json,R"("nodes":[1,2])",R"("nodes":[2])");
        json=change(json,R"("children":[0])",R"("children":[0,1])");
        json=change(json,R"(,"skin":0,"translation":[51,0,0])","");
        json=change(json,R"(,"JOINTS_0":2,"WEIGHTS_0":3)","");
        json=change(json,R"("skins":[{"skeleton":2,"joints":[2,0],"inverseBindMatrices":4}],)","");
    }
    if (reverseNormals) {
        // Keep the triangle winding intact. Authored smooth normals
        // alone cannot determine which side passes the coverage test.
        json=change(json,R"("POSITION":0)",R"("POSITION":0,"NORMAL":8)");
        constexpr float z=-1.f;
        for (unsigned i=0;i<4;++i) std::memcpy(bytes.data()+316+i*12,&z,sizeof(z));
    }
    if (!quantized) return glb(json,bytes);
    json=change(json,R"("asset":)",R"("extensionsUsed":["KHR_mesh_quantization"],
        "extensionsRequired":["KHR_mesh_quantization"],"asset":)");
    json=change(json,R"("byteLength":48)",R"("byteLength":48,"byteStride":12)");
    json=change(json,R"("componentType":5126,"type":"VEC3","count":4,"min":[-0.5,0,0],"max":[0.5,2,0])",
                     R"("componentType":5122,"type":"VEC3","count":4,"min":[-2048,0,0],"max":[2048,8192,0])");
    for (unsigned i=0;i<4;++i) {
        const int16_t point[]{int16_t(i==1 || i==2 ? 2048 : -2048),int16_t(i>=2 ? 8192 : 0),0,0,0,0};
        std::memcpy(bytes.data()+i*12,point,sizeof(point));
    }
    if (skinned) {
        constexpr float scale=1.f/4096;
        for (unsigned joint=0;joint<2;++joint) for (unsigned axis=0;axis<3;++axis)
            std::memcpy(bytes.data()+92+joint*64+20*axis,&scale,sizeof(scale));
    } else json=change(json,R"("name":"Leaf")",
        R"("name":"Leaf","scale":[0.000244140625,0.000244140625,0.000244140625])");
    return glb(json,bytes);
}

// A pair of independently addressable glTF fixtures. The last joint in
// the wide source applies a quarter turn in addition to the translation,
// which distinguishes dual-quaternion motion from a linear matrix blend.
inline std::pair<std::string,std::string> dualFixture(bool wide) {
    auto bytes=wide ? extendedBytes() : exampleBytes();
    auto json=wide ? extendedJson() : exampleJson();
    json=change(json,R"("asset":)",R"("extensionsUsed":["COSMIC_dual_quaternion"],
         "extensionsRequired":["COSMIC_dual_quaternion"],"asset":)");
    if (wide) {
        json=change(json,R"([0.9,0,0]}])",R"([0.9,0,0],"rotation":[0,0,0.70710678,0.70710678]}])");
        json=change(json,R"("byteLength":188)",R"("byteLength":268)");
        json=change(json,R"("byteOffset":164,"byteLength":24}])",
            R"("byteOffset":164,"byteLength":24},{"buffer":0,"byteOffset":188,"byteLength":64},
               {"buffer":0,"byteOffset":252,"byteLength":16}])");
        json=change(json,R"("bufferView":6,"componentType":5126,"type":"VEC3","count":2}])",
            R"("bufferView":6,"componentType":5126,"type":"VEC3","count":2},
               {"bufferView":7,"componentType":5126,"type":"VEC4","count":4}])");
        json=change(json,R"("POSITION":0)",R"("POSITION":0,"TANGENT":10)");
        for (int i=0;i<4;++i)
            for (float v:{.6f,.8f,0.f,-1.f}) append(bytes,v);
    } else {
        // The inverse bind rounds to identity in the ordinary MAT4
        // accessor. Its binary64 data still participates in DQ skinning.
        json=change(json,R"("byteLength":396)",R"("byteLength":612)");
        json=change(json,R"("byteOffset":384,"byteLength":12}])",
            R"("byteOffset":384,"byteLength":12},{"buffer":0,"byteOffset":396,"byteLength":144},
               {"buffer":0,"byteOffset":540,"byteLength":56},{"buffer":0,"byteOffset":596,"byteLength":16}])");
        json=change(json,R"("name":"Root")",
            R"("name":"Root","extensions":{"COSMIC_dual_quaternion":{"bufferView":12}})");
        json=change(json,R"("inverseBindMatrices":4)",
            R"("inverseBindMatrices":4,"extensions":{"COSMIC_dual_quaternion":{"bufferView":11}})");
        for (int i=0;i<18;++i)
            append(bytes,i==0 ? 1.+1.e-8 : i%9%4==0 ? 1. : 0.);
        for (auto v:{0.,0.,0.,1.,1.+2.e-8,1.,1.}) append(bytes,v);
    }
    json=change(json,R"("attributes":)",R"("extensions":{"COSMIC_dual_quaternion":{"bufferView":)"+
                std::to_string(wide ? 8 : 13)+R"(}},"attributes":)");
    for (auto value:{1.f,.375f,0.f,1.f}) append(bytes,value);
    return {json,bytes};
}

// Four logical points cover an ordered DQ reset, a partial TotalOne
// blend, an additive rotation and an ordinary rigid point. The extra
// identity joint is the animated mesh frame. No morph channels are used.
inline std::pair<std::string,std::string> orderedFixture() {
    using cosmic::content::OrderedSkin;
    using Mode=OrderedSkin::Mode;
    auto [json,bytes]=dualFixture(true);
    json=change(json,R"("extensionsUsed":["COSMIC_dual_quaternion"])",
                R"("extensionsUsed":["COSMIC_dual_quaternion","COSMIC_ordered_skin"])");
    json=change(json,R"("extensionsRequired":["COSMIC_dual_quaternion"])",
                R"("extensionsRequired":["COSMIC_dual_quaternion","COSMIC_ordered_skin"])");
    json=change(json,R"("nodes":[0,1])",R"("nodes":[1])");
    json=change(json,R"("children":[2,3,4,5,6,7,8,9,10])",R"("children":[0,2,3,4,5,6,7,8,9,10])");
    json=change(json,R"("joints":[1,2,3,4,5,6,7,8,9,10])",R"("joints":[1,2,3,4,5,6,7,8,9,10,0])");
    json=change(json,R"("byteLength":268)",R"("byteLength":460)");
    json=change(json,R"("byteOffset":252,"byteLength":16}])",
                R"("byteOffset":252,"byteLength":16},{"buffer":0,"byteOffset":268,"byteLength":192}])");
    json=change(json,R"("extensions":{"COSMIC_dual_quaternion")",
                R"("extensions":{"COSMIC_ordered_skin":{"bufferView":9},"COSMIC_dual_quaternion")");
    for (const auto& entry:std::array{
            OrderedSkin{0,10,10,4,Mode::Normalize},
            OrderedSkin{10,5,10,0,Mode::TotalOne},
            OrderedSkin{15,1,10,0,Mode::Additive},
            OrderedSkin{}})
        append(bytes,entry);
    for (double w:{16.,16.,16.,16.,16.,16.,16.,16.,16.,111.}) append(bytes,2.*w/255.);
    for (double w:{16.,32.,32.,32.,143.}) append(bytes,.5*w/255.);
    append(bytes,.75);
    check(bytes.size()==460,"Invalid ordered skin fixture");
    return {json,bytes};
}

// Extend the ordered mesh with an independent moving reference. The
// nonuniform bind frame and 90 degree link cancel at rest. At one
// second the relative transform translates exactly one unit on X.
inline void addAssociate(std::string& json,std::string& bytes,unsigned view=10) {
    using cosmic::content::AssociateFrame;
    using cosmic::content::OrderedSkin;
    json=change(json,R"("extensionsUsed":[)",R"("extensionsUsed":["COSMIC_associate_skin",)");
    json=change(json,R"("extensionsRequired":[)",R"("extensionsRequired":["COSMIC_associate_skin",)");
    json=change(json,R"("children":[0,2,3,4,5,6,7,8,9,10])",R"("children":[0,2,3,4,5,6,7,8,9,10,11])");
    json=change(json,R"(0.70710678]}])",R"(0.70710678]},
        {"translation":[-0.25,0.25,0],"scale":[2,0.5,1]}])");
    json=change(json,R"("skeleton":1,"joints":[1,2,3,4,5,6,7,8,9,10,0])",
        R"("skeleton":1,"joints":[1,2,3,4,5,6,7,8,9,10,0,11],
           "extensions":{"COSMIC_associate_skin":{"bufferView":)"+std::to_string(view)+"}}");
    const auto offset=bytes.size();
    json=change(json,R"("buffers":[{"byteLength":)"+std::to_string(offset),
                R"("buffers":[{"byteLength":)"+std::to_string(offset+sizeof(AssociateFrame)));
    json.insert(json.rfind(']',json.find(R"("accessors")")),
                R"(,{"buffer":0,"byteOffset":)"+std::to_string(offset)+R"(,"byteLength":200})");
    const OrderedSkin first{0,10,10,9,OrderedSkin::Mode::Additive};
    std::memcpy(bytes.data()+268,&first,sizeof(first));
    AssociateFrame frame{9,11,glm::dmat4x3(1.),glm::dmat4x3(1.)};
    frame.left[0].x=2.;
    frame.left[1].y=.5;
    frame.left[3]={-.25,.25,0.};
    frame.right[0]={0.,-1.,0.};
    frame.right[1]={1.,0.,0.};
    frame.right[3]={0.,double(.9f),0.};
    append(bytes,frame);
}

// The associate and a separate ordinary joint both carry 32 metre
// offsets. The source translations differ from the float fallback by
// less than one float ULP. Both need their full values during playback.
inline void addPreciseOrigins(std::string& json,std::string& bytes) {
    check(bytes.size()==660,"Unexpected associate fixture length");
    constexpr double exact=32.0000014;
    std::memcpy(bytes.data()+460+offsetof(cosmic::content::AssociateFrame,left)+3*sizeof(glm::dvec3),
                &exact,sizeof(exact));
    json=change(json,R"("translation":[-0.25,0.25,0],"scale":[2,0.5,1])",
        R"("translation":[32,0.25,0],"scale":[2,0.5,1],"extensions":{"COSMIC_dual_quaternion":{"bufferView":11}})");
    json=change(json,R"("extensions":{"COSMIC_associate_skin":{"bufferView":10}})",
        R"("inverseBindMatrices":11,"extensions":{"COSMIC_associate_skin":{"bufferView":10},
           "COSMIC_dual_quaternion":{"bufferView":13}})");
    json.insert(json.rfind(']',json.find(R"("accessors")")),
        R"(,{"buffer":0,"byteOffset":660,"byteLength":80},{"buffer":0,"byteOffset":740,"byteLength":768},
            {"buffer":0,"byteOffset":1508,"byteLength":1152})");
    json=change(json,R"("bufferView":7,"componentType":5126,"type":"VEC4","count":4}])",
        R"("bufferView":7,"componentType":5126,"type":"VEC4","count":4},
           {"bufferView":12,"componentType":5126,"type":"MAT4","count":12}])");
    json=change(json,R"("buffers":[{"byteLength":660)",R"("buffers":[{"byteLength":2660)");
    for (double t:{0.,0.,0.,1.,2.,.5,1.,exact,.25,0.}) append(bytes,t);
    for (int i=0;i<12;++i) {
        glm::mat4 m(1.f);
        if (i==2) m[3].x=32.f;
        append(bytes,m);
    }
    for (int i=0;i<12;++i) {
        glm::dmat4x3 m(1.);
        if (i==2) m[3].x=exact;
        append(bytes,m);
    }
}

// The root crosses zero on X. A rigid node must scale its instance
// translations too. A skin ignores the mesh node's extra translation.
inline std::string instancedCharacter(bool rigid,bool mount=false,bool doubleSided=false) {
    auto json=change(exampleJson(),R"("name":"Root")",R"("name":"Root","translation":[3,4,0])");
    if (doubleSided)
        json=change(json,R"("name":"Copper")",R"("name":"Copper","doubleSided":true)");
    if (rigid) {
        json=change(json,R"("nodes":[1,2])",R"("nodes":[2])");
        json=change(json,R"("children":[0])",R"("children":[0,1])");
        json=change(json,R"(,"skin":0,"translation":[51,0,0])","");
        json=change(json,R"(,"JOINTS_0":2,"WEIGHTS_0":3)","");
        json=change(json,R"("skins":[{"skeleton":2,"joints":[2,0],"inverseBindMatrices":4}],)","");
    }
    const auto start=json.find(R"("animations":)");
    json.replace(start,json.find(R"("buffers":)")-start,R"(
        "animations":[{"name":"Reflect","samplers":[{"input":5,"output":9}],
        "channels":[{"sampler":0,"target":{"node":2,"path":"scale"}}]}],
        "extensionsUsed":["EXT_mesh_gpu_instancing"],"extensionsRequired":["EXT_mesh_gpu_instancing"],
        )");
    json=change(json,R"("name":"Leaf")",R"("name":"Leaf","extensions":{
        "EXT_mesh_gpu_instancing":{"attributes":{"TRANSLATION":11,"_IDENTITY":12}}})");
    if (mount) {
        check(rigid,"Expected a rigid controller");
        json=change(json,R"("children":[0,1]}])",R"("children":[0,1,3]},
            {"name":"Assistant","translation":[2,1,3],"camera":0,"extensions":{"KHR_lights_punctual":{"light":0}}}],
            "cameras":[{"type":"perspective","perspective":{"znear":0.1,"yfov":0.71}}],
            "extensions":{"KHR_lights_punctual":{"lights":[{"type":"point","intensity":5}]}})");
        json=change(json,R"("extensionsUsed":["EXT_mesh_gpu_instancing"])",
                    R"("extensionsUsed":["EXT_mesh_gpu_instancing","KHR_lights_punctual"])");
    }
    const auto source=exampleBytes();
    auto bytes=source.substr(0,356);
    for (float v:{1.f,1.f,1.f,-1.f,1.f,1.f}) append(bytes,v);
    bytes+=source.substr(380);
    for (float v:{2.f,0.f,0.f, -8.f,1.f,0.f, 4.f,-4.f,0.f}) append(bytes,v);
    for (auto v:{51u,0xdeadbeefu,65537u}) append(bytes,v);
    json=change(json,R"("byteLength":396)",R"("byteLength":444)");
    json=change(json,R"("byteOffset":384,"byteLength":12}])",R"("byteOffset":384,"byteLength":12},
          {"buffer":0,"byteOffset":396,"byteLength":36},
          {"buffer":0,"byteOffset":432,"byteLength":12}])");
    json=change(json,R"("values":{"bufferView":10}}}])",R"("values":{"bufferView":10}}},
          {"bufferView":11,"componentType":5126,"type":"VEC3","count":3},
          {"bufferView":12,"componentType":5125,"type":"SCALAR","count":3}])");
    check(bytes.size()==444,"Animated instance fixture changed");
    return glb(json,bytes);
}

// Same authored motion on an ordinary rigid branch and a two-joint
// skin. A zero rest pose is distinct from either visible endpoint.
inline std::string zeroScaleGlb(bool rigid=false) {
    auto json=change(exampleJson(),R"("name":"Root")",R"("name":"Root","scale":[0,0,0],"translation":[3,4,0])");
    if (rigid) {
        json=change(json,R"("nodes":[1,2])",R"("nodes":[2])");
        json=change(json,R"("children":[0])",R"("children":[0,1])");
        json=change(json,R"(,"skin":0,"translation":[51,0,0])","");
        json=change(json,R"(,"JOINTS_0":2,"WEIGHTS_0":3)","");
    }
    const auto start=json.find(R"("animations":)");
    json.replace(start,json.find(R"("buffers":)")-start,R"("animations":[
        {"name":"Reflect","samplers":[{"input":5,"output":9,"interpolation":"LINEAR"}],
         "channels":[{"sampler":0,"target":{"node":2,"path":"scale"}}]},
        {"name":"Reveal","samplers":[{"input":5,"output":7,"interpolation":"CUBICSPLINE"}],
         "channels":[{"sampler":0,"target":{"node":2,"path":"scale"}}]},
        {"name":"Jump","samplers":[{"input":5,"output":9,"interpolation":"STEP"}],
         "channels":[{"sampler":0,"target":{"node":2,"path":"scale"}}]}],
        )");
    const auto source=exampleBytes();
    std::string bytes=source.substr(0,236);
    for (unsigned i=0;i<18;++i) append(bytes,i==12 || i==13 ? 1.f : 0.f);
    bytes+=source.substr(308,48);
    for (float v:{1.f,1.f,1.f,-1.f,1.f,1.f}) append(bytes,v);
    bytes+=source.substr(380);
    return glb(json,bytes);
}

// Deliberately put the skin second in the mesh array. The repeated
// rigid scenery uses both a shared material and its own material.
inline std::string stageJson() {
    auto text=change(exampleJson(),"[1,2]","[1,2,3]");
    text=change(text,R"("mesh":0,"skin":0)",R"("mesh":1,"skin":0)");
    text=change(text,R"("children":[0]}])",
        R"("children":[0]},
           {"name":"Frame","children":[4,5,6],"translation":[0,0,-0.75]},
           {"name":"Left","mesh":0,"translation":[-1.6,0,0]},
           {"name":"Right","mesh":0,"translation":[1.6,0,0]},
           {"name":"Middle","mesh":2,"scale":[1.2,0.65,1]}])");
    text=change(text,R"("meshes":[)",R"("meshes":[
        {"name":"Post","primitives":[{"attributes":{"POSITION":0,"NORMAL":8},"indices":1,"material":0}]},)");
    text=change(text,R"("indices":1,"material":0}]}],)",
        R"("indices":1,"material":0}]},
          {"name":"Panel","primitives":[{"attributes":{"POSITION":0},"indices":1,"material":1}]}],)");
    text=change(text,R"([0.85,0.28,0.09,1]}}])",
        R"([0.85,0.28,0.09,1]}},{"name":"Blue","pbrMetallicRoughness":{"baseColorFactor":[0.05,0.35,0.8,1]}}])");
    return text;
}

// The two bodies use distinct skeletons. Clothing has the first actor's
// joints with a different inverse bind and a rigid prop follows its tip.
// The stage and the prop intentionally share a geometric source.
inline std::string castJson() {
    auto text=change(stageJson(),"[1,2,3]","[1,2,3,7,8,9]");
    text=change(text,R"("name":"Tip")",R"("name":"Tip","children":[10])");
    text=change(text,R"("scale":[1.2,0.65,1]}])",
        R"("scale":[1.2,0.65,1]},
           {"name":"Jacket","mesh":1,"skin":2},
           {"name":"Companion","mesh":1,"skin":1},
           {"name":"Other root","translation":[5,0,0],"children":[11]},
           {"name":"Sword","mesh":0,"translation":[0.5,0,0]},
           {"name":"Other hand","translation":[0,1,0]}])");
    text=change(text,R"("inverseBindMatrices":4}])",
        R"("inverseBindMatrices":4},{"skeleton":9,"joints":[9,11],"inverseBindMatrices":4},
           {"skeleton":2,"joints":[2,0]}])");
    text=change(text,R"("node":2,"path":"translation"}}]})",
                    R"("node":9,"path":"translation"}}]})");
    return text;
}

} // namespace character_test
