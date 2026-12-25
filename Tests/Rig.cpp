#include <Animation/Rig.hpp>
#include <Animation/WeightCurves.hpp>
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

void zeroScale() {
    // At a continuous crossing the point collapses onto the original
    // pivot, including its inverse bind. A blend must produce the same pose.
    const auto motion=example();
    Pose pose(motion);
    const vec4 point(4,2,1,1);
    check(pose.sample({4,.5}) && pose.palette()[2]*point==vec4(3,2,1,1) &&
          pose.models()[1][0]==vec4(0),"Linear scale missed the pivot");
    check(!pose.sample({},Time{4,1},.5f),"Crossfade did not reproduce exact zero");
    check(pose.sample({4,1}) && pose.palette()[2]*point==vec4(2,2,1,1),
          "Reflected motion did not resume after zero");

    // A hidden branch can have an authored zero rest scale, while a
    // static matrix descendant remains flat once the branch is shown.
    std::vector<Node> nodes(2);
    nodes[0].rest.translation=vec3(3,4,0);
    nodes[0].rest.scale=vec3(0);
    nodes[1].parent=0;
    nodes[1].matrix=glm::scale(move(2,3),vec3(1,0,1));
    const vec4 zero(0),scale(1,1,1,0);
    Rig visibility(std::move(nodes),{{1}},{
        {"Show",{{0,Scale,Step,{0,1,2,3},{zero,scale,-scale,zero}}}},
        {"Dip",{{0,Scale,Cubic,{0,1},{zero,scale,{-4,0,0,0},{4,0,0,0},scale,zero}}}}
    });
    visibility.validateMotion();
    Pose branch(visibility);
    const auto tip=[&] { return branch.palette()[0]*point; };
    check(tip()==vec4(3,4,0,1) && !branch.sample({0,std::nextafter(1.,0.)}),
          "Zero rest scale lost or step began too early");
    check(branch.sample({0,1}) && tip()==vec4(9,7,1,1) && !branch.sample({0,std::nextafter(2.,0.)}),
          "Step reveal changed the flattened matrix child");
    check(branch.sample({0,2}) && tip()==vec4(-3,1,-1,1) && branch.sample({0,3}) && tip()==vec4(3,4,0,1),
          "Step reflection or hide was smoothed");
    check(branch.sample({1,.5}) && tip()==vec4(3,7,1,1) && branch.sample({1,1}) && tip()==vec4(9,7,1,1),
          "Cubic scale did not touch zero and recover");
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
    invalid({5,.5});
    invalid({6,1});
    invalid({7,10});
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
    invalid([&](auto& n,auto&,auto&){n[0].rest.scale.z=bad;});
    invalid([](auto& n,auto&,auto&){n[0].matrix=mat4(0);});
    invalid([](auto& n,auto&,auto&){n[0].name="\x80";});
    invalid([](auto&,auto& j,auto&){j[0].node=2;});
    invalid([](auto&,auto& j,auto&){j[0].node=1;});
    invalid([](auto&,auto& j,auto&){j[1].inverseBind[0].w=1;});
    invalid([](auto&,auto& j,auto&){j[1].inverseBind[0]=j[1].inverseBind[1];});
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

void editablePose() {
    const auto rig=example();
    Pose actor(rig);
    std::vector<Local> origin(rig.nodes().size());
    actor.sample({0,.75},{1,.35},.41f,{},origin);
    const auto captured=actor.models()[1];
    check(!actor.sample({},{2},0,{origin,{}}) && actor.models()[1]==captured,
          "Jump on interrupting a crossfade");
    check(actor.sample({},{2},.3f,{origin,{}},origin),"Ignoring a frozen pose");
    check(!actor.sample({},{0},0,{origin,{}}),"Jump on interrupting a retargeted fade");
    std::array<LocalEdit,2> edits{{{0,{{7,0,0}}},{2,{{3,4,0}}}}};
    check(actor.sample({},{0},.2f,{origin,edits}) && actor.models()[1]==move(10,6),
          "Local override did not reach a descendant");
    const auto before=actor.revision();
    std::swap(edits[0],edits[1]);
    reject([&]{ actor.sample({},{},0,{{},edits}); });
    edits[0].node=1;
    reject([&]{ actor.sample({},{},0,{{},std::span(edits).first(1)}); });
    edits[0].node=0;
    edits[0].value.scale.x=std::numeric_limits<float>::quiet_NaN();
    reject([&]{ actor.sample({},{},0,{{},std::span(edits).first(1)}); });
    check(actor.revision()==before && actor.models()[1]==move(10,6),"Rejected override changed the published pose");
    edits[0].value.scale.x=0;
    check(actor.sample({},{},0,{{},std::span(edits).first(1)}) && actor.models()[1][0]==vec4(0),
          "A zero local edit did not reach descendants");
    check(actor.sample({}) && actor.models()[1]==move(3,2),"Override persisted after removal");
}

void preflight() {
    auto rig=example();
    const auto single=[&](Clip clip) {
        Rig copy({rig.nodes().begin(),rig.nodes().end()},{rig.joints().begin(),rig.joints().end()},{std::move(clip)});
        copy.validateMotion();
    };
    for (auto index:{0u,1u,2u,3u,4u,8u}) single(rig.clips()[index]);
    for (auto index:{5u,6u,7u}) {
        const auto& source=rig.clips()[index];
        try { single(source); }
        catch (const std::invalid_argument& error) {
            std::string_view message(error.what());
            check(message.find(source.name)!=message.npos && message.find("interval")!=message.npos &&
                  message.find("joint ")!=message.npos,"Incomplete animation diagnostic");
            continue;
        }
        throw std::runtime_error("Missed unsafe channel interpolation");
    }
    // A negative interval away from the midpoint is also valid.
    const vec4 zero(0),scale(1,1,1,0);
    Clip pocket{"Handle",{{0,Scale,Cubic,{1,2},{zero,scale,{-12,0,0,0},{-12,0,0,0},scale,zero}}}};
    single(pocket);
    pocket.channels[0].interpolation=Step;
    pocket.channels[0].values={scale,-scale};
    single(pocket);
    std::stop_source cancel;
    cancel.request_stop();
    try { rig.validateMotion(cancel.get_token()); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error("Ignored validation cancellation");
}

void layeredPlayback() {
    // Two independent channels. One passes through an in-between shape,
    // the other has a discontinuity with a separate additive layer.
    WeightClip drivers{11,13,46186158000.};
    CurveLayer line,hold,offset;
    line.value.keys={{11,0},{13,2}};
    hold.value.keys={{11,-1,CurveMode::Hold},{12,.75}};
    offset.op=CurveOperation::Add;
    offset.value.constant=2;
    offset.weight.constant=.25;
    drivers.drivers={{0,{.5,1.5},{line}},{0,{1},{hold,offset}}};
    Channel track{0,Weights,WeightCurves,{0,2},{},encodeWeightCurves(drivers)};
    const MorphLayout rest{{0,3},{0,0,.25f}};
    auto make=[&](const Channel& c){return Rig({{}},{},{{"Layered",{c}}},rest);};
    auto rig=make(track);
    rig.validateMotion();
    Pose pose(rig);
    auto equal=[&](std::array<float,3> expected) {return std::ranges::equal(pose.weights(),expected);};
    check(validateWeightCurves(track.curves,3,2)==4 && pose.sample({0,0}) && equal({0,0,-.5f}) &&
          pose.sample({0,.5}) && equal({1,0,-.5f}) &&
          pose.sample({0,1}) && equal({.5f,.5f,1.25f}) &&
          pose.sample({0,2}) && equal({-.5f,1.5f,1.25f}) &&
          pose.sample({0,2,Wrap::Loop}) && equal({0,0,-.5f}),"Layered weights lost timing or extrapolation");
    std::array<Local,1> local;
    std::array<float,3> frozen;
    const auto before=allocations.load();
    watching=true;
    for (unsigned i=0;i<1000;++i) {
        pose.sample({0,1},{0,0},.5f,{},local,frozen);
        check(equal({.25f,.25f,.375f}) && !pose.sample({},{},0,{local,{},frozen}),
              "Frozen scalar tracks changed during retargeting");
    }
    watching=false;
    check(allocations.load()==before,"Animating layered weights allocated");
    auto invalid=[&](auto damage) {
        auto copy=track;
        damage(copy);
        reject([&]{make(copy);});
    };
    invalid([](Channel& c){c.curves.pop_back();});
    invalid([](Channel& c){c.curves.push_back(1);});
    invalid([](Channel& c){c.curves.clear();});
    invalid([](Channel& c){c.times[1]=1;});
    invalid([](Channel& c){c.times[0]=.5f;});
    invalid([](Channel& c){c.times.push_back(3);});
    invalid([](Channel& c){c.times.clear();});
    invalid([](Channel& c){c.values.emplace_back(0.f);});
    invalid([](Channel& c){c.property=Translation;});
    invalid([](Channel& c){c.interpolation=Linear; c.values.resize(2);});
}

void coupledPlayback() {
    TransformClip clip{2,3,24000};
    auto& track=clip.tracks.emplace_back();
    track.property=TransformProperty::Translation;
    track.layers.emplace_back().axes[0].keys={
        {2,-.25,CurveMode::Next},{2.5,1.5,CurveMode::Hold},{3,-1}};
    const Channel shape{0,Weights,Linear,{0,1},{{0,0,0,0},{1,0,0,0}}};
    const Channel joint{0,Translation,TransformCurves,{0,1},{},encodeTransformCurves(clip)};
    auto make=[&](std::vector<Channel> channels) {
        return Rig({{}},{},{{"Coupled",std::move(channels)}},{{0,1},{0}});
    };
    auto rig=make({shape,joint});
    rig.validateMotion();
    Pose pose(rig);
    auto at=[&](double t,float expected) {
        pose.sample({0,t});
        return pose.components()[0].translation.x==expected && pose.weights()[0]==float(t);
    };
    check(validateTransformCurves(joint.curves,1)==3 && at(0,-.25f) && at(.0005,1.5f) &&
          at(.5,1.5f) && at(.999,1.5f) && at(1,-1),"Temporal discontinuity or sibling morph was lost");
    const auto before=allocations.load();
    watching=true;
    for (unsigned i=0;i<1000;++i) pose.sample({0,double(i)/1000},{0,1},.25f);
    watching=false;
    check(allocations.load()==before,"Animating coupled properties allocated");
    for (auto property:{Translation,Rotation,Scale}) {
        Channel extra{0,property,Step,{0},{property==Rotation ? vec4(0,0,0,1) : vec4(1,1,1,0)}};
        reject([&]{make({extra,joint});});
        reject([&]{make({joint,extra});});
    }
    auto broken=joint;
    broken.curves.pop_back();
    reject([&]{make({broken});});
    broken=joint;
    broken.property=Rotation;
    reject([&]{make({broken});});
    broken=joint;
    broken.times.back()=2;
    reject([&]{make({broken});});
}

void morphPlayback() {
    // One matrix node spans two vectors, the other owns an unrelated
    // scalar. Missing channels must return to the correct per-node rest.
    std::vector<Node> nodes(2);
    nodes[0].matrix=move(3,2);
    nodes[1].parent=0;
    nodes[1].rest.rotation.w=std::nextafter(1.f,0.f);
    const MorphLayout rest{{0,6,7},{0,0,.2f,0,-.5f,1,.75f}};
    const vec4 z(0);
    const Channel curve{0,Weights,Cubic,{0,2},
        {z,z,z,z,{0,0,0,4},{2,-2,0,0}, {0,-2,0,0},{0,2,0,0},z,z,z,z}};
    const Channel step{1,Weights,Step,{0,1,2},{{.4f,0,0,0},{2,0,0,0},{-1,0,0,0}}};
    const Channel line{0,Weights,Linear,{0,2},{{-1,0,1,2},{-2,3,0,0},{3,0,-1,-2},{2,1,0,0}}};
    const Rig rig(nodes,{{0}},{{"Pulse",{curve,step}},{"Sweep",{line}}},rest);
    rig.validateMotion();
    Pose pose(rig);
    auto equal=[&](std::array<float,7> expected) {return std::ranges::equal(pose.weights(),expected);};
    check(rig.duration(0)==2 && rig.restWeights(0).size()==6 && rig.restWeights(1)[0]==.75f &&
          std::ranges::equal(pose.weights(),rest.rest),"Missing default node weights");
    const auto atRest=pose.revision();
    check(pose.sample({0,1}) && equal({0,.5f,0,1,.5f,-1,2}) && pose.palette()[0]==move(3,2) &&
          pose.revision()==atRest+1 && !pose.sample({0,1}),"Cubic tangents or weight-only revision failed");
    check(pose.sample({0,2}) && equal({0,0,0,0,0,0,-1}) &&
          pose.sample({0,2,Wrap::Loop}) && equal({0,0,0,0,0,0,.4f}),"Weight sampler clamp or loop failed");
    check(pose.sample({1,1}) && equal({1,0,0,0,0,2,.75f}),"Weight groups bled into another node");
    std::array<Local,2> local;
    std::array<float,7> frozen;
    const auto before=allocations.load();
    watching=true;
    for (unsigned i=0;i<1000;++i) {
        pose.sample({0,1},{1,1},.5f,{},local,frozen);
        check(local[1].rotation==nodes[1].rest.rotation,"An untouched rest quaternion drifted during a morph fade");
        check(equal({.5f,.25f,0,.5f,.25f,.5f,1.375f}) &&
              !pose.sample({},{1},0,{local,{},frozen}),"Weight discontinuity in a frozen fade");
        pose.sample({},{1,1},.5f,{local,{},frozen},local,frozen);
        check(equal({.75f,.125f,0,.25f,.125f,1.25f,1.0625f}),"Retargeted weight fade failed");
    }
    watching=false;
    check(allocations.load()==before,"Animation of morph weights allocated");
    const auto revision=pose.revision();
    reject([&]{pose.sample({},{},0,{local,{}});});
    reject([&]{pose.sample({},{},0,{{},{},frozen});});
    reject([&]{pose.sample({},{},0,{},local,std::span(frozen).last(6));});
    frozen[5]=std::numeric_limits<float>::quiet_NaN();
    reject([&]{pose.sample({},{},0,{local,{},frozen});});
    check(pose.revision()==revision && equal({.75f,.125f,0,.25f,.125f,1.25f,1.0625f}),
          "Rejected morph changed published weights");
    reject([&]{Rig(nodes,{},{{"missing",{line}}});});
    reject([&]{Rig(nodes,{},{{"repeat",{step,step}}},rest);});
    reject([&]{Rig(nodes,{},{{"short",{line}}},{{0,3,7},rest.rest});});
    reject([&]{Rig(nodes,{},{{"long",{line}}},{{0,8,7},rest.rest});});
    reject([&]{Rig(nodes,{},{{"empty",{line}}},{{0,0,7},rest.rest});});
    reject([&]{Rig(nodes,{},{{"head",{line}}},{{1,6,7},rest.rest});});
    reject([&]{Rig(nodes,{},{{"tail",{line}}},{{0,6,6},rest.rest});});
    reject([&]{Rig(nodes,{},{{"short order",{line}}},{rest.offsets,rest.rest,{0,1,2}});});
    reject([&]{Rig(nodes,{},{{"duplicate order",{line}}},{rest.offsets,rest.rest,{0,1,2,3,4,0,0}});});
    reject([&]{Rig(nodes,{},{{"crossed order",{line}}},{rest.offsets,rest.rest,{0,1,2,3,4,6,0}});});
    Rig ordered(nodes,{},{{"reordered",{line}}},{rest.offsets,rest.rest,{5,4,3,2,1,0,0}});
    Pose authored(ordered);
    check(authored.sample({0,1}) && std::ranges::equal(authored.weights(),
        std::array<float,7>{1,0,0,0,0,2,.75f}),"Checkpoint order changed authored playback slots");
    auto padded=line;
    padded.values[3].w=-.125f;
    reject([&]{Rig(nodes,{},{{"padding",{padded}}},rest);});
    auto huge=curve;
    huge.times[1]=20;
    huge.values[5].y=std::numeric_limits<float>::max();
    Rig overflow(nodes,{},{{"overflow",{huge}}},rest);
    reject([&]{overflow.validateMotion();});
    Pose unsafePose(overflow);
    reject([&]{unsafePose.sample({0,10});});
    check(std::ranges::equal(unsafePose.weights(),rest.rest),"Overflow changed resting weights");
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
    zeroScale();
    recovery();
    preflight();
    editablePose();
    malformed();
    morphPlayback();
    layeredPlayback();
    coupledPlayback();
    concurrency();
    std::cout << "Rig tests passed. 65,536 concurrent crossfades, no heap allocations and 65,536 levels of ancestry.\n";
    return 0;
} catch (const std::exception& e) {
    watching=false;
    std::cerr << e.what() << '\n';
    return 1;
}
