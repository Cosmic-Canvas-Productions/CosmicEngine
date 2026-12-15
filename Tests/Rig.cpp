#include <Animation/Rig.hpp>
#include <Core/WorkBatch.hpp>
#include "AllocationProbe.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace cosmic::animation;
using glm::mat4;
using glm::vec3;
using glm::vec4;
using enum Property;
using enum Interpolation;

void check(bool value,const char* why) {
    if (!value) throw std::runtime_error(why);
}

void reject(auto action) {
    try { action(); }
    catch (const std::invalid_argument&) { return; }
    catch (const std::out_of_range&) { return; }
    throw std::runtime_error("Invalid motion accepted");
}

bool exact(std::span<const mat4> a,std::span<const mat4> b) {
    return a.size()==b.size() && (!a.size() || std::memcmp(a.data(),b.data(),a.size_bytes())==0);
}

bool close(vec4 value,vec4 wanted) {
    return glm::length(value-wanted)<0.00002f;
}

mat4 move(float x,float y) { return glm::translate(mat4(1),vec3(x,y,0)); }

Rig example() {
    std::vector<Node> nodes(3);
    nodes[0].parent=2;
    nodes[0].rest.translation.x=1;
    nodes[1].parent=0;
    nodes[1].matrix=move(0,2);
    nodes[1].name="Lamp";
    nodes[2].name="Root";
    nodes[2].rest.translation.x=2;
    const vec4 zero(0),start(2,0,0,0),end(6,0,0,0),identity(0,0,0,1),turn(0,0,1,0);
    const auto infinity=std::numeric_limits<float>::max();
    return {std::move(nodes),{{0,move(-3,0)},{2,move(-2,0)},{1,move(-3,-2)}},{
        {"Turn",{{2,Translation,Linear,{0,2},{start,end}},
                 {2,Rotation,Linear,{0,2},{identity,turn}},
                 {0,Scale,Step,{.25f,1,1.5f},{{1,1,1,0},{3,1,1,0},{2,1,1,0}}}}},
        {"Curve",{{2,Translation,Cubic,{0,2},{zero,start,{4,0,0,0},zero,end,zero}},
                  {2,Rotation,Cubic,{0,2},{zero,identity,zero,zero,turn,zero}}}},
        {"Static",{{0,Translation,Step,{0},{{7,0,0,0}}}}},
        {"Antipodal",{{2,Rotation,Linear,{0,1},{identity,-identity}}}},
        {"Collapse",{{0,Scale,Linear,{0,1},{{1,1,1,0},{-1,1,1,0}}}}},
        {"Invalid middle",{{2,Rotation,Cubic,{0,1},{zero,identity,zero,zero,-identity,zero}}}},
        {"World overflow",{{2,Translation,Linear,{0,1},{start,{infinity,0,0,0}}},
                           {0,Translation,Linear,{0,1},{start,{infinity,0,0,0}}}}},
        {"Curve overflow",{{0,Translation,Cubic,{0,20},{zero,start,{infinity,0,0,0},zero,end,zero}}}},
        {"Shortest",{{2,Rotation,Linear,{0,1},{identity,{0,0,-.8f,-.6f}}}}}
    }};
}

