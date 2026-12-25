#pragma once

#include "TestWorld.hpp"

#include <cmath>
#include <limits>
#include <numbers>
#include <sstream>

namespace trial::motion {

inline CosmicCapsuleMove move(CosmicVector3 position={0,.8f,0},CosmicVector3 velocity={0,-.08f,0}) {
    return {0,position,255,velocity,.30f,.50f,46,.30f,.26f,{0,1,0},0,0,0};
}

inline CosmicCapsuleResult test(World& world,const CosmicCapsuleMove& q) {
    CosmicCapsuleResult out{};
    ok(cosmic_physics_test_move(world.get(),world.frame.stamp,&q,&out));
    return out;
}

inline void close(float value,float expected,const char* label,float tolerance=.001f) {
    if (std::abs(value-expected)<=tolerance) return;
    std::ostringstream text;
    text << label << " expected " << expected << ", got " << value;
    throw std::runtime_error(text.str());
}

inline CosmicBody ground() { return box(23,{0,-.25f,0},{16,.25f,16}); }

inline void validation() {
    World world({ground()});
    auto* w=world.get();
    const auto id=world.frame.stamp;
    auto q=move();
    const auto stored=test(world,q);
    auto result=stored;
    auto rejects=[&](auto change) {
        auto wrong=q;
        change(wrong);
        check(cosmic_physics_test_move(w,id,&wrong,&result)==COSMIC_PHYSICS_ARGUMENT,
              "Invalid capsule move accepted");
        check(std::memcmp(&result,&stored,sizeof(result))==0,"Invalid move wrote the result");
    };
    constexpr auto inf=std::numeric_limits<float>::infinity();
    constexpr auto nan=std::numeric_limits<float>::quiet_NaN();
    rejects([](auto& v){v.position.x=100001;});
    rejects([](auto& v){v.velocity.y=inf;});
    rejects([](auto& v){v.velocity={0,800,800};});
    rejects([](auto& v){v.radius=.01f;});
    rejects([](auto& v){v.halfCylinderLength=nan;});
    rejects([](auto& v){v.stepUp=-.5f;});
    rejects([](auto& v){v.snapDown=11;});
    rejects([](auto& v){v.slopeDegrees=0;});
    rejects([](auto& v){v.slopeDegrees=90;});
    rejects([](auto& v){v.up={};});
    rejects([](auto& v){v.up={0,1,1};});
    rejects([](auto& v){v.includeDynamic=2;});
    rejects([](auto& v){v.maxHits=4097;});
    rejects([](auto& v){v.reserved=1;});
    check(cosmic_physics_test_move(w,id,nullptr,&result)==COSMIC_PHYSICS_ARGUMENT,"Null movement accepted");
    check(cosmic_physics_test_move(w,id,&q,nullptr)==COSMIC_PHYSICS_ARGUMENT,"Null movement result accepted");
    check(cosmic_physics_test_move(w,id,reinterpret_cast<CosmicCapsuleMove*>(&result),&result)==
          COSMIC_PHYSICS_ARGUMENT,"Aliased movement accepted");
    check(std::memcmp(&result,&stored,sizeof(result))==0,"Pointer check touched output");
    q.position.y=99999;
    q.velocity={0,900,0};
    check(cosmic_physics_test_move(w,id,&q,&result)==COSMIC_PHYSICS_FAILED,"Accepted out-of-range destination");
    world.advance();
    check(cosmic_physics_test_move(w,id,&q,&result)==COSMIC_PHYSICS_STALE,"Stale movement accepted");
    check(std::memcmp(&result,&stored,sizeof(result))==0,"Stale check touched output");
    check(test(world,move()).surface==23,"An invalid move poisoned play");
}

inline void movement() {
    auto deck=ground();
    deck.layer=3;
    auto trigger=box(7,{.8f,.75f,0},{.1f,1,1});
    trigger.flags=COSMIC_SENSOR;
    auto parked=box(8,{1,.75f,0},{.1f,1,1});
    parked.flags=COSMIC_START_SUSPENDED;
    auto loose=ball(11,{1.45f,.8f,0},.2f);
    World world({deck,box(6,{3,1,0},{1,1,5}),trigger,parked,loose});
    const auto before=world.poses;
    auto q=move();
    const auto still=test(world,q);
    check(still.support==COSMIC_FLOOR && still.surface==23 && !still.ceiling,"Floor or overhead state");
    close(still.position.y,.8f,"Floor height");
    close(still.normal.y,1,"Floor normal");
    close(still.point.y,0,"Floor point");
    close(still.surfaceVelocity.y,0,"Floor velocity");
    q.ignore=23;
    check(test(world,q).support==COSMIC_NO_SUPPORT,"Ignored floor");
    q.ignore=0;
    q.mask=7;
    check(test(world,q).support==COSMIC_NO_SUPPORT,"Masked floor");
    q.mask=8;
    check(test(world,q).support==COSMIC_FLOOR,"Selected floor");
    q.mask=255;
    q.velocity={5,-.08f,2};
    for (unsigned i=0;i<120;++i) {
        auto result=test(world,q);
        check(result.support==COSMIC_FLOOR && !result.ceiling,"Lost floor while sliding");
        q.position=result.position;
    }
    close(q.position.x,1.7f,"Side clearance",.006f);
    close(q.position.y,.8f,"Wall slide height",.006f);
    close(q.position.z,2,"Slide distance",.02f);
    q=move({0,.8f,0},{800,-.08f,0});
    auto fast=test(world,q);
    close(fast.position.x,1.7f,"Fast sweep",.008f);
    q.velocity={0,6,0};
    auto jump=test(world,q);
    check(jump.support==COSMIC_NO_SUPPORT && !jump.surface && !jump.ceiling,"Jump retained ground");
    close(jump.position.y,.85f,"First jump tick");
    ok(cosmic_physics_poses(world.get(),world.frame.stamp,world.poses.data(),uint32_t(world.poses.size())));
    check(!world.frame.stamp.tick && !std::memcmp(world.poses.data(),before.data(),before.size()*sizeof(CosmicBodyPose)),
          "Movement mutated a body");
    World roof({ground(),box(5,{0,2.1f,0},{3,.1f,2})});
    auto up=test(roof,move({0,1.19f,0},{0,8,0}));
    close(up.position.y,1.2f,"Ceiling height",.003f);
    check(up.ceiling && up.support!=COSMIC_FLOOR,"Missing overhead collision");
}

inline void slopes() {
    for (float angle : {24.0f,61.0f}) {
        const float turn=angle*(std::numbers::pi_v<float>/180);
        auto ramp=box(2,{.25f*std::sin(turn),-.25f*std::cos(turn),0},{6,.25f,2});
        ramp.rotation={0,0,std::sin(turn*.5f),std::cos(turn*.5f)};
        World world({ramp});
        auto q=move({0,.5f+.3f/std::cos(turn),0},{0,-.08f,0});
        q.stepUp=0;
        auto at=test(world,q);
        check(at.surface==2 && !at.ceiling,"Slope contact missing");
        close(at.normal.y,std::cos(turn),"Slope normal",.002f);
        const bool gentle=angle<40;
        check(at.support==uint32_t(gentle?COSMIC_FLOOR:COSMIC_STEEP),"Incorrect slope classification");
        q.velocity.x=3;
        const float start=q.position.y;
        for (int i=0;i<80;i++) q.position=test(world,q).position;
        check(gentle ? q.position.y>start+.4f : q.position.y<=start+.005f,"Incorrect slope response");
    }
}

inline void stairs() {
    auto riser=box(14,{1.5f,.105f,0},{1.0f,.105f,1});
    World w({ground(),riser,box(15,{3.5f,.21f,0},{1,.21f,1})});
    auto q=move({-.5f,.8f,0},{3,-.08f,0});
    for (int i=0;i<160;i++) q.position=test(w,q).position;
    check(q.position.x>3,"Could not ascend two steps");
    close(q.position.y,1.22f,"Top step height",.006f);
    q.velocity.x=-3;
    for (unsigned i=0;i<160;i++) q.position=test(w,q).position;
    check(q.position.x<0,"Could not descend stairs");
    close(q.position.y,.8f,"Bottom step height",.006f);
    // A rounded edge can launch the capsule a few millimetres above a
    // tread during fast motion. There is still support within snap range.
    for (float velocity : {1.5f,3.0f,5.0f,7.0f,10.0f}) {
        auto fast=move({-.5f,.8f,0},{velocity,-.08f,0});
        const int steps=int(480/velocity);
        for (int direction : {1,-1}) {
            fast.velocity.x=direction==1 ? velocity : -velocity;
            for (int i=0;i<steps;i++) {
                auto result=test(w,fast);
                check(result.support!=COSMIC_NO_SUPPORT,"Character left the staircase");
                fast.position=result.position;
            }
            close(fast.position.y,direction==1 ? 1.22f : .8f,"Fast steps",.002f);
        }
    }
    auto tall=box(3,{2,.4f,0},{1,.4f,1});
    World blocked({ground(),tall});
    q=move({0,.8f,0},{3,-.08f,0});
    for (unsigned i=0;i<80;++i) q.position=test(blocked,q).position;
    close(q.position.x,.7f,"Tall step rejection",.007f);
    close(q.position.y,.8f,"Tall step height",.007f);
}

inline void edges() {
    // At the end of the upper walkway, only the small drop should snap.
    for (float drop:{.14f,.70f}) {
        auto top=box(101,{-2,-.12f,0},{2,.12f,2});
        World w({top,box(103,{2,-drop-.12f,0},{2,.12f,2})});
        auto q=move({-.8f,.8f,0},{4,-.08f,0});
        for (int i=0;i<60;i++) q.position=test(w,q).position;
        auto at=test(w,q);
        if (drop<.2f) {
            check(at.support==COSMIC_FLOOR && at.surface==103,"Small drop failed");
            close(at.position.y,.8f-drop,"Small drop",.002f);
        } else {
            check(at.support==COSMIC_NO_SUPPORT && at.position.y>.38f,"Large gap incorrectly snapped");
        }
    }
    // A vertical velocity takes precedence over floor snap even if the
    // new position would still be close enough to return to the floor.
    World ledge({ground()});
    auto up=move({0,.8f,0},{5,1.2f,0});
    auto result=test(ledge,up);
    check(result.support==COSMIC_NO_SUPPORT && result.position.y>.809f,"Snapped a short jump");
    // Prevent walking through a riser when a low ceiling blocks the step.
    World duct({ground(),box(2,{1.5f,.105f,0},{1,.105f,1}),box(3,{0,1.70f,0},{3,.05f,2})});
    auto q=move({-.5f,.8f,0},{3,-.08f,0});
    for (int i=0;i<90;i++) q.position=test(duct,q).position;
    check(q.position.x<.4f && q.position.y<.86f,"Climbed through low ceiling");
}

inline void platform() {
    auto platform=box(59,{0,-.25f,0},{6,.25f,6},COSMIC_KINEMATIC);
    World w({platform});
    w.command(0,COSMIC_KINEMATIC_TARGET,{.025f,-.25f,0},{0,0,0,1});
    auto result=test(w,move());
    check(result.surface==59 && result.support==COSMIC_FLOOR,"Moving support missing");
    close(result.surfaceVelocity.x,3,"Platform velocity");
    close(result.position.x,0,"Platform carry must be explicit");
    auto carried=move();
    carried.velocity.x+=result.surfaceVelocity.x;
    const auto at=test(w,carried);
    close(at.position.x,.025f,"Platform carry");
    check(at.support==COSMIC_FLOOR && at.surface==59,"Lost support while riding the platform");
    w.advance();
    close(test(w,move()).surfaceVelocity.x,0,"Platform stop");
    w.command(0,COSMIC_SUSPEND,{0,-.25f,0},{0,0,0,1});
    check(test(w,move()).support==COSMIC_NO_SUPPORT,"Suspended platform blocks movement");
    w.command(0,COSMIC_RESUME,{0,-.25f,0},{0,0,0,1});
    check(test(w,move()).surface==59,"Resumed platform missing");
}

inline void orientation() {
    auto wall=box(101,{-.25f,0,0},{.25f,8,8});
    auto roof=box(102,{2.1f,0,0},{.1f,8,8});
    World room({wall,roof});
    auto q=move({.8f,0,0},{-.08f,2,0});
    q.up={1,0,0};
    const auto at=test(room,q);
    check(at.support==COSMIC_FLOOR && at.surface==101 && !at.ceiling,"Sideways support");
    close(at.normal.x,1,"Sideways normal");
    close(at.position.x,.8f,"Sideways height");
    q.position={1.19f,0,0};
    q.velocity={8,0,0};
    const auto jump=test(room,q);
    close(jump.position.x,1.2f,"Sideways ceiling height",.003f);
    check(jump.ceiling && jump.support!=COSMIC_FLOOR,"Sideways overhead contact");
    World inverted({ground()});
    q=move({0,-1.3f,0},{0,.08f,0});
    q.up={0,-1,0};
    check(test(inverted,q).support==COSMIC_FLOOR,"Inverted support");
}

inline void dynamic() {
    auto crate=box(5,{.65f,.8f,0},{.25f,.6f,.5f},COSMIC_DYNAMIC);
    auto cfg=settings();
    cfg.gravity={};
    World world({ground(),crate},cfg);
    auto q=move({0,.8f,0},{24,-.08f,0});
    q.stepUp=0;
    check(test(world,q).position.x>.18f,"Static-only mode saw a dynamic crate");
    q.includeDynamic=1;
    const auto at=test(world,q);
    check(at.position.x<.12f && at.dynamicBody==5 && at.dynamicNormal.x<-.99f &&
          !at.dynamicSupport && at.closingSpeed>23.9f,"Blocking crate contact");
    close(at.dynamicPoint.x,.4f,"Crate application point",.003f);
    for (unsigned i=0;i<128;++i) test(world,q);
    world.advance();
    close(world.poses[1].linear.x,0,"Queries accelerated a crate");
    close(world.poses[1].position.x,.65f,"Queries moved a crate");
    check(!world.frame.scratchFallbacks && !world.frame.bufferFallbacks,"Prediction heap fallback");
    world.command(1,COSMIC_IMPULSE_AT,{1,0,0},{at.dynamicPoint.x,at.dynamicPoint.y,.2f,0});
    close(world.poses[1].linear.x,1,"Explicit crate response",.005f);
    check(world.poses[1].angular.y>.01f,"Lost impulse lever arm");
    auto platform=box(45,{0,-.25f,0},{4,.25f,4},COSMIC_DYNAMIC);
    platform.linear={0,0,1.25f};
    World riding({platform},cfg);
    q=move();
    q.includeDynamic=1;
    auto supported=test(riding,q);
    check(supported.surface==45 && supported.dynamicSupport && supported.support==COSMIC_FLOOR,
          "Dynamic platform missing");
    close(supported.surfaceVelocity.z,1.25f,"Dynamic platform velocity");
}

inline void capacity() {
    std::vector<CosmicBody> pads;
    for (uint32_t n=1;n<=65;++n) { auto body=ground(); body.object=n; pads.push_back(body); }
    World world(pads);
    auto q=move();
    check(test(world,q).support==COSMIC_FLOOR,"Default query truncated a dense contact set");
    q.maxHits=64;
    CosmicCapsuleResult out{};
    out.surface=72;
    check(cosmic_physics_test_move(world.get(),world.frame.stamp,&q,&out)==COSMIC_PHYSICS_CAPACITY &&
          out.surface==72,"Truncated character query accepted");
    CosmicPhysicsBudgetInfo failure{};
    cosmic_physics_error_budget(&failure);
    check(failure.exhausted==COSMIC_BUDGET_CHARACTER_HITS && failure.capacity==64 && failure.required==65 &&
          !failure.tick && !failure.terminal,"Character exhaustion was indistinguishable from a failed world");
    q.ignore=3;
    check(test(world,q).support==COSMIC_FLOOR,"Character capacity bound");
    q.mask=0;
    check(test(world,q).support==COSMIC_NO_SUPPORT,"Query failed after saturation");

    // Leaving an edge triggers a separate downward sweep. These boxes
    // intersect its AABB at a corner but the capsule misses all of them.
    std::vector<CosmicBody> scatter{box(1,{-1,-.25f,0},{1,.25f,1})};
    for (uint32_t n=2;n<=260;++n)
        scatter.push_back(box(n,{.77f,-2,.27f},{.03f,.03f,.03f}));
    World edge(scatter);
    auto drop=move({-.1f,.8f,0},{72,-.08f,0});
    drop.snapDown=3;
    drop.maxHits=4;
    check(test(edge,drop).support==COSMIC_NO_SUPPORT,"Broad-phase candidates saturated the snap");

    // Tiles cover each step in 4 cm squares. Hundreds of possible blockers
    // fit inside the character's AABB at once.
    std::vector<CosmicBody> tiles{ground()};
    for (int i=0;i<70;++i)
        for (int j=-12;j<12;++j)
            tiles.push_back(box(uint64_t(100+i*24+j),{.52f+.04f*i,i<35?.1f:.3f,.04f*j+.02f},{.02f,.1f,.02f}));
    World stairs(tiles);
    auto climb=move({-.5f,.8f,0},{3,-.08f,0});
    climb.maxHits=512;
    for (int n=0;n<124;++n) climb.position=test(stairs,climb).position;
    check(climb.position.x>2.25f,"Stuck on a tiled stair");
    close(climb.position.y,1.2f,"Tiled stair height",.013f);
}

inline void run() {
    validation();
    movement();
    slopes();
    stairs();
    edges();
    platform();
    orientation();
    dynamic();
    capacity();
}
} // namespace trial::motion
