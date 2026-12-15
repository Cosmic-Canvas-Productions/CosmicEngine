#include <Scene/Session.hpp>
#include "../Tests/AllocationProbe.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {

using Clock=std::chrono::steady_clock;
using namespace cosmic::scene;
using Kind=ScriptRule::Kind;

struct Case {
    const char* name;
    uint32_t scene,branch,copies,links,materials;
};

// Keep the two small edits in a large existing scene. Exercise both
// material lists and dense reference graphs up to the scene limit.
constexpr std::array cases{
    Case{"Leaf",196608,1,1,0,1},
    Case{"Assembly",196608,66,2,0,3},
    Case{"Array",65536,66,256,0,3},
    Case{"Materials",80000,128,64,0,64},
    Case{"OneLink",160000,128,128,1,0},
    Case{"EightLinks",196608,128,128,8,0},
    Case{"Hierarchy",98304,16384,1,4,0},
    Case{"Full",245760,64,256,4,8}
};
constexpr std::array<std::string_view,6> phases{"Capture","Encode","Decode","Place","Undo","Redo"};

void require(bool ok,const char* message) {
    if (!ok) throw std::logic_error(message);
}

glm::mat4 pose(uint32_t x) {
    glm::mat4 result(1.0f);
    result[3].x=float(x);
    return result;
}

Document fixture(const Case& plan) {
    // IDs 1 and 2 are external anchors. Place objects 3..branch+2
    // under one root in a wide forest.
    Document doc{plan.scene};
    doc.objects.reserve(plan.scene);
    doc.objects.push_back({{1,0,pose(1)},"First"});
    doc.objects.push_back({{2,0,pose(2)},"Second"});
    for (uint32_t slot=0;slot<plan.branch;++slot) {
        const auto id=slot+3;
        const auto parent=slot==0 ? 0u : (slot-1)/4+3;
        auto& object=doc.objects.emplace_back();
        object.transform={id,parent,pose(slot%7)};
        object.name="Member "+std::to_string(id);
        if (plan.materials) object.mesh=Mesh{12,std::vector<AssetId>(plan.materials,91)};
        if (plan.links) {
            object.scripts={10};
            std::vector<ScriptField> fields;
            fields.reserve(plan.links+2);
            for (uint32_t k=0;k<plan.links;++k)
                fields.push_back({10,k+1,ObjectReference{3+(slot*27+k*19+5)%plan.branch}});
            fields.push_back({10,9,ObjectReference{1+slot%2}});
            fields.push_back({10,10,int32_t(slot)});
            object.scriptFields=ScriptFields(std::move(fields));
        }
    }
    for (uint32_t slot=plan.branch+2;slot<plan.scene;++slot)
        doc.objects.push_back({{slot+1,0,pose(slot%17)},"Other"});
    return doc;
}

struct Cost {
    double ms{};
    uint64_t calls{},volume{};
};

// Allocation accounting uses a separate, untimed iteration. Its atomic
// counters do not run in the latency series. Count C++ new, including
// over-aligned requests. C allocations inside the parser are outside it.
struct Sample {
    bool track;
    std::array<Cost,phases.size()> costs{};
    void run(size_t step,auto&& operation) {
        auto& cost=costs[step];
        if (track) {
            allocations=0;
            bytes=0;
            watching=true;
            try { operation(); }
            catch (...) { watching=false; throw; }
            watching=false;
            cost.calls=allocations.load();
            cost.volume=bytes.load();
        } else {
            auto start=Clock::now();
            operation();
            cost.ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        }
    }
};

// Recover the correspondence from the unique fixture names, without
// assuming sibling order or trusting the remapped reference fields.
std::vector<uint32_t> correspondence(const Prefab& asset) {
    std::vector<uint32_t> offsets(asset.objects().size(),UINT32_MAX);
    for (uint32_t row=0; row<offsets.size();++row) {
        const auto& text=asset.objects()[row].name;
        require(text.starts_with("Member "),"Lost name prefix");
        uint32_t id{};
        const auto* last=text.data()+text.size();
        auto [end,error]=std::from_chars(text.data()+7,last,id);
        require(error==std::errc{} && end==last && id>=3 && id-3<offsets.size() && offsets[id-3]==UINT32_MAX,
            "Incomplete branch");
        offsets[id-3]=row;
    }
    return offsets;
}

uint64_t inspect(const Session& editor,const Case& plan,const Session::Instances& added,
                 std::span<const uint32_t> offsets) {
    const auto& scene=editor.document();
    const auto& graph=editor.world();
    require(added.stride==plan.branch && added.count==plan.copies && !added.migration.fields &&
        graph.size()==plan.scene+plan.copies*plan.branch && scene.objects.size()==graph.size() &&
        added.first==editor.selection() && scene.lastId==added.first+plan.branch*plan.copies-1,"Bad placement");
    uint64_t fingerprint=14695981039346656037ull;
    const auto mix=[&](uint64_t value){ fingerprint=(fingerprint^value)*1099511628211ull; };
    for (uint32_t i=0;i<plan.copies;++i) {
        const auto first=added.first+i*plan.branch;
        for (uint32_t slot=0;slot<plan.branch;++slot) {
            const auto index=plan.scene+i*plan.branch+offsets[slot];
            const auto& object=scene.objects[index];
            const auto id=first+offsets[slot];
            const auto parent=slot==0 ? 1ull : first+offsets[(slot-1)/4];
            const auto entity=graph.at(index);
            require(object.transform.id==id && object.transform.parent==parent && graph.find(id)==entity &&
                graph.id(graph.parent(entity))==parent,"Wrong identity or parent");
            const auto& start=scene.objects[slot+2];
            require(start.name==object.name && start.mesh==object.mesh,"Changed material or name");
            const auto& expected=graph.world(graph.at(slot+2));
            const auto& current=graph.world(entity);
            require(current==pose(i*5+1)*expected,"Wrong world transform");
            mix(id); mix(parent); mix(std::bit_cast<uint32_t>(current[3].x));
            if (plan.links) {
                auto fields=object.scriptFields.forScript(10);
                require(fields.size()==plan.links+2 && std::get<int32_t>(fields.back().value)==int32_t(slot),
                    "Lost a component or setting");
                for (uint32_t k=0;k<=plan.links;++k) {
                    const auto target=std::get<ObjectReference>(fields[k].value).id;
                    auto expect=k==plan.links ? 2-slot%2 : first+offsets[(slot*27+k*19+5)%plan.branch];
                    require(target==expect,"Wrong target");
                    mix(target);
                }
            }
        }
    }
    return fingerprint;
}