void playback() {
    const auto rig=example();
    Pose pose(rig);
    check(pose.revision()==1 && pose.palette().size()==3 && pose.models()[1]==move(3,2) &&
          std::ranges::all_of(pose.palette(),[](const mat4& p){return p==mat4(1);}),"Wrong inverse bind or order");
    check(!pose.sample({}) && rig.nodes()[1].name=="Lamp" && rig.clips()[0].name=="Turn","Lost rest pose");
    pose.sample({0,.999});
    check(pose.locals()[0][0].x==1,"Step changed before the boundary");
    pose.sample({0,1});
    check(pose.locals()[0][0].x==3 && close(pose.models()[0][3],{4,1,0,1}) &&
          close(pose.models()[1][3],{2,1,0,1}) &&
          close(pose.palette()[2]*vec4(3,2,0,1),{2,1,0,1}),"Broken hierarchy or skin space");
    const auto revision=pose.revision();
    check(!pose.sample(rig.atTick(0,120,120)) && pose.revision()==revision,"A repeated pose invalidated the palette");
    pose.sample({0,92});
    check(pose.locals()[0][0].x==2 && close(pose.models()[0][3],{5,0,0,1}),"Last key did not hold");
    pose.sample({0,2,Wrap::Loop});
    check(pose.models()[0]==move(3,0),"Loop did not return to first time");
    pose.sample({1,1});
    check(close(pose.models()[0][3],{5,1,0,1}) && close(pose.models()[1][3],{3,1,0,1}),
          "Cubic tangent scale or quaternion normalization");
    pose.sample({2,500,Wrap::Loop});
    check(pose.models()[0]==move(9,0) && rig.duration(2)==0,"Lost single key or rest components");
    pose.sample({},Time{0,2},.5f);
    check(close(pose.models()[0][3],{4,1,0,1}) && pose.locals()[0][0].x==1.5f,
          "Blend must interpolate local components before composition");
    pose.sample({},Time{2,0},1);
    check(pose.models()[0]==move(9,0),"Blend endpoint");
    pose.sample({3,.5});
    check(pose.models()[0]==move(3,0),"Antipodal linear quaternion crossed zero");
    pose.sample({8,.5});
    check(close(pose.models()[0][3],{2.6f,.8f,0,1}),"Quaternion followed the long arc");

    for (uint32_t rate:{24u,30u,60u,120u,240u,1001u}) {
        for (auto tick:std::array<uint64_t,7>{0,1,2*rate-1,2*rate,UINT64_C(1)<<53,(UINT64_C(1)<<53)+1,UINT64_MAX}) {
            const auto time=rig.atTick(0,tick,rate,Wrap::Loop,.25);
            check(time.seconds==double(tick%(2*rate)+.25)/rate,"Tick precision lost in a loop");
        }
    }
    const auto time=rig.atTick(0,UINT64_MAX,120);
    check(time.seconds==2 && rig.atTick(2,100,30,Wrap::Loop).seconds==0,"Broken long timeline");
    reject([&]{rig.atTick(0,1,0);});
    reject([&]{rig.atTick(0,1,120,Wrap::Loop,1);});
    reject([&]{rig.atTick(0,1,120,Wrap(9));});
    reject([&]{rig.duration(100);});
}

void recovery() {
    const auto rig=example();
    Pose pose(rig);
    pose.sample({0,1});
    const auto snapshot=[](auto data){return std::vector<mat4>(data.begin(),data.end());};
    const auto locals=snapshot(pose.locals()), models=snapshot(pose.models()), joints=snapshot(pose.palette());
    const auto version=pose.revision();
    auto invalid=[&](Time a,Time b={},float weight=0) {
        reject([&]{ pose.sample(a,b,weight); });
        check(version==pose.revision() && exact(locals,pose.locals()) && exact(models,pose.models()) &&
              exact(joints,pose.palette()),"Failed sample changed a published pose");
        check(!pose.sample({0,1}),"Bad cursor hint after rejected sample");
    };
    invalid({0,-1});
    invalid({999,0});
    invalid({0,0,Wrap(9)});
    invalid({1,std::numeric_limits<double>::quiet_NaN()});
    invalid({},Time{0,2},std::numeric_limits<float>::quiet_NaN());
    invalid({},Time{0,2},1.01f);
    invalid({4,.5});
    invalid({5,.5});
    invalid({6,1});
    invalid({7,10});
    invalid({},Time{4,1},.5f);
    check(pose.sample({2,0}) && pose.models()[0]==move(9,0),"No recovery after rejected keys");
    reject([&]{Pose bad(rig,nullptr);});
    bool failed=false;
    try { Pose bad(rig,std::pmr::null_memory_resource()); }
    catch (const std::bad_alloc&) { failed=true; }
    check(failed,"Allocation failure was ignored");
}

