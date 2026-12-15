#pragma once

#include "ContentFixture.hpp"
#include <Content/Character.hpp>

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

} // namespace character_test
