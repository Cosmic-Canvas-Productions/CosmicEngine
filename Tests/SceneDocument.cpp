#include "SceneFixture.hpp"
#include <Core/WorkBatch.hpp>
#include <Scene/SceneFile.hpp>
#include <Scene/CameraSelection.hpp>
#include <Scene/Session.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <random>

namespace {
using namespace scene_test;
namespace fs = std::filesystem;

void sharedLists() {
    static_assert(std::ranges::contiguous_range<AssetIds>);
    static_assert(std::is_same_v<std::ranges::range_reference_t<AssetIds>,const AssetId&>);
    static_assert(std::is_nothrow_copy_constructible_v<AssetIds>);
    static_assert(std::is_nothrow_move_assignable_v<AssetIds>);
    AssetIds part;
    part.reserve(96);
    for (AssetId i=1;i<=64;++i) part.push_back(i);
    const auto* contents=part.data();
    auto copy=part;
    check(part==copy && contents==copy.data() && copy.capacity()==96,"Failed to share a copied list");
    copy.push_back(copy.front());
    check(copy.data()!=contents && part.size()==64 && part.back()==64 && part.data()==contents &&
          copy.size()==65 && copy.back()==1,"An append changed an existing list");
    copy.assign(copy.begin()+1,copy.end()-1);
    check(copy.size()==63 && copy.front()==2 && copy.back()==64,"Self assignment lost IDs");
    AssetIds saved=std::move(copy);
    check(copy.size()==0 && copy.capacity()==0 && !copy.data() && saved.size()==63,"Stale moved-from size");
    copy.push_back(4);
    part.swap(copy);
    check(saved.size()==63 && copy.data()==contents && part.front()==4,"Invalid list swap");
    auto previous=copy;
    copy.reserve(300);
    check(copy==previous && copy.capacity()>=300 && copy.data()!=contents,"Failed to grow a shared list");
    copy.clear();
    check(copy.empty() && previous.size()==64 && previous.data()==contents,"Reset changed another list");
    reject<std::length_error>([&]{previous.reserve(size_t(UINT32_MAX)+1);});
    check(previous.size()==64 && previous.data()==contents,"Oversized growth changed a list");
    auto original=example();
    original.objects.front().scripts={3,4,7};
    original.objects.front().mesh=Mesh{8,{12,14}};
    const auto encoded=original.encode();
    auto changed=original;
    changed.objects.front().scripts.push_back(10);
    changed.objects.front().mesh->materials={43};
    check(original.encode()==encoded && changed.encode()!=encoded,"Scene copies shared a write");
}

void roundTrip() {
    auto doc = example();
    doc.lastId = UINT64_MAX;
    doc.objects[0].transform.id = UINT64_MAX;
    doc.objects[0].name = "Καθρέφτης \"left\" \n 島";
    doc.objects[0].transform.local = glm::rotate(pose(.5f,1,-2),.53f,glm::vec3(0,0,1));
    doc.objects[3].transform.local = glm::scale(pose(.01f),glm::vec3(1,-2,3));
    const auto json = doc.encode();
    check(json.contains("\"18446744073709551615\""),"Lost large persistent ID");
    auto restored = Document::decode(json);
    check(restored.encode() == json && restored.objects.front().name == doc.objects.front().name,
          "Scene round trip changed content");
    auto a = doc.compile(), b = restored.compile();
    for (const auto& item : doc.objects) {
        const auto id = item.transform.id;
        check(a->world(a->find(id)) == b->world(b->find(id)) && !b->contains(a->find(id)),
              "Serialized a runtime handle or changed a pose");
    }
    check(Document::decode(Document{}.encode()).objects.empty(),"Empty document did not survive");

    auto& shot=doc.objects.front().camera.emplace();
    shot.projection={0,1800,26,1.5f};
    shot.output=CameraOutput::Overlay;
    shot.priority=UINT32_MAX;
    shot.viewport={.1f,.2f,.34f,.5f};
    const auto advanced=doc.encode();
    check(advanced.contains(R"("cosmicScene": 6)") &&
          Document::decode(advanced).objects.front().camera==shot,"Lost a camera projection or output");
    auto legacy=advanced;
    legacy.replace(legacy.find(R"("cosmicScene": 6)"),16,R"("cosmicScene": 5)");
    reject([&] { (void)Document::decode(legacy); });
    shot.viewport.w=.81f;
    reject([&] { (void)doc.encode(); });
    shot.viewport.w=.8f;
    shot.projection.orthographicHeight=0;
    reject([&] { (void)doc.encode(); });
    shot.projection.nearClip=1900;
    reject([&] { (void)doc.encode(); });
}

void cameraOutputs() {
    Document source{};
    auto shot=[&](ObjectId id,CameraOutput output,uint32_t priority=0) {
        auto& object=source.objects.emplace_back();
        object.name="View "+std::to_string(id);
        object.transform={id,0,pose(0)};
        source.lastId=std::max(source.lastId,id);
        auto& camera=object.camera.emplace();
        camera.output=output;
        camera.priority=priority;
    };
    shot(97,CameraOutput::Automatic);
    shot(1,CameraOutput::Automatic);
    shot(22,CameraOutput::Disabled);
    CameraSelection routing;
    routing.select(source);
    check(routing.requirePrimary()==97,"Legacy camera order changed");
    const std::array members{0u,Session::ordinarySlot,Session::ordinarySlot};
    routing.select(source,members);
    check(routing.requirePrimary()==1,"A pooled fallback camera stole the display");
    shot(98,CameraOutput::Primary,3);
    shot(14,CameraOutput::Primary,3);
    shot(8,CameraOutput::Overlay,20);
    shot(16,CameraOutput::Overlay,2);
    shot(3,CameraOutput::Overlay,20);
    const std::vector<ObjectId> stack{16,3,8};
    for (int pass=0;pass<2;++pass) {
        Session loaded(Document::decode(source.encode()));
        routing.select(loaded);
        check(routing.requirePrimary()==14 && routing.overlays==stack,
              "Primary tie break or overlay order depended on document ordering");
        std::ranges::reverse(source.objects);
    }
    source.objects[3].camera->priority=4;
    routing.select(source);
    check(routing.requirePrimary()==98,"Selected a lower priority primary camera");
    std::array<uint8_t,8> hidden{};
    hidden[3]=Session::hiddenAncestor;
    hidden[6]=Session::hiddenSelf;
    routing.select(source,{},hidden);
    check(routing.requirePrimary()==14 && routing.overlays==std::vector<ObjectId>{3,8},
          "Hidden primary or overlay contributed to the game");
    hidden.fill(Session::hiddenSelf);
    routing.select(source,{},hidden);
    reject([&] { (void)routing.requirePrimary(); });
    reject([&] { routing.select(source,members); });
}

void floatPrecision() {
    // All authored scalars are binary32. A full-size scene has an average
    // of 256 bytes per object before reaching the 64 MiB input limit.
    Document full{9'007'199'254'740'994};
    auto matrix = glm::rotate(pose(.287f,-.034f,.193f),.37f,glm::normalize(glm::vec3(1,2,3)));
    full.objects.push_back({{full.lastId-1,0,matrix},"Gear"});
    full.objects.push_back({{full.lastId,full.lastId-1,matrix},"Gear"});
    auto encoded = full.encode();
    std::erase_if(encoded,[](char c) { return c == ' ' || c == '\n' || c == '\t' || c == '\r'; });
    check(encoded.size() <= 2*256,"Expanded transform precision exhausts the scene budget");
    const auto decoded = Document::decode(encoded);
    check(decoded.objects[1].transform.local == matrix && decoded.objects[1].transform.id == full.lastId,
          "Compact transform or high ID changed");

    Document doc{};
    auto add = [&](float x, float y, float z) {
        glm::mat4 m(1);
        m[3] = {x,y,z,1};
        doc.objects.push_back({{++doc.lastId,0,m},"Numbers"});
    };
    constexpr auto largest = std::numeric_limits<float>::max();
    constexpr auto smallest = std::numeric_limits<float>::denorm_min();
    add(largest,-largest,-0.0f);
    add(smallest,-smallest,std::numeric_limits<float>::min());
    add(.1f,1.04f,-.1234567f);
    std::mt19937 bits(2374);
    auto next = [&] {
        float value{};
        do { value = std::bit_cast<float>(uint32_t(bits())); } while (!std::isfinite(value));
        return value;
    };
    for (int i = 0; i < 4096; ++i) {
        const float x = next(), y = next(), z = next();
        add(x,y,z);
    }
    const auto copy = Document::decode(doc.encode());
    for (size_t index = 0; index < doc.objects.size(); ++index) {
        const auto& original = doc.objects[index].transform.local[3];
        const auto& restored = copy.objects[index].transform.local[3];
        for (int n = 0; n < 3; ++n)
            check(std::bit_cast<uint32_t>(original[n]) == std::bit_cast<uint32_t>(restored[n]),
                  "Scene decimal changed a float bit pattern");
    }
}

void largeArrays() {
    Document source{132};
    // Force compact batches with material pressure, a complete 128-object
    // batch and a partial final batch. Include JSON delimiters in a name.
    source.objects.push_back({{1,0},"First Ω",Mesh{202,std::vector<AssetId>(65'536,UINT64_MAX)}});
    for (uint64_t id = 2; id <= source.lastId; ++id)
        source.objects.push_back({{id,1,pose(.287f,-.2f,.17f)},"Name\n\"}], [島",Mesh{201,{302}}});
    source.objects.back().scripts = {1,UINT64_MAX};
    for (size_t i=0;i<source.objects.size();++i) source.objects[i].nodeFlags=uint8_t(i%16);
    const auto json = source.encode();
    check(size_t(std::ranges::count(json,'\n')) == source.objects.size(),"Large scene lost record boundaries");
    const auto restored = Document::decode(json);
    check(restored.encode() == json && restored.objects.size() == source.objects.size(),
          "Batch boundaries changed shape");
    for (size_t i = 0; i < source.objects.size(); ++i) {
        const auto& a = source.objects[i];
        const auto& b = restored.objects[i];
        check(a.transform.id == b.transform.id && a.transform.parent == b.transform.parent &&
              a.transform.local == b.transform.local && a.name == b.name && a.mesh == b.mesh &&
              a.scripts == b.scripts && a.nodeFlags==b.nodeFlags,
              "Large array or escaped name changed at a batch boundary");
    }
    source.objects.front().mesh = Mesh{202,std::vector<AssetId>(65'537,UINT64_MAX)};
    reject([&] { (void)source.encode(); });
}

void authoredNodeState() {
    auto source=example();
    const auto legacy=source.encode();
    check(!legacy.contains("visible") && !legacy.contains("selectable") && !legacy.contains("hoverable"),
          "Default authored flags changed a legacy file");
    source.objects.front().mount=ActorMount({9,2,pose(0)});
    const auto mounted=source.encode();
    check(mounted.contains(R"("cosmicScene": 10)"),"Unexpected default scene version");
    auto& local=source.objects.back().nodeFlags;
    local=Object::hidden|Object::unselectable|Object::unhoverable;
    const auto bytes=source.encode();
    check(bytes.contains(R"("cosmicScene": 11)") && bytes.contains(R"("visible": false)") &&
          bytes.contains(R"("selectable": false)") && bytes.contains(R"("hoverable": false)") &&
          Document::decode(bytes).encode()==bytes,"Named authored node flags did not round-trip");
    auto replace=[&](std::string_view from,std::string_view to) {
        auto edited=bytes;
        edited.replace(edited.find(from),from.size(),to);
        return Document::decode(edited);
    };
    reject([&]{replace(R"("cosmicScene": 11)",R"("cosmicScene": 10)");});
    reject([&]{replace(R"("visible": false)",R"("visible": 0)");});
    reject([&]{replace(R"("selectable": false)",R"("selectable": "false")");});
    reject([&]{replace(R"("hoverable": false)",R"("hoverable": null)");});
    reject([&]{replace(R"("visible": false)",R"("visible": false,"visible": false)");});
    const auto explicitDefault=replace(R"("visible": false)",R"("visible": true)");
    check(explicitDefault.objects.back().nodeFlags==(Object::unselectable|Object::unhoverable) &&
          !explicitDefault.encode().contains("visible"),"An explicit true was encoded as hidden");
    local=Object::independentVisibility;
    const auto independent=source.encode();
    check(independent.contains(R"("inheritVisibility": false)") &&
          Document::decode(independent).objects.back().nodeFlags==Object::independentVisibility,
          "Lost the authored parent visibility rule");
    reject([&]{replace(R"("visible": false)",R"("inheritVisibility": 1)");});
    reject([&]{replace(R"("visible": false)",R"("inheritVisibility": true,"inheritVisibility": false)");});
    // Reject each unused bit, including a mixture with a defined bit.
    for (auto mask:{16,32,64,128,255}) {
        local=uint8_t(mask);
        reject([&]{(void)source.encode();});
    }
    local=0;
    check(source.encode()==mounted,"Removing authored flags changed unrelated components");
}

void malformed() {
    for (const auto* json : {
        "", "{}", "[]", "false", "{",
        R"({"cosmicScene":12,"lastId":"0","objects":[]})",
        R"({"cosmicScene":1,"lastId":"0","objects":[],"extra":42})",
        R"({"cosmicScene":1,"cosmicScene":1,"lastId":"0","objects":[]})",
        R"({"cosmicScene":1,"lastId":"0","objects":null})",
        R"({"cosmicScene":1,"lastId":123,"objects":[]})",
        R"({"cosmicScene":1,"lastId":"0001","objects":[]})",
        R"({"cosmicScene":1,"lastId":"18446744073709551616","objects":[]})",
        R"({"cosmicScene":1,"lastId":"0","objects":[{"id":"1","name":"wrong"}]})"
    }) reject([&] { (void)Document::decode(json); });
    const auto json = example().encode();
    auto bad = [&](std::string_view from, std::string_view to) {
        auto edited = json;
        const auto offset = edited.find(from);
        check(offset != edited.npos,"Incorrect negative fixture");
        edited.replace(offset,from.size(),to);
        reject([&] { (void)Document::decode(edited); });
    };
    bad(R"("First")",R"("A\u0000B")");
    bad(R"("First")",R"("First","name":"duplicate")");
    bad(R"("First")",R"("First","unknown":true)");
    bad(R"("parent": "1")",R"("parent": "4")");
    bad(R"("parent": "1")",R"("parent": "99")");
    bad(R"("id": "4")",R"("id": "5")");
    bad(R"("lastId": "17")",R"("lastId": "1")");
    bad(R"("301")",R"("0")");
    bad(R"("range": 12.0)",R"("range": 1e100)");
    bad(R"("range": 12.0)",R"("range": 0.001)");
    bad(R"("intensity": [)",R"("intensity": [-1,)");
    for (size_t n = 0; n < json.size(); n += 7)
        reject([&] { (void)Document::decode(std::string_view(json).substr(0,n)); });
    for (const auto* number : {"3.4028236e38","-3.4028236e38","1e-49"}) {
        const auto outOfRange = std::string(R"({"cosmicScene":1,"lastId":"1","objects":[{"id":"1","parent":"0","name":"A","local":[1,0,0,0,0,1,0,0,0,0,1,0,)") +
                                number + ",0,0,1]}]}";
        reject([&] { (void)Document::decode(outOfRange); });
    }
    auto source = example();
    for (auto name : {"\xC0\x80","\xE0\x85\x80","\xFF","\x80","\xED\xA0\x80","\xF4\x90\x80\x80",
                      "\xF0\x82\x80\x80","\xF0\x9F","\xC3\x20"}) {
        source.objects.front().name = name;
        reject([&] { (void)source.compile(); });
    }
    source.objects.front().name = "\xF4\x8F\xBF\xBF";
    check(Document::decode(source.encode()).objects.front().name == source.objects.front().name,
          "Highest valid UTF-8 code point failed");
    source.objects[1].camera = Camera{std::numeric_limits<float>::quiet_NaN()};
    reject([&] { (void)source.encode(); });
    source = example();
    source.objects.front().mesh = Mesh{202,{}};
    reject([&] { (void)source.encode(); });
}

void files() {
    const auto path = fs::current_path()/("scene-"+std::to_string(std::random_device{}())+".json");
    check(!fs::exists(path),"Scene fixture path already exists");
    auto first = example(), second = example();
    first.objects.front().name = "Παίκτης\n\"A\"";
    second.objects.front().name = "Another author\\B 島";
    cosmic::WorkBatch workers(2);
    std::atomic_uint successes{}, conflicts{};
    workers.run(2,[&](size_t i) {
        try {
            (i ? second : first).saveNew(path);
            ++successes;
        } catch (const fs::filesystem_error& e) {
            if (e.code() != std::errc::file_exists) throw;
            ++conflicts;
        }
    });
    check(successes == 1 && conflicts == 1,"Concurrent saves replaced another document");
    const auto loaded = Document::load(path).encode();
    check(loaded == first.encode() || loaded == second.encode(),"Incomplete scene published");
    auto session = Session::load(path);
    check(session.document().encode() == loaded && session.world().size() == first.objects.size(),"Session load changed data");
    reject<fs::filesystem_error>([&] { Document{}.saveNew(path); });
    reject<fs::filesystem_error>([&] { session.saveNew(session.revision(),path); });
    check(Document::load(path).encode() == loaded,"Existing scene changed");
    check(fs::remove(path),"Could not clean test scene");
    const auto stamp=session.revision();
    reject([&] { session.saveNew({stamp.generation,stamp.edit+1},path); });
    session.enterPlay(stamp);
    reject([&] { session.saveNew(session.revision(),path); });
    check(!fs::exists(path),"Rejected session published a file");
    SceneCopy pages(session);
    while (!pages.append(session)) {}
    session.leavePlay(session.revision());
    session.saveNew(session.revision(),path);
    {
        std::ifstream input(path,std::ios::binary);
        std::string bytes{std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
        check(bytes==loaded && pages.encode()==bytes,"Validated session and document writers differ");
    }
    check(fs::remove(path),"Could not clean saved session");
    reject<std::runtime_error>([&] { (void)Document::load(path); });
    auto cyclic = first.encode();
    const auto start = cyclic.find(R"("parent": "1")");
    check(start != cyclic.npos,"Bad hierarchy fixture");
    cyclic.replace(start,13,R"("parent": "4")");
    {
        std::ofstream output(path,std::ios::binary | std::ios::noreplace);
        output << cyclic;
        check(output.good(),"Could not write cyclic fixture");
    }
    reject([&] { (void)Session::load(path); });
    reject([&] { (void)Document::load(path); });
    check(fs::remove(path),"Could not clean cyclic fixture");
    {
        std::ofstream output(path,std::ios::binary | std::ios::noreplace);
        output << first.encode() << "x";
        check(output.good(),"Could not write trailing-data fixture");
    }
    reject([&] { (void)Session::load(path); });
    check(fs::remove(path),"Could not clean trailing-data fixture");
}
} // namespace

int main() {
    try {
        sharedLists();
        roundTrip();
        cameraOutputs();
        floatPrecision();
        largeArrays();
        authoredNodeState();
        malformed();
        files();
        std::cout << "Scene round trip, float bits, large arrays, strict validation and concurrent saves passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
