#include "ContentFixture.hpp"

namespace {
using namespace content_test;

void verify(Fixture& f,const cc::LibraryPtr& imported) {
    const auto& mesh=*imported->mesh(1);
    check(imported->warnings().empty() && imported->files().size()==3 &&
          mesh.bounds.lower==glm::vec3(-1,-1,0) && mesh.bounds.upper==glm::vec3(1,1,0) &&
          mesh.data->vertices.size()==6 && mesh.data->indices.size()==6,
          "Compressed geometry did not preserve the expected bounds or triangles");
    imported->saveNew(f.pack);
    check(cc::Library::open(f.pack)->digest()==imported->digest() &&
          cc::Library::open(f.recipe)->digest()==imported->digest(),
          "Compressed import did not survive cooking and cold reopen");
}

void dracoFixture() {
    // Draco 2.2 sequential connectivity, two raw triangles, a single
    // unquantized float3 position attribute, unique ID 42. A Draco ID
    // greater than the accessor count is deliberately valid.
    const std::array<uint8_t,28> header{
        'D','R','A','C','O',2,2,1,0,0,0,
        2,4,1,0,1,2,2,3,0,
        1,1,0,9,3,0,42,0};
    auto data=image(header);
    for (float value:{-1.f,-1.f,0.f,1.f,-1.f,0.f,1.f,1.f,0.f,-1.f,1.f,0.f}) append(data,value);
    std::string doc=R"({
        "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
        "extensionsUsed":["KHR_draco_mesh_compression"],"extensionsRequired":["KHR_draco_mesh_compression"],
        "meshes":[{"name":"Card","primitives":[{"attributes":{"POSITION":0},"indices":1,
         "extensions":{"KHR_draco_mesh_compression":{"bufferView":0,"attributes":{"POSITION":42}}}}]}],
        "buffers":[{"uri":"Card.drc","byteLength":76}],"bufferViews":[{"buffer":0,"byteLength":76}],
        "accessors":[{"componentType":5126,"count":4,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]},
                     {"componentType":5123,"count":6,"type":"SCALAR"}]})";
    Fixture f;
    write(f.root/"Card.drc",data);
    write(f.original,doc);
    const auto first=f.create();
    verify(f,first);
    for (auto changed:{change(doc,R"("POSITION":42)",R"("POSITION":0)"),
                      change(doc,R"("POSITION":42)",R"("NORMAL":42)"),
                      change(doc,R"("count":4)",R"("count":3)"),
                      change(doc,R"("count":6)",R"("count":3)")}) {
        write(f.source/"Panel.gltf",changed);
        reject([&]{ cc::Library::open(f.recipe,first); });
    }
    write(f.source/"Panel.gltf",doc);
    for (size_t byte:{0,5,11,12,16,23,24}) {
        auto wrong=data;
        wrong[byte]='\xff';
        write(f.source/"Card.drc",wrong);
        reject([&]{ cc::Library::open(f.recipe,first); });
    }
}

void mixedDocument() {
    auto doc=change(model(),R"("asset":)",R"(
       "extensionsUsed":["KHR_draco_mesh_compression"],"extensionsRequired":["KHR_draco_mesh_compression"],
       "asset":)");
    doc=change(doc,R"("nodes":[0])",R"("nodes":[0,2])");
    doc=change(doc,R"("scale":[1,1,1]})",R"("scale":[1,1,1]},{"mesh":1})");
    doc=change(doc,R"("meshes":[)",R"("meshes":[{"name":"Compressed",
       "primitives":[{"attributes":{"POSITION":0},"indices":2,"extensions":{"KHR_draco_mesh_compression":{
          "bufferView":2,"attributes":{"POSITION":77}}}}]},)");
    doc=change(doc,R"("byteLength":76}])",R"("byteLength":76},{"uri":"Absent.drc","byteLength":80}])");
    doc=change(doc,R"("byteLength":12}])",R"("byteLength":12},{"buffer":1,"byteLength":80}])");
    Fixture f;
    write(f.original,doc);
    f.options.selection.meshes={"Panel"};
    const auto selected=f.create();
    check(selected->files().size()==4 && selected->meshes().size()==1 &&
          !fs::exists(f.source/"Absent.drc") &&
          cc::Library::open(f.recipe)->digest()==selected->digest(),
          "A dormant compressed payload blocked a named selection or was copied");
    f.options.selection.meshes={"Compressed"};
    reject([&]{ cc::createProject(f.original,f.root/"Rejected",f.options); });
}