void malformed() {
    const auto bad=std::numeric_limits<float>::infinity();
    const auto invalid=[&](auto change) {
        std::vector<Node> nodes(2);
        nodes[1].parent=0;
        std::vector<Joint> joints{{0},{1}};
        std::vector<Clip> clips{{"One",{{1,Translation,Linear,{0,1},{vec4(0),vec4(1,0,0,0)}}}}};
        change(nodes,joints,clips);
        reject([&]{Rig motion(std::move(nodes),std::move(joints),std::move(clips));});
    };
    invalid([](auto& n,auto&,auto&){n.clear();});
    invalid([](auto& n,auto&,auto&){n[0].parent=1;});
    invalid([](auto& n,auto&,auto&){n[1].parent=8;});
    invalid([](auto& n,auto&,auto&){n[1].parent=none;});
    invalid([](auto& n,auto&,auto&){n[1].matrix=mat4(1);});
    invalid([](auto& n,auto&,auto&){n[0].rest.rotation=vec4(1);});
    invalid([](auto& n,auto&,auto&){n[0].rest.scale.z=0;});
    invalid([](auto& n,auto&,auto&){n[0].name="\x80";});
    invalid([](auto&,auto& j,auto&){j[0].node=2;});
    invalid([](auto&,auto& j,auto&){j[0].node=1;});
    invalid([](auto&,auto& j,auto&){j[1].inverseBind[0].w=1;});
    invalid([](auto&,auto&,auto& c){c[0].channels.clear();});
    invalid([](auto&,auto&,auto& c){c[0].channels.push_back(c[0].channels.front());});
    const auto track=[&](auto change){invalid([&](auto&,auto&,auto& c){change(c[0].channels[0]);});};
    track([](auto& c){c.node=2;});
    track([](auto& c){c.property=Property(44);});
    track([](auto& c){c.interpolation=Interpolation(99);});
    track([](auto& c){c.interpolation=Cubic;});
    track([](auto& c){c.property=Rotation;});
    track([](auto& c){c.values.pop_back();});
    track([](auto& c){c.times[1]=0;});
    track([](auto& c){c.times[0]=-1;});
    track([&](auto& c){c.times[1]=bad;});
    track([&](auto& c){c.values[1].x=bad;});
    track([](auto& c){c.values[1].w=1;});
}

void concurrency() {
    const auto rig=example();
    const auto run=[&](unsigned seed) {
        std::array<std::byte,16384> arena;
        std::pmr::monotonic_buffer_resource storage(arena.data(),arena.size(),std::pmr::null_memory_resource());
        Pose sample(rig,&storage);
        for (uint32_t tick=0;tick<2048;++tick) {
            const auto a=rig.atTick(0,(tick+seed)*7,120,Wrap::Loop);
            const auto b=rig.atTick(1,(2048-tick)*11,120,Wrap::Loop);
            sample.sample(a,b,float(tick%9)/8.f);
        }
        sample.sample({0,1});
        check(close(sample.models()[1][3],{2,1,0,1}),"Independent playback drifted");
    };
    cosmic::WorkBatch threads(4);
    threads.run(8,[&](size_t i){run(unsigned(i));});
    const auto before=allocations.load();
    watching=true;
    threads.run(32,[&](size_t i){run(unsigned(i));});
    watching=false;
    check(allocations.load()==before,"Heap activity during playback");
    std::vector<Node> chain(Rig::maxNodes);
    for (uint32_t i=0;i<chain.size()-1;++i) {
        chain[i].parent=i+1;
        chain[i].rest.translation.x=1;
    }
    Pose deep(Rig(std::move(chain),{{0}},{}));
    check(deep.palette()[0][3].x==65535 && !deep.sample({}),"Deep parent chain was not iterative");
}
} // namespace

int main() try {
    playback();
    recovery();
    malformed();
    concurrency();
    std::cout << "Rig tests passed. 65,536 concurrent crossfades, no heap allocations and 65,536 levels of ancestry.\n";
    return 0;
} catch (const std::exception& e) {
    watching=false;
    std::cerr << e.what() << '\n';
    return 1;
}
