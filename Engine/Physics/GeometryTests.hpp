#pragma once

#include "TestWorld.hpp"

#include <cmath>

namespace trial {

inline void geometry() {
    const CosmicQuaternion identity{0,0,0,1};
    auto fail=[](const CosmicBody& body) {
        const auto config=settings();
        CosmicPhysics* result{};
        CosmicPhysicsFrame frame{};
        check(cosmic_physics_open(&config,&body,1,&result,&frame)==COSMIC_PHYSICS_ARGUMENT &&
              !result && cosmic_physics_error_object()==body.object,"Bad collision geometry accepted or unattributed");
    };
    CosmicVector3 vertices[]{{-6,-3,0},{0,-3,0},{0,3,0},{-6,3,0},{1,-3,0},{7,-3,0},{7,3,0},{1,3,0}};
    uint32_t indices[]{0,1,2,0,2,3,4,5,6,4,6,7};
    CosmicColliderPart mesh{COSMIC_TRIANGLE_MESH,{},{},identity,8,12};
    CosmicBodyGeometry groundData{&mesh,vertices,indices,nullptr,1,8,12,0};
    auto ground=box(101,{},{});
    ground.geometry=&groundData;
    ground.shape=COSMIC_TRIANGLE_MESH;

    CosmicColliderPart parts[]{
        {COSMIC_BOX,{1,.7f,.25f},{0,0,.5f},identity,0,0},
        {COSMIC_SPHERE,{.3f,0,0},{-1,-.7f,0},identity,0,0},
        {COSMIC_SPHERE,{.3f,0,0},{-1,.7f,0},identity,0,0},
        {COSMIC_SPHERE,{.3f,0,0},{1,-.7f,0},identity,0,0},
        {COSMIC_SPHERE,{.3f,0,0},{1,.7f,0},identity,0,0}};
    CosmicBodyGeometry carData{parts,nullptr,nullptr,nullptr,5,0,0,0};
    auto vehicle=box(83,{-3,0,1},{},COSMIC_DYNAMIC);
    vehicle.mass=1400;
    vehicle.shape=COSMIC_COMPOUND;
    vehicle.geometry=&carData;

    CosmicVector3 points[]{{-.4f,-.4f,0},{.4f,-.4f,0},{.4f,.4f,0},{-.4f,.4f,0},{0,0,.6f}};
    CosmicColliderPart hull{COSMIC_CONVEX_HULL,{},{},identity,5,0};
    CosmicBodyGeometry hullData{&hull,points,nullptr,nullptr,1,5,0,0};
    auto pyramid=box(9,{3,0,1},{},COSMIC_DYNAMIC);
    pyramid.shape=COSMIC_CONVEX_HULL;
    pyramid.geometry=&hullData;
    for (auto workers:{1u,4u}) {
        World world({vehicle,pyramid,ground},settings(workers));
        const auto down=[&](float x,float y){ return world.cast({{x,y,5},{0,0,-10},0,255,1}); };
        check(!down(.5f,0).object && down(6,0).object==101 && down(-4.2f,.7f).object==83 &&
              down(3,0).object==9,"Mesh gap, hull or wheel ray missed");
        for (int tick=0;tick<240;++tick) world.advance();
        check(std::abs(world.poses[0].position.z-.3f)<.015f &&
              std::abs(world.poses[1].position.z)<.02f,"Chassis or hull did not settle on the collision mesh");
        check(!world.frame.bufferFallbacks,"Compound collision exhausted step storage");

        auto sensor=box(311,vehicle.position,{2,2,2});
        sensor.flags=COSMIC_SENSOR;
        World events({vehicle,sensor},settings(workers));
        events.advance();
        check(events.frame.events==1 && events.events[0].transition==COSMIC_CONTACT_ADDED,
              "Overlapping parts published duplicate entries");
        events.command(0,COSMIC_SUSPEND,{},identity);
        check(events.frame.events==1 && events.events[0].transition==COSMIC_CONTACT_REMOVED,
              "Suspending a compound lost the single final exit");
    }
    CosmicColliderPart offset{COSMIC_CAPSULE,{.2f,.8f,0},{0,2,0},{0,0,.70710678f,.70710678f},0,0};
    CosmicBodyGeometry detail{&offset,nullptr,nullptr,nullptr,1,0,0,0};
    auto shaft=vehicle;
    shaft.geometry=&detail;
    shaft.position={};
    World driven({shaft});
    offset.position={}; // opening the world copied the shape
    check(driven.cast({{.7f,2,1},{0,0,-2},0,255,0}).object==83 &&
          !driven.cast({{0,0,1},{0,0,-2},0,255,0}).object,"Local pose, rotation or owned storage lost");
    driven.command(0,COSMIC_DRIVE_KINEMATIC,{.1f,0,0},{0,0,.04997917f,.99875026f});
    check(std::abs(driven.poses[0].position.x-.1f)<.001f,"Offset drive steered the centre of mass as the origin");

    offset.rotation={};
    fail(shaft);
    indices[2]=16;
    fail(ground);
    indices[2]=1;
    fail(ground);
    indices[2]=2;
    ground.motion=COSMIC_DYNAMIC;
    ground.mass=1;
    fail(ground);
    points[4].z=0;
    fail(pyramid);
    carData.partCount=0;
    fail(vehicle);
    vehicle.geometry=nullptr;
    fail(vehicle);
}

inline void articulated() {
    const CosmicQuaternion identity{0,0,0,1};
    CosmicJoint joint{0,COSMIC_HINGE,0,{-1,0,0},{0,0,1},-.25f,.75f,.01f,0};
    CosmicBodyGeometry data{nullptr,nullptr,nullptr,&joint,0,0,0,1};
    auto door=box(101,{1,0,0},{1,.1f,1},COSMIC_DYNAMIC);
    door.geometry=&data;
    door.angular={0,0,3};
    door.linear={0,3,0};
    door.flags=COSMIC_NO_SLEEP;
    World hinged({door});
    const auto checkSwing=[](const CosmicBodyPose& pose) {
        const auto angle=2*std::atan2(pose.rotation.z,pose.rotation.w);
        check(std::abs(pose.position.x-std::cos(angle))<.025f &&
              std::abs(pose.position.y-std::sin(angle))<.025f &&
              std::abs(pose.position.z)<.025f,"World hinge drifted from its local anchor");
        check(angle>=-.28f && angle<=.78f,"Hinge crossed its limit");
        return angle;
    };
    float peak=0;
    for (int tick=0;tick<17;++tick) {
        hinged.advance();
        peak=std::max(peak,checkSwing(hinged.poses[0]));
    }
    auto prior=hinged.poses[0];
    auto saved=door;
    saved.referencePosition=door.position;
    saved.referenceRotation=door.rotation;
    saved.position=prior.position;
    saved.rotation=prior.rotation;
    saved.linear=prior.linear;
    saved.angular=prior.angular;
    World resumed({saved});
    for (int tick=0;tick<120;++tick) {
        hinged.advance();
        resumed.advance();
        peak=std::max(peak,checkSwing(hinged.poses[0]));
        checkSwing(resumed.poses[0]);
    }
    check(peak>.70f,"Hinge failed to swing");
    auto owner=box(900,{0,0,2},{.2f,.2f,.2f},COSMIC_DYNAMIC);
    owner.geometry=&data;
    owner.linear={4,0,0};
    joint={0,COSMIC_SLIDER,0,{},{1,0,0},-.2f,.4f,0,0};
    World sliding({owner});
    for (int i=0;i<48;++i) sliding.advance();
    check(std::abs(sliding.poses[0].position.z-2)<.01f &&
          sliding.poses[0].position.x>.25f && sliding.poses[0].position.x<.42f,
          "Slider ignored axis or limits");
    owner.linear={};
    auto platform=box(100,owner.position,{1,1,1},COSMIC_KINEMATIC);
    for (const auto kind:{COSMIC_POINT,COSMIC_FIXED}) {
        joint={100,uint32_t(kind),0,{},{},0,0,0,0};
        World attached({owner,platform});
        for (int tick=1;tick<=40;++tick) {
            attached.command(1,COSMIC_KINEMATIC_TARGET,{.01f*float(tick),0,2},identity);
            check(!attached.frame.events,"Connected collision filtering failed");
        }
        check(std::abs(attached.poses[0].position.x-.4f)<.025f &&
              std::abs(attached.poses[0].position.z-2)<.01f,"Connected body lost its local joint frame");
        attached.command(1,COSMIC_SUSPEND,{},identity);
        for (int i=0;i<20;++i) attached.advance();
        const auto here=attached.poses[0].position;
        check(here.z<1.9f,"Suspended parent continued pulling on joint");
        attached.command(1,COSMIC_RESUME,here,identity);
        for (int i=0;i<20;++i) attached.advance();
        check(std::abs(attached.poses[0].position.z-here.z)<.025f,"Resumed parent lost its joint");
    }
    for (auto invalid:{owner.object,uint64_t(11)}) {
        joint.other=invalid;
        auto config=settings();
        CosmicPhysics* result{};
        CosmicPhysicsFrame frame{};
        check(cosmic_physics_open(&config,&owner,1,&result,&frame)==COSMIC_PHYSICS_ARGUMENT &&
              !result && cosmic_physics_error_object()==owner.object,"Missing joint reference was not rejected");
    }
}

} // namespace trial
