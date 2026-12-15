#include "SceneFixture.hpp"
#include <Scene/Session.hpp>

#include <array>
#include <iostream>
#include <limits>

namespace {
using namespace scene_test;

constexpr std::string_view manifest = R"({
    "cosmicAssets":1,
    "meshes":[
        {"id":"18446744073709551615","name":"Panel","source":"library/panel","slots":1},
        {"id":"301","name":"Frame","source":"library/frame","slots":2}
    ],
    "materials":[
        {"id":"302","name":"Dark","source":"library/dark"},
        {"id":"301","name":"Light","source":"library/light"}
    ]
})";

std::string change(std::string_view from, std::string_view to) {
    std::string copy(manifest);
    const auto offset = copy.find(from);
    check(offset != copy.npos,"Bad catalog fixture");
    copy.replace(offset,from.size(),to);
    return copy;
}

void provider() {
    auto catalog = AssetCatalog::decode(manifest);
    const auto encoded = catalog.encode();
    check(AssetCatalog::decode(encoded).encode() == encoded,"Catalog round trip lost information");
    check(catalog.entries().size() == 4 && catalog.entries()[0].id == 301 &&
          catalog.find(AssetKind::Mesh,301)->name == "Frame" &&
          catalog.find(AssetKind::Material,301)->name == "Light" &&
          !catalog.find(AssetKind::Script,301),"Typed asset identity");
    std::array meshes{MeshSlot{"library/frame",2},MeshSlot{"library/panel",1}};
    std::array<std::string_view,2> materials{"library/light","library/dark"};
    auto slots = catalog.bind(meshes,materials);
    check(slots.meshes == std::vector<AssetId>{301,UINT64_MAX} && slots.materials == std::vector<AssetId>{301,302},
          "Provider binding depended on manifest order");
    std::swap(meshes[0],meshes[1]);
    std::swap(materials[0],materials[1]);
    slots = catalog.bind(meshes,materials);
    check(slots.meshes == std::vector<AssetId>{UINT64_MAX,301} && slots.materials == std::vector<AssetId>{302,301},
          "Provider order did not remap stable assets");
    reject([&] { (void)catalog.bind({},materials); });
    reject([&] { (void)catalog.bind(meshes,std::array{materials[0],materials[0]}); });
    reject([&] { (void)catalog.bind(std::array{meshes[0],meshes[0]},materials); });
    meshes[1].slots = 1;
    reject([&] { (void)catalog.bind(meshes,materials); });
    meshes[1] = {"library/reimported",2};
    reject([&] { (void)catalog.bind(meshes,materials); });
    auto moved = AssetCatalog::decode(change("library/frame","library/reimported"));
    check(moved.bind(meshes,materials).meshes == slots.meshes,"Changing the source key lost identity");
    catalog.validate(Mesh{301,{301,302}});
    reject([&] { catalog.validate(Mesh{301,{302}}); });
    reject([&] { catalog.validate(Mesh{999,{302}}); });
    reject([&] { catalog.validate(Mesh{301,{301,UINT64_MAX}}); });
}

