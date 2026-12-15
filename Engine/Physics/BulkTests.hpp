#pragma once

#include "TestWorld.hpp"

#include <iostream>

namespace bulk {

using namespace trial;

// Incrementally change a non-contiguous set of bodies on either side of
// the parallel cutover. Include a sensor pair every eight bodies and apply
// impulses both between and after membership commands. Scramble body IDs
// so Jolt array order differs from both request order and caller slots.
inline void compare(uint32_t workers) {
    constexpr uint32_t count=4097;
    const CosmicQuaternion identity{0,0,0,1},turn{0,0,.6f,.8f};
    std::vector<CosmicBody> bodies;
    std::vector<CosmicPhysicsCommand> input,later;
    std::vector<uint8_t> active(count);
    for (uint32_t i=0;i<count;++i) {
        const auto id=UINT64_MAX-uint64_t(i)*0x100000001ull;
        const auto x=i%8==1 ? i-1 : i;
        const CosmicVector3 at{float(x%128)*3,float(i/128)*3,0};
        auto body=i%2==1 ? ball(id,at,.25f) :
            box(id,at,{.5f,.5f,.5f},i%4==0 ? COSMIC_STATIC : COSMIC_KINEMATIC);
        body.flags=COSMIC_START_SUSPENDED;
        if (i%8==0) body.flags|=COSMIC_SENSOR;
        bodies.push_back(body);
    }
    auto cfg=settings(1);
    cfg.gravity={};
    cfg.maxPairs=count*8;
    cfg.maxConstraints=count*4;
    cfg.maxEvents=count*4;
    cfg.scratchBytes=20u<<20;
    World reference(bodies,cfg);
    cfg.workers=workers;
    World candidate(bodies,cfg);
    uint32_t live=0,transitions=0,phases=0;
    for (uint32_t repeat=0;repeat<3;++repeat)
    for (uint32_t size : {count,97u,2047u,2048u,2049u,4096u,count,0u}) {
        input.clear();
        later.clear();
        for (uint32_t j=0;j<size;++j) {
            const uint32_t index=(j*413+phases*197)%count;
            const auto& body=bodies[index];
            auto at=body.position;
            active[index]^=1;
            const bool add=active[index]!=0;
            if (add) ++live;
            else { --live; at.z=3; }
            input.push_back({index,uint32_t(add ? COSMIC_RESUME : COSMIC_SUSPEND),at,index%3 ? identity : turn});
            if (add && body.motion==COSMIC_DYNAMIC)
                (j%3 ? input : later).push_back({index,COSMIC_IMPULSE,{.125f,0,0},{}});
        }
        input.insert(input.end(),later.begin(),later.end());
        if (size>=2048) {
            const auto before=candidate.frame;
            const auto duplicate=input.front();
            input.push_back(duplicate);
            check(candidate.attempt(input)==COSMIC_PHYSICS_ARGUMENT &&
                  cosmic_physics_error_object()==bodies[duplicate.slot].object &&
                  cosmic_physics_error_command()==input.size()-1 &&
                  !std::memcmp(&before,&candidate.frame,sizeof(before)),
                  "Rejected bulk command changed the world or lost attribution");
            input.pop_back();
        }
        reference.advance(input);
        candidate.advance(input);
        check(candidate.frame.suspended==count-live && candidate.frame.membershipChanges==size &&
              reference.frame.active==candidate.frame.active && candidate.frame.stamp.tick==phases+1 &&
              !candidate.frame.scratchFallbacks && !candidate.frame.bufferFallbacks,"Bulk frame or scratch mismatch");
        check(!std::memcmp(reference.poses.data(),candidate.poses.data(),count*sizeof(CosmicBodyPose)),
              "Worker-dependent bulk pose");
        for (uint32_t i=0;i<count;++i)
            check(candidate.poses[i].object==bodies[i].object && candidate.poses[i].suspended==uint16_t(!active[i]),
                  "Lost membership or pose identity");
        check(reference.frame.events==candidate.frame.events &&
              (!candidate.frame.events || !std::memcmp(reference.events.data(),candidate.events.data(),
                    candidate.frame.events*sizeof(CosmicContact))),"Worker-dependent contact lifecycle");
        transitions+=candidate.frame.events;
        ++phases;
    }
    check(transitions>=count/8,"Bulk workload missed the sensor contacts");
    std::cout << "Matched all " << phases*count << " poses and " << transitions
              << " contact events at " << workers << " workers\n";
}

inline void sleepingSupport() {
    // The overlap search must see the old bounds of a departing floor
    // even when a large set of unrelated placements arrives simultaneously.
    const CosmicQuaternion identity{0,0,0,1};
    std::vector<CosmicBody> layout{box(1,{0,0,-1},{6,6,1}),ball(2,{0,0,1})};
    std::vector<CosmicPhysicsCommand> commands{{0,COSMIC_SUSPEND,{0,0,-9},identity}};
    for (uint32_t i=2;i<2050;++i) {
        auto body=box(i+1,{0,0,12},{.25f,.25f,.25f});
        body.flags=COSMIC_START_SUSPENDED;
        layout.push_back(body);
        commands.push_back({i,COSMIC_RESUME,{3*float(i),0,12},identity});
    }
    auto cfg=settings(4);
    cfg.scratchBytes=12u<<20;
    World fixture(layout,cfg);
    for (uint32_t i=0;i<180;++i) fixture.advance();
    check(!fixture.frame.active && !fixture.frame.events,"Body failed to sleep before support test");
    fixture.advance(commands);
    check(fixture.frame.membershipChanges==2049 && fixture.frame.suspended==1 && fixture.poses[1].active &&
          fixture.poses[1].linear.z<0 && fixture.frame.events==1 &&
          fixture.contacts()[0].transition==COSMIC_CONTACT_REMOVED,"A bulk change concealed a removed support");
    fixture.advance();
    check(!fixture.frame.events && !fixture.frame.bufferFallbacks && !fixture.frame.scratchFallbacks,
          "Bulk removal caused a repeated exit or a spill");
}

inline void run() {
    for (uint32_t workers : {2u,3u,4u,7u}) compare(workers);
    sleepingSupport();
}

} // namespace bulk
