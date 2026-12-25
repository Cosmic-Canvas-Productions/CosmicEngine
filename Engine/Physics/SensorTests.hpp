#pragma once

#include "TestWorld.hpp"

#include <cmath>

namespace trial {

inline void sensorSweeps() {
    constexpr uint32_t swept=COSMIC_SENSOR|COSMIC_CONTINUOUS;
    constexpr CosmicQuaternion identity{0,0,0,1};
    auto gate=box(101,{},{2,2,.02f});
    gate.flags=swept;
    auto shot=ball(21,{0,0,-2},.1f);
    shot.linear.z=480;
    auto passage=[](World& sample) {
        const auto& enter=sample.contacts()[0];
        const auto& exit=sample.contacts()[1];
        check(sample.frame.events==2 && enter.sensor && exit.sensor &&
              enter.first==21 && enter.second==101 && exit.first==21 && exit.second==101 &&
              enter.transition==COSMIC_CONTACT_ADDED && exit.transition==COSMIC_CONTACT_REMOVED,
              "Missed a complete trigger crossing or duplicated a transition");
    };
    auto cfg=settings();
    cfg.gravity={};
    for (auto workers:{1u,3u})
        for (auto steps:{1u,4u}) {
            cfg.workers=workers;
            cfg.steps=steps;
            World sample({gate,shot},cfg);
            sample.advance();
            passage(sample);
            const auto& entry=sample.contacts()[0];
            check(entry.normal.z>.99f && std::abs(entry.point.z+.02f)<.003f &&
                  std::abs(sample.poses[1].position.z-2)<.0001f && sample.poses[1].linear.z==480,
                  "Sensor changed momentum or contact point");
            sample.advance();
            check(!sample.frame.events,"A complete passage leaked to another tick");
        }
    cfg.steps=1;
    auto discrete=gate;
    discrete.flags=COSMIC_SENSOR;
    auto fast=shot;
    fast.flags=COSMIC_CONTINUOUS;
    World legacy({discrete,fast},cfg);
    legacy.advance();
    check(!legacy.frame.events,"Implicitly opted a discrete sensor into swept reports");
    auto muted=gate;
    muted.mask=0;
    World filtered({muted,shot},cfg);
    filtered.advance();
    check(!filtered.frame.events,"A trigger ignored its layer mask");

    auto moving=gate;
    moving.position.z=2;
    moving.motion=COSMIC_KINEMATIC;
    World opposing({moving,shot},cfg);
    opposing.command(0,COSMIC_KINEMATIC_TARGET,{0,0,-2},identity);
    passage(opposing);
    check(std::abs(opposing.contacts()[0].point.z-.04f)<.004f,"Lost target travel in relative sweep");
    moving.motion=COSMIC_DYNAMIC;
    moving.mass=1;
    moving.linear.z=-480;
    auto stationary=shot;
    stationary.position.z=0;
    stationary.linear={};
    stationary.motion=COSMIC_STATIC;
    stationary.mass=0;
    World scanning({moving,stationary},cfg);
    scanning.advance();
    passage(scanning);
    check(scanning.poses[0].linear.z==-480,"Dynamic sensor hit a solid as a wall");
    auto second=shot;
    second.flags=swept;
    World both({moving,second},cfg);
    both.advance();
    passage(both);

    auto carried=stationary;
    carried.position.z=-1;
    carried.motion=COSMIC_KINEMATIC;
    World membership({gate,carried},cfg);
    membership.command(1,COSMIC_KINEMATIC_TARGET,{0,0,0},identity);
    check(membership.frame.events==1 && membership.contacts()[0].transition==COSMIC_CONTACT_ADDED,
          "Did not enter a sensor at the end of the move");
    membership.advance();
    check(!membership.frame.events,"Persistent overlap duplicated");
    membership.command(1,COSMIC_SUSPEND,{0,0,-2},identity);
    check(membership.frame.events==1 && membership.contacts()[0].transition==COSMIC_CONTACT_REMOVED,
          "Suspending a body lost a trigger exit");
    membership.command(1,COSMIC_RESUME,{0,0,2},identity);
    check(!membership.frame.events,"Resume incorrectly swept the teleport");
    membership.command(1,COSMIC_KINEMATIC_TARGET,{0,0,-2},identity);
    passage(membership);

    CosmicVector3 vertices[]{{-2,-2,0},{2,-2,0},{2,2,0},{-2,2,0}};
    uint32_t indices[]{0,1,2,0,2,3};
    CosmicColliderPart mesh{COSMIC_TRIANGLE_MESH,{},{},identity,4,6};
    CosmicBodyGeometry data{&mesh,vertices,indices,nullptr,1,4,6,0};
    auto surface=gate;
    surface.geometry=&data;
    surface.shape=COSMIC_TRIANGLE_MESH;
    surface.size={};
    World meshGate({surface,shot},cfg);
    meshGate.advance();
    passage(meshGate);

    cfg.maxEvents=1;
    World overrun({gate,shot},cfg);
    check(overrun.attempt({})==COSMIC_PHYSICS_CAPACITY && !overrun.frame.stamp.tick,
          "Partial sensor passage escaped");
    CosmicPhysicsBudgetInfo pressure{};
    cosmic_physics_error_budget(&pressure);
    check(pressure.exhausted==COSMIC_BUDGET_RAW_EVENTS && pressure.capacity==1 && pressure.required==2 &&
          pressure.terminal && pressure.tick==1,"Unknown trigger overflow");
}

} // namespace trial