void providerBounds() {
    using cosmic::Bounds;
    constexpr std::string_view pair = R"({
        "cosmicAssets":2,
        "meshes":[
            {"id":"91","name":"Panel","source":"panel","slots":1,"bounds":[-1,2,3,4,5,6]},
            {"id":"32","name":"Window","source":"window","slots":1,"bounds":[-1,-1,0,1,1,0]}],
        "materials":[{"id":"32","name":"Film","source":"film"}]
    })";
    const auto catalog = AssetCatalog::decode(pair);
    const auto encoded = catalog.encode();
    check(AssetCatalog::decode(encoded).encode()==encoded && !catalog.bounds(0) && !catalog.bounds(1) &&
          catalog.bounds(32)->lower==glm::vec3(-1,-1,0) && catalog.bounds(91)->upper==glm::vec3(4,5,6) &&
          !AssetCatalog::decode(manifest).bounds(301),"Wrong catalog bounds after sorting or round trip");
    std::array meshes{MeshSlot{"panel",1,Bounds{{-1,2,3},{4,5,6}}},
                      MeshSlot{"window",1,Bounds{{-1,-1,0},{1,1,0}}}};
    std::array<std::string_view,1> materials{"film"};
    check(catalog.bind(meshes,materials).meshes==std::vector<AssetId>{91,32},"Bounded mesh provider order");
    meshes[1].bounds->lower.x = -.999999f;
    (void)catalog.bind(meshes,materials);
    meshes[1].bounds->lower.x = -1.000001f;
    reject([&] { (void)catalog.bind(meshes,materials); });
    meshes[1].bounds->lower.x = 0;
    reject([&] { (void)catalog.bind(meshes,materials); });
    meshes[1].bounds->lower.x = std::numeric_limits<float>::quiet_NaN();
    reject([&] { (void)catalog.bind(meshes,materials); });
    meshes[1].bounds.reset();
    reject([&] { (void)catalog.bind(meshes,materials); });
    auto bad = [&](std::string_view from, std::string_view to) {
        std::string copy(pair);
        copy.replace(copy.find(from),from.size(),to);
        reject([&] { (void)AssetCatalog::decode(copy); });
    };
    bad(R"("cosmicAssets":2)",R"("cosmicAssets":1)");
    bad(R"("cosmicAssets":2)",R"("cosmicAssets":3)");
    bad(",-1,0,1,1,0",",-1,0,1,1");
    bad(",-1,0,1,1,0",",-1,0,1,1,0,0");
    bad("[-1,2,3,4,5,6]","null");
    bad("[-1,2,3,4,5,6]","[7,2,3,4,5,6]");
    bad("[-1,2,3,4,5,6]","[1e-80,2,3,4,5,6]");
    bad("[-1,2,3,4,5,6]","[-1,2,3,4,5,1e99]");
    bad(R"("bounds":)",R"("bounds":[],"bounds":)");
    bad(R"("source":"film")",R"("source":"film","bounds":[1,2,3,4,5,6])");
    const auto box = *catalog.bounds(91);
    const auto records = catalog.entries();
    const auto copyWith = [&](std::vector<MeshBounds> bounds) {
        return AssetCatalog::fromEntries({records.begin(),records.end()},std::move(bounds));
    };
    reject([&] { (void)copyWith({{91,box}}); });
    reject([&] { (void)copyWith({{91,box},{91,box}}); });
    reject([&] { (void)copyWith({{91,box},{33,box}}); });
    check(copyWith({{91,box},{32,*catalog.bounds(32)}}).encode()==encoded,"Programmatic bounds drifted");
}

void invalid() {
    auto bad = [](std::string_view from, std::string_view to) {
        reject([&] { (void)AssetCatalog::decode(change(from,to)); });
    };
    bad("cosmicAssets","futureAssets");
    bad(R"("cosmicAssets":1)",R"("cosmicAssets":2)");
    bad(R"("meshes":)",R"("meshes":[],"meshes":)");
    bad("18446744073709551615","301");
    bad("18446744073709551615","18446744073709551616");
    bad(R"("302")",R"("0302")");
    bad(R"("302")",R"("0")");
    bad("library/frame","library/panel");
    bad("library/frame","bad key");
    bad("library/frame","");
    bad("Light",R"(A\u0000B)");
    bad(R"("slots":1)",R"("slots":65537)");
    bad(R"("slots":1)",R"("slots":0)");
    bad(R"("slots":1)",R"("slots":1,"slots":2)");
    bad(R"("name":"Dark")",R"("name":"Dark","slots":0)");
    for (size_t i = 0; i < manifest.size()-2; i += 13)
        reject([&] { (void)AssetCatalog::decode(manifest.substr(0,i)); });
}