void meshoptFixture(bool khr,bool triangles) {
    // Known-answer streams from meshoptimizer 1.3. Square corners in
    // counterclockwise order, [-1,1] in XY and Z=0. Exponential filter
    // with separate exponents and 16 bits, level 2, versions 0 and 1.
    // The index sequence and triangle stream both encode 0,1,2,2,3,0.
    // Keep the installed consumer independent of private encoder headers.
    constexpr std::array<uint8_t,64> ext{
        160,0,1,51,0,0,0,255,255,1,33,0,0,0,0,0,1,12,0,0,0,255,
        1,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,192,255,242,0,192,255,242,0,0,0,241};
    constexpr std::array<uint8_t,11> sequence{
        209,0,4,4,0,4,10,0,0,0,0};
    constexpr std::array<uint8_t,44> core{
        161,190,190,170,0,255,0,255,0,2,0,1,0,0,255,0,0,0,2,0,0,0,
        0,0,0,0,0,0,0,0,192,255,242,0,192,255,242,0,0,0,241,0,0,0};
    constexpr std::array<uint8_t,19> indexBuffer{
        225,240,0,0,118,135,86,103,120,169,134,101,137,104,152,1,105,0,0};
    const auto vertices=khr ? image(core) : image(ext);
    const auto faces=triangles ? image(indexBuffer) : image(sequence);
    const auto n=vertices.size(),m=faces.size();
    const auto data=vertices+faces;
    std::string doc=R"({
        "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
        "extensionsUsed":["CODEC"],"extensionsRequired":["CODEC"],
        "meshes":[{"name":"Card","primitives":[{"attributes":{"POSITION":0},"indices":1}]}],
        "buffers":[{"uri":"Compressed.bin","byteLength":TOTAL},{"byteLength":60}],
        "bufferViews":[
         {"buffer":1,"byteLength":48,"byteStride":12,"extensions":{"CODEC":{
          "buffer":0,"byteLength":FIRST,"byteStride":12,"count":4,"mode":"ATTRIBUTES","filter":"EXPONENTIAL"}}},
         {"buffer":1,"byteOffset":48,"byteLength":12,"extensions":{"CODEC":{
          "buffer":0,"byteOffset":FIRST,"byteLength":SECOND,"byteStride":2,"count":6,"mode":"MODE"}}}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]},
                     {"bufferView":1,"componentType":5123,"count":6,"type":"SCALAR"}]})";
    while (doc.contains("CODEC"))
        doc=change(doc,"CODEC",khr ? "KHR_meshopt_compression" : "EXT_meshopt_compression");
    while (doc.contains("FIRST")) doc=change(doc,"FIRST",std::to_string(n));
    doc=change(doc,"TOTAL",std::to_string(n+m));
    doc=change(doc,"SECOND",std::to_string(m));
    doc=change(doc,"MODE",triangles ? "TRIANGLES" : "INDICES");
    Fixture f;
    write(f.original,doc);
    write(f.root/"Compressed.bin",data);
    const auto first=f.create();
    verify(f,first);
    for (auto changed:{change(doc,"EXPONENTIAL","UNKNOWN"),change(doc,"EXPONENTIAL","QUATERNION"),
                      change(doc,R"("count":4)",R"("count":2147483647)")}) {
        write(f.source/"Panel.gltf",changed);
        reject([&]{ cc::Library::open(f.recipe,first); });
    }
    write(f.source/"Panel.gltf",doc);
    for (auto offset:{size_t(0),n}) {
        auto wrong=data;
        wrong[offset]='\0';
        write(f.source/"Compressed.bin",wrong);
        reject([&]{ cc::Library::open(f.recipe,first); });
    }
}
} // namespace

void compressedMeshes() {
    dracoFixture();
    mixedDocument();
    for (bool khr:{false,true}) for (bool triangles:{false,true}) meshoptFixture(khr,triangles);
}
