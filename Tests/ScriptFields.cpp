#include "SceneFixture.hpp"
#include <Scene/Session.hpp>

#include <algorithm>
#include <array>
#include <iostream>
#include <limits>
#include <string>

namespace {
using namespace scene_test;

Document setup() {
    Document doc{90};
    Object child{{5,8,pose(3)},"Dial",{},{},{},{100}};
    child.scriptFields = ScriptFields({{100,1,ObjectReference{8}},{100,2,ObjectReference{90}}});
    Object parent{{8,0,pose(2)},"Mechanism",{},{},{},{200,100}};
    parent.scriptFields = ScriptFields({
        {200,2,std::string("Ω\n\u2605")},{100,1,ObjectReference{5}},{200,1,true},{200,UINT32_MAX,INT32_MIN},
        {100,2,glm::vec3{.25f,0,-1}},{200,3,1.25f},{200,4,ObjectReference{8}},{200,5,ObjectReference{}}
    });
    Object external{{90,0,pose(7)},"Guide",{},{},{},{200}};
    external.scriptFields = ScriptFields({{200,4,ObjectReference{5}}});
    doc.objects = {child,external,parent};
    return doc;
}

const ScriptFields& values(const Session& scene, ObjectId id) {
    const auto entity = scene.world().find(id);
    check(bool(entity),"No such object");
    return scene.document().objects.at(entity.slot).scriptFields;
}
ObjectId target(const Session& scene, ObjectId id, AssetId script, uint32_t field) {
    const auto settings = values(scene,id).forScript(script);
    const auto found = std::ranges::find(settings,field,&ScriptField::id);
    check(found != settings.end(),"Missing reference");
    return std::get<ObjectReference>(found->value).id;
}

void serialization() {
    const auto legacy = example().encode();
    check(Document::decode(legacy).encode() == legacy && legacy.find("scriptFields") == std::string::npos,
          "Changed the legacy layout");
    auto doc = setup();
    const auto encoded = doc.encode();
    const auto decoded = Document::decode(encoded);
    check(encoded == decoded.encode() && decoded.objects[2].scriptFields == doc.objects[2].scriptFields &&
          decoded.objects[2].scriptFields.forScript(200).size() == 6 &&
          decoded.objects[2].scriptFields.forScript(201).empty(),"Lost typed fields");
    Document large{5000};
    for (uint32_t i = 1; i <= 5000; ++i) {
        auto object = doc.objects[2];
        object.transform = {i,0,pose(float(i))};
        large.objects.push_back(std::move(object));
    }
    const auto streamed = large.encode();
    check(streamed.starts_with(R"({"cosmicScene":2,)") && Document::decode(streamed).encode() == streamed,
          "Large document field round trip");
    const auto bad = [&](std::string_view key, std::string_view substitute) {
        auto text = streamed;
        const auto start = text.find(key);
        check(start != std::string::npos,"Missing JSON test value");
        text.replace(start,key.size(),substitute);
        reject([&] { (void)Document::decode(text); });
    };
    bad(R"("cosmicScene":2)",R"("cosmicScene":1)");
    bad(R"("id":4294967295)",R"("id":4294967296)");
    bad(R"("type":"int")",R"("type":"other")");
    bad(R"("value":-2147483648)",R"("value":2147483648)");
    bad(R"("value":-2147483648)",R"("value":1.5)");
    bad(R"("value":true)",R"("value":1)");
    bad(R"("type":"vector3")",R"("type":"float")");
    bad(R"("type":"object")",R"("type":"int")");
    bad(R"("value":"5")",R"("value":"999999")");
    bad(R"("script":"200")",R"("script":"999")");
    bad(R"("type":"bool")",R"("id":1,"type":"bool")");
    bad(R"("value":1.25)",R"("value":1e-49)");
    const auto invalid = [&](FieldValue v) { reject([&] { (void)ScriptFields({{100,1,v}}); }); };
    invalid(std::numeric_limits<float>::quiet_NaN());
    invalid(glm::vec3(std::numeric_limits<float>::infinity(),0,1));
    invalid(std::string("x\0y",3));
    invalid(std::string("\xc0\x80"));
    invalid(std::string(1025,'X'));
    reject([] { (void)ScriptFields({{1,1,1},{1,1,2}}); });
    reject([] { (void)ScriptFields({{0,1,1}}); });
    reject([] { (void)ScriptFields({{1,0,1}}); });
    std::vector<ScriptField> fields;
    for (uint32_t i = 1; i <= 65; ++i) fields.push_back({100,i,true});
    reject([&] { (void)ScriptFields(fields); });
    doc.objects[2].scripts.clear();
    reject([&] { (void)doc.encode(); });
}

void edits() {
    Session scene(setup());
    const auto original = scene.document().encode();
    const auto root = scene.world().find(8);
    const auto prior = scene.revision();
    const std::array change{ScriptField{100,2,3.5f},ScriptField{100,1,ObjectReference{90}}};
    scene.setScriptFields(prior,root,100,change);
    check(target(scene,8,100,1) == 90 && values(scene,8).forScript(200).size() == 6,"Replaced unrelated fields");
    const auto after = scene.revision();
    const auto cost = scene.historyBytes();
    scene.setScriptFields(after,root,100,change);
    check(after == scene.revision() && scene.historyBytes() == cost,"No-op created history");
    reject([&] { scene.setScriptFields(prior,root,100,{}); });
    reject([&] { scene.setScriptFields(after,root,101,{}); });
    reject([&] { scene.setScriptFields(after,root,200,change); });
    reject([&] { scene.setScriptFields(after,root,100,std::array{ScriptField{100,1,ObjectReference{35}}}); });
    check(scene.revision() == after && scene.historyBytes() == cost,"Failed edit created history");
    scene.undo(after);
    check(scene.document().encode() == original,"Field undo");
    scene.redo(scene.revision());
    scene.setScripts(scene.revision(),root,std::array<AssetId,2>{100,200});
    check(target(scene,8,100,1) == 90,"Reorder discarded fields");
    scene.setScripts(scene.revision(),root,std::array<AssetId,1>{200});
    check(values(scene,8).forScript(100).empty(),"Detach kept orphan fields");
    scene.undo(scene.revision());
    scene.setComponents(scene.revision(),root,{},Camera{},PointLight{});
    check(target(scene,8,100,1) == 90,"Component edit discarded fields");
    scene.setScriptFields(scene.revision(),root,100,{});
    check(values(scene,8).forScript(100).empty(),"Failed to restore initializer");
    scene.enterPlay(scene.revision());
    reject([&] { scene.setScriptFields(scene.revision(),scene.world().find(8),100,change); });
    const auto preview = scene.snapshot();
    check(preview.encode().find("scriptFields") == std::string::npos,"Preview leaked script values");
    scene.leavePlay(scene.revision());
    Session limited(setup(),1);
    reject([&] { limited.setScriptFields(limited.revision(),limited.world().find(8),100,change); });
    check(limited.document().encode() == original && !limited.canUndo(),"Over-budget setting leaked");
}

void batchEdits() {
    Session scene(setup());
    const auto original = scene.document().encode();
    const auto parent = scene.world().find(8);
    const auto child = scene.world().find(5);
    const auto start = scene.revision();
    const std::array valuesA{ScriptField{100,1,ObjectReference{90}}};
    const std::array valuesB{ScriptField{200,4,std::string(1024,'Z')}};
    std::array changes{ScriptFieldEdit{parent,200,valuesB},ScriptFieldEdit{child,100,{}},
                       ScriptFieldEdit{parent,100,valuesA}};
    scene.setScriptFieldsBatch(start,changes);
    check(scene.revision().edit == start.edit+1 && scene.revision().generation == start.generation &&
          target(scene,8,100,1) == 90 && values(scene,5).empty() && values(scene,8).all().size() == 2 &&
          std::get<std::string>(values(scene,8).forScript(200)[0].value).size() == 1024,
          "Mixed field batch was not atomic");
    const auto edited = scene.document().encode();
    const auto stamp = scene.revision();
    const auto cost = scene.historyBytes();
    std::ranges::reverse(changes);
    scene.setScriptFieldsBatch(stamp,changes);
    check(scene.revision() == stamp && scene.historyBytes() == cost,"Identical batch created history");
    scene.undo(stamp);
    const auto before = scene.revision();
    check(scene.document().encode() == original && !scene.canUndo(),"Batch undo");
    reject([&] { scene.setScriptFieldsBatch(start,changes); });
    reject([&] { scene.setScriptFieldsBatch(before,{}); });
    changes.back() = changes.front();
    reject([&] { scene.setScriptFieldsBatch(before,changes); });
    changes.back() = {parent,200,valuesB};
    changes.back().entity.generation++;
    reject([&] { scene.setScriptFieldsBatch(before,changes); });
    const std::array bad{ScriptField{200,4,ObjectReference{9999}}};
    changes.back() = {parent,200,bad};
    reject([&] { scene.setScriptFieldsBatch(before,changes); });
    changes.back() = {parent,200,valuesA};
    reject([&] { scene.setScriptFieldsBatch(before,changes); });
    check(scene.revision() == before && scene.canRedo() && scene.historyBytes() == cost &&
          scene.document().encode() == original,"Failed field batch committed a prefix");
    scene.redo(before);
    check(scene.document().encode() == edited,"Field batch redo");
}

void patchEdits() {
    Session scene(setup());
    const auto original = scene.document().encode();
    const auto parent = scene.world().find(8);
    const auto child = scene.world().find(5);
    const auto start = scene.revision();
    const std::array a{ScriptField{100,1,ObjectReference{90}}};
    const std::array b{ScriptField{200,7,std::string(1024,'Q')},ScriptField{200,3,2.25f}};
    const std::array<uint32_t,3> reset{UINT32_MAX,5,9};
    const std::array<uint32_t,1> forget{1};
    std::array changes{ScriptFieldPatch{parent,200,b,reset},ScriptFieldPatch{child,100,{},forget},
                       ScriptFieldPatch{parent,100,a,{}}};
    scene.patchScriptFieldsBatch(start,changes);
    const auto first = scene.revision();
    const auto cost = scene.historyBytes();
    const auto edited = scene.document().encode();
    auto expected = setup();
    expected.objects[0].scriptFields = ScriptFields({{100,2,ObjectReference{90}}});
    expected.objects[2].scriptFields = ScriptFields({
        {200,2,std::string("Ω\n\u2605")},a[0],{200,1,true},{100,2,glm::vec3{.25f,0,-1}},b[1],
        {200,4,ObjectReference{8}},b[0]
    });
    check(first.edit == start.edit+1 && edited == expected.encode(),"Patch changed unnamed overrides");
    std::ranges::reverse(changes);
    scene.patchScriptFieldsBatch(first,changes);
    check(scene.revision() == first && scene.historyBytes() == cost,"Repeated patch created history");
    scene.undo(first);
    const auto before = scene.revision();
    check(scene.document().encode() == original && !scene.canUndo(),"Patch undo");
    reject([&] { scene.patchScriptFieldsBatch(start,changes); });
    reject([&] { scene.patchScriptFieldsBatch(before,{}); });
    const auto invalid = [&](ScriptFieldPatch last) {
        changes.back() = last;
        reject([&] { scene.patchScriptFieldsBatch(before,changes); });
    };
    invalid(changes.front());
    invalid({parent,200,{},{}});
    invalid({parent,200,a,{}});
    invalid({parent,300,{},forget});
    invalid({parent,200,std::span(b).first(1),std::array<uint32_t,1>{7}});
    invalid({parent,200,{},std::array<uint32_t,2>{5,5}});
    invalid({parent,200,{},std::array<uint32_t,1>{0}});
    invalid({parent,200,std::array{b[0],b[0]},{}});
    invalid({parent,200,b,std::array<uint32_t,63>{}});
    invalid({parent,200,std::array{ScriptField{200,4,ObjectReference{91}}},{}});
    auto stale = parent;
    ++stale.generation;
    invalid({stale,200,{},forget});
    check(scene.revision() == before && scene.canRedo() && scene.historyBytes() == cost &&
          scene.document().encode() == original,"Failed patch committed a prefix");
    scene.redo(before);
    check(scene.document().encode() == edited,"Patch redo");
}

void patchLimits() {
    auto doc = setup();
    auto& object = doc.objects[2];
    object.scripts = {100,200,300,400,500};
    std::vector<ScriptField> full;
    for (uint32_t group = 2; group <= 5; ++group)
        for (uint32_t id = 1; id <= 64; ++id) full.push_back({group*100,id,true});
    object.scriptFields = ScriptFields(std::move(full));
    Session scene(std::move(doc));
    const auto start = scene.revision();
    const auto parent = scene.world().find(8);
    const std::array a{ScriptField{100,99,true}};
    const std::array b{ScriptField{200,65,true}};
    const std::array<uint32_t,1> last{64};
    std::array move{ScriptFieldPatch{parent,100,a,{}},ScriptFieldPatch{parent,500,{},last}};
    reject([&] { scene.patchScriptFieldsBatch(start,std::span(move).first(1)); });
    move[0] = {parent,200,b,{}};
    reject([&] { scene.patchScriptFieldsBatch(start,move); });
    move[0] = {parent,100,a,{}};
    scene.patchScriptFieldsBatch(start,move);
    check(values(scene,8).all().size()==256 && values(scene,8).forScript(100).size()==1 &&
          values(scene,8).forScript(500).back().id==63,"Wrong limit during group transfer");
    std::array<uint32_t,64> all;
    for (uint32_t i = 0; i < all.size(); ++i) all[i] = 64-i;
    const ScriptFieldPatch clear{parent,200,{},all};
    scene.patchScriptFieldsBatch(scene.revision(),{&clear,1});
    check(values(scene,8).all().size()==192 && values(scene,8).forScript(200).empty(),"Partial full reset");
}

void references() {
    Session scene(setup());
    const auto root = scene.duplicate(scene.revision(),scene.world().find(8));
    check(root == 91 && target(scene,91,100,1) == 92 && target(scene,91,200,4) == 91 &&
          target(scene,92,100,1) == 91 && target(scene,92,100,2) == 90 && target(scene,90,200,4) == 5,
          "Duplicate failed to distinguish internal and external references");
    const auto before = scene.document().encode();
    scene.erase(scene.revision(),scene.world().find(8));
    check(!target(scene,90,200,4) && target(scene,91,100,1) == 92,"Delete left a broken incoming link");
    const auto erased = scene.document().encode();
    scene.undo(scene.revision());
    check(scene.document().encode() == before,"Delete undo failed to reconnect references");
    scene.redo(scene.revision());
    check(scene.document().encode() == erased,"Delete redo failed");
    std::vector<Creation> batch(2);
    batch[0].object.scripts = {100};
    batch[1].object.scripts = {200};
    batch[0].references = {{100,1,1}};
    batch[1].references = {{200,2,0}};
    batch[1].parentIndex = 0;
    const auto first = scene.createBatch(scene.revision(),batch);
    check(first == 93 && target(scene,93,100,1) == 94 && target(scene,94,200,2) == 93,"Batch local link");
    const auto current = scene.document().encode();
    scene.undo(scene.revision());
    const auto revision = scene.revision();
    batch[0].references[0].targetIndex = 2;
    reject([&] { scene.createBatch(revision,batch); });
    batch[0].references.clear();
    batch[0].object.scriptFields = ScriptFields({{100,1,ObjectReference{96}}});
    reject([&] { scene.createBatch(revision,batch); });
    check(scene.revision() == revision && scene.canRedo() && scene.document().lastId == 94,"Rejected draft consumed IDs");
    scene.redo(revision);
    check(scene.document().encode() == current,"Batch redo lost links");
}
} // namespace

int main() {
    try {
        serialization();
        edits();
        batchEdits();
        patchEdits();
        patchLimits();
        references();
        std::cout << "Typed script fields, references, duplication, deletion, versioning and history passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