void edits() {
    Session session(example());
    session.setCatalog(session.revision(),AssetCatalog::decode(manifest));
    const auto initial = session.revision();
    const auto first = session.world().find(4);
    reject([&] { session.setComponents(initial,first,Mesh{UINT64_MAX,{310}},{},{}); });
    reject([&] { session.create(initial,{{},"Wrong layout",Mesh{301,{302}}}); });
    reject([&] {
        session.createBatch(initial,{
            {{{},"Panel",Mesh{UINT64_MAX,{301}}},{}},
            {{{},"Wrong material",Mesh{301,{301,310}}},0}
        });
    });
    reject([&] { session.setCatalog(initial,AssetCatalog::decode(change("302","900"))); });
    check(!session.canUndo() && session.revision() == initial && session.document().lastId == 17,
          "Failed catalog or component edit changed state");
    session.erase(initial,first);
    const auto erased = session.revision();
    const auto previous = session.catalog();
    const auto history = session.historyBytes();
    // Only the deleted object still refers to material 301.
    auto withoutLight = [] { return AssetCatalog::decode(change(
        R"("301","name":"Light")",R"("901","name":"Light")")); };
    reject([&] { session.setCatalog(erased,withoutLight()); });
    check(session.revision() == erased && session.catalog() == previous && history == session.historyBytes(),
          "Catalog reload lost an undo dependency");
    session.undo(erased);
    const auto object = session.world().find(4);
    session.setComponents(session.revision(),object,Mesh{301,{301,302}},{},{});
    session.undo(session.revision());
    reject([&] { session.setCatalog(session.revision(),AssetCatalog::decode(change("301","900"))); });
    check(session.canRedo(),"Reload discarded a redo dependency");
    auto renamed = AssetCatalog::decode(change("library/frame","project/frame"));
    session.setCatalog(session.revision(),std::move(renamed));
    check(session.catalog()->find(AssetKind::Mesh,301)->source == "project/frame" &&
          session.world().contains(object),"Reload lost a stable object");
    reject([&] { session.setCatalog(initial,AssetCatalog::decode(manifest)); });
    session.redo(session.revision());
    session.setScripts(session.revision(),object,std::array<AssetId,1>{501});
    const auto saved = session.document().encode();
    session.enterPlay(session.revision());
    reject([&] { session.setCatalog(session.revision(),AssetCatalog::decode(manifest)); });
    const auto generation = session.revision();
    session.simulate(std::array{TransformEdit{session.world().find(4),pose(3),session.world().find(5)}});
    const auto snapshot = session.snapshot();
    auto graph = snapshot.compile();
    const auto& moved = snapshot.objects.at(0);
    check(graph->world(graph->find(4)) == pose(6) && moved.transform.parent == 5 &&
          moved.scripts.empty() && moved.mesh == Mesh{301,{301,302}} &&
          session.revision() == generation,"Snapshot lost a simulated parent, retained scripts or changed the project");
    session.leavePlay(session.revision());
    check(session.document().encode() == saved && session.snapshot().objects[0].scripts.empty(),
          "Snapshot dirtied the authored scene or captured scripts");
}

void users() {
    auto doc = example();
    doc.objects[0].mesh = Mesh{301,{301,301}};
    doc.objects[3].mesh = Mesh{301,{302,301}};
    doc.objects[4].scripts = {301};
    std::array<ObjectId,1> result;
    auto first = assetUsers(doc,AssetKind::Material,301,0,result);
    check(first.count == 1 && first.next == 3 && result[0] == 4,"Duplicate material user or invalid cursor");
    auto last = assetUsers(doc,AssetKind::Material,301,first.next,result);
    check(last.count == 1 && !last.next && result[0] == 5,"Reference page lost an object");
    check(assetUsers(doc,AssetKind::Script,301,0,result).count == 1 && result[0] == 3,"Wrong reference kind");
    check(!assetUsers(doc,AssetKind::Mesh,302,0,result).count,"Reported unused asset");
    reject([&] { (void)assetUsers(doc,AssetKind(0),301,0,result); });
    reject([&] { (void)assetUsers(doc,AssetKind::Script,0,0,result); });
    reject([&] { (void)assetUsers(doc,AssetKind::Mesh,301,6,result); });
    reject([&] { (void)assetUsers(doc,AssetKind::Mesh,301,0,{}); });
}
} // namespace

#if defined(_WIN32) && defined(_MSC_VER)
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        provider();
        providerBounds();
        invalid();
        edits();
        users();
        if (argc != 2) throw std::invalid_argument("Supply the sample catalog");
        const auto catalog = AssetCatalog::load(argv[1]);
        check(catalog.entries().size() == 16 && catalog.find(AssetKind::Material,306)->name == "Porcelain",
              "Sample catalog entries");
        std::cout << "Typed assets, provider binding, history-safe reload and reference queries passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