void study(Case plan,uint32_t repeat,bool check) {
    if (check) {
        plan.branch=std::min(plan.branch,128u);
        plan.copies=std::min(plan.copies,4u);
        plan.scene=plan.branch+17;
    }
    Session editor(fixture(plan));
    std::vector<ScriptRule> schema{{10}};
    for (uint32_t i=1;i<=9;++i) schema.push_back({10,i,Kind::Reference});
    schema.push_back({10,10,Kind::Integer,0,100000});
    const auto state=editor.documentState();
    std::string canonical;
    std::vector<uint32_t> offsets;
    // Run one cold edit before counting allocations. The first insertion
    // can grow the editor. Undo keeps that high-water capacity and ID.
    for (int pass=-2;pass<int(repeat);++pass) {
        Sample sample{pass==-1};
        const auto& graph=editor.world();
        std::optional<Prefab> asset,copy;
        std::string encoded;
        sample.run(0,[&]{
            asset.emplace(editor.capturePrefab(editor.revision(),graph.find(3),
                {{std::byte{1}}, {std::byte{2}}, "Assembly"}));
        });
        sample.run(1,[&]{ encoded=asset->encode(); });
        sample.run(2,[&]{ copy.emplace(Prefab::decode(encoded)); });
        if (canonical.empty()) {
            canonical=encoded;
            offsets=correspondence(*copy);
        }
        require(canonical==encoded && copy->inputs().size()==(plan.links ? 2u : 0u) &&
            copy->objects().size()==plan.branch,"Unstable asset");
        if (pass<0) require(copy->encode()==canonical,"Round trip differs");
        const std::array anchors{graph.find(2),graph.find(1)};
        std::vector<PrefabPlacement> requests;
        requests.reserve(plan.copies);
        for (uint32_t i=0;i<plan.copies;++i)
            requests.push_back({graph.find(1),std::span(anchors).first(copy->inputs().size()),pose(5*i)});
        Session::Instances added{};
        auto next=editor.document().lastId+1;
        sample.run(3,[&]{ added=editor.instantiate(editor.revision(),*copy,requests,schema); });
        require(added.first==next && editor.canUndo(),"Lost ID high-water mark");
        auto key=inspect(editor,plan,added,offsets);
        auto retained=editor.historyBytes();
        sample.run(4,[&]{ editor.undo(editor.revision()); });
        require(editor.world().size()==plan.scene && !editor.world().find(next) &&
            editor.documentState()==state && !editor.canUndo() && editor.canRedo(),"Incomplete undo");
        sample.run(5,[&]{ editor.redo(editor.revision()); });
        require(inspect(editor,plan,added,offsets)==key && editor.historyBytes()==retained,"Redo differs");
        editor.undo(editor.revision());
        if (!check) for (size_t j=0;j<phases.size();++j) {
            const auto& cost=sample.costs[j];
            std::cout << plan.name << ',' << pass << ',' << phases[j] << ',' << plan.scene << ','
                << plan.branch << ',' << plan.copies << ',' << plan.links << ',' << plan.materials << ','
                << encoded.size() << ',' << retained << ',' << std::hex << key << std::dec << ','
                << cost.ms << ',' << cost.calls << ',' << cost.volume << '\n';
        }
    }
}

} // namespace

int main(int argc,char** argv) try {
    if (argc==2 && std::string_view(argv[1])=="--check") {
        for (auto item:cases) study(item,1,true);
        std::cout << "Prefab capture, codec, placement, undo and redo verified\n";
        return 0;
    }
    if (argc!=3) throw std::invalid_argument("Use --check or --forward|--reverse REPEATS");
    std::string_view mode=argv[1],arg=argv[2];
    uint32_t repeat{};
    auto [end,error]=std::from_chars(arg.data(),arg.data()+arg.size(),repeat);
    if ((mode!="--forward" && mode!="--reverse") || end!=arg.data()+arg.size() ||
        error!=std::errc{} || !repeat || repeat>500) throw std::invalid_argument("Bad timing options");
    std::cout << "Case,Pass,Phase,Scene,Branch,Copies,Links,Materials,FileBytes,HistoryBytes,Key,Ms,Calls,RequestedBytes\n"
              << std::setprecision(10);
    for (size_t i=0;i<cases.size();++i) study(cases[mode=="--forward" ? i : cases.size()-1-i],repeat,false);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
