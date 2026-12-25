#include "TestWorld.hpp"
#include "QueryTests.hpp"
#include "MotionTests.hpp"
#include "BulkTests.hpp"
#include "GeometryTests.hpp"
#include "SensorTests.hpp"

#include <barrier>
#include <cmath>
#include <future>
#include <iostream>
#include <limits>
#include <set>
#include <tuple>
#include <string_view>

namespace {

using namespace trial;

bool near(float a, float b, float tolerance = 0.0001f) { return std::abs(a-b) <= tolerance; }
constexpr auto invalid = std::numeric_limits<float>::quiet_NaN();

void validation() {
    auto cfg = settings();
    auto body = ball(10,{0,0,10});
    auto badBody = [&](auto edit) {
        auto b = body;
        edit(b);
        CosmicPhysics* result{};
        CosmicPhysicsFrame frame{};
        check(cosmic_physics_open(&cfg,&b,1,&result,&frame) == COSMIC_PHYSICS_ARGUMENT &&
              !result && cosmic_physics_error()[0],"Invalid body accepted");
    };
    badBody([](auto& b) { b.object = 0; });
    badBody([](auto& b) { b.reserved = 1; });
    badBody([](auto& b) { b.size.x = -1; });
    badBody([](auto& b) { b.size.z = 1; });
    badBody([](auto& b) { b.shape = 999; });
    badBody([](auto& b) { b.shape = COSMIC_BOX; });
    badBody([](auto& b) { b.shape = COSMIC_CAPSULE; });
    badBody([](auto& b) { b.motion = 3; });
    badBody([](auto& b) { b.rotation.w = 0; });
    badBody([](auto& b) { b.rotation.y = invalid; });
    badBody([](auto& b) { b.mass = 0; });
    badBody([](auto& b) { b.gravityFactor = invalid; });
    badBody([](auto& b) { b.position.x = invalid; });
    badBody([](auto& b) { b.linear.z = invalid; });
    badBody([](auto& b) { b.angular.z = 201; });
    badBody([](auto& b) { b.flags=COSMIC_LOCK_ROTATION; b.angular.y=1e-26f; });
    badBody([](auto& b) { b.motion=COSMIC_KINEMATIC; b.mass=0; b.linear.x=-1e-26f; });
    badBody([](auto& b) { b.motion=COSMIC_STATIC; b.mass=0; b.angular.z=1e-35f; });
    badBody([](auto& b) { b.linear={.01f,1000,0}; });
    badBody([](auto& b) { b.angular={120,1e-26f,-160}; });
    badBody([](auto& b) { b.friction = -1; });
    badBody([](auto& b) { b.linearDamping = invalid; });
    badBody([](auto& b) { b.angularDamping = -1; });
    badBody([](auto& b) { b.restitution = 1.01f; });
    badBody([](auto& b) { b.flags = 32; });
    badBody([](auto& b) { b.flags = COSMIC_START_SUSPENDED; b.linear.y = 1; });
    badBody([](auto& b) { b.flags = COSMIC_START_SUSPENDED; b.angular.x = 2; });
    badBody([](auto& b) { b.motion=COSMIC_STATIC; b.mass=0; b.flags=COSMIC_CONTINUOUS; });
    badBody([](auto& b) { b.flags = COSMIC_LOCK_ROTATION; b.angular.y = 1; });
    badBody([](auto& b) { b.layer = 32; });
    auto badConfig = [&](auto edit) {
        auto s = cfg;
        edit(s);
        CosmicPhysics* result{};
        CosmicPhysicsFrame frame{};
        check(cosmic_physics_open(&s,&body,1,&result,&frame) == COSMIC_PHYSICS_ARGUMENT && !result,
              "Invalid configuration accepted");
    };
    badConfig([](auto& s) { s.version = 0; });
    badConfig([](auto& s) { s.reserved = 1; });
    badConfig([](auto& s) { s.maxEvents = 0; });
    badConfig([](auto& s) { s.maxPairs = 0; });
    badConfig([](auto& s) { s.maxConstraints = 0; });
    badConfig([](auto& s) { s.workers = 0; });
    badConfig([](auto& s) { s.workers = 17; });
    badConfig([](auto& s) { s.scratchBytes = UINT32_MAX; });
    badConfig([](auto& s) { s.deltaSeconds = invalid; });
    badConfig([](auto& s) { s.steps = 0; });
    badConfig([](auto& s) { s.gravity.z = invalid; });
    CosmicPhysics* result{};
    CosmicPhysicsFrame frame{};
    CosmicBody duplicate[]{body,body};
    check(cosmic_physics_open(&cfg,duplicate,2,&result,&frame) == COSMIC_PHYSICS_ARGUMENT && !result &&
          std::strstr(cosmic_physics_error(),"Object 10"),"Duplicate accepted");
    check(cosmic_physics_error_object()==10 && cosmic_physics_error_command()==UINT32_MAX,
          "Missing failing body identity");
    check(cosmic_physics_open(&cfg,duplicate,UINT32_MAX,&result,&frame)==COSMIC_PHYSICS_CAPACITY,"Body count wrap");
    CosmicPhysicsBudgetInfo budget{};
    cosmic_physics_error_budget(&budget);
    check(budget.exhausted==COSMIC_BUDGET_BODIES && budget.capacity==65536 && budget.required==UINT32_MAX &&
          budget.tick==0 && !budget.terminal && !result,"Unknown body reserve limit");
    check(cosmic_physics_open(&cfg,nullptr,1,&result,&frame) == COSMIC_PHYSICS_ARGUMENT,"Missing array accepted");
    check(cosmic_physics_contacts(nullptr,{},nullptr,0) == COSMIC_PHYSICS_ARGUMENT,"Null world accepted");
    World empty({});
    empty.advance();
    check(!empty.frame.bodies && !empty.frame.active && empty.frame.stamp.tick == 1,"Empty world");
    World active({body});
    check(cosmic_physics_poses(active.get(),empty.frame.stamp,nullptr,0) == COSMIC_PHYSICS_STALE,"Foreign stamp");
    CosmicRayHit hit{};
    CosmicRay ray{};
    check(cosmic_physics_ray(active.get(),active.frame.stamp,&ray,&hit) == COSMIC_PHYSICS_ARGUMENT,"Null segment");
    ray.displacement.z = -1;
    ray.origin.x = invalid;
    check(cosmic_physics_ray(active.get(),active.frame.stamp,&ray,&hit) == COSMIC_PHYSICS_ARGUMENT,"Invalid segment");
    std::array<CosmicPhysicsCommand,2> edits{{{0,COSMIC_IMPULSE,{50,0,0},{}},{}}};
    for (auto item : {CosmicPhysicsCommand{1,COSMIC_FORCE,{},{0,0,0,1}},
                      CosmicPhysicsCommand{0,COSMIC_IMPULSE,{invalid,0,0},{}},
                      CosmicPhysicsCommand{0,COSMIC_KINEMATIC_TARGET,{},{0,0,0,1}},
                      CosmicPhysicsCommand{0,COSMIC_LINEAR_VELOCITY,{1001,0,0},{}},
                      CosmicPhysicsCommand{0,COSMIC_LINEAR_VELOCITY,{-600,800,-1e-26f},{}},
                      CosmicPhysicsCommand{0,COSMIC_ANGULAR_VELOCITY,{.01f,0,-200},{}},
                      CosmicPhysicsCommand{0,999,{},{}}}) {
        edits[1] = item;
        check(active.attempt(edits) == COSMIC_PHYSICS_ARGUMENT && !active.frame.stamp.tick,"Invalid command accepted");
        check(cosmic_physics_error_command()==1 && cosmic_physics_error_object()==(item.slot==0 ? 10u : 0u),
              "Incorrect command failure index");
    }
    check(std::async(std::launch::async,[] {
        return cosmic_physics_error_command()==UINT32_MAX && !cosmic_physics_error_object();
    }).get() && cosmic_physics_error_command()==1,"Shared error state");
    active.advance();
    check(cosmic_physics_error_command()==UINT32_MAX && !cosmic_physics_error_object(),"Stale error state");
    check(active.poses[0].linear.x == 0,"Bad batch applied its first impulse");
    check(cosmic_physics_step(active.get(),active.frame.stamp,nullptr,1,active.poses.data(),1,&frame)
          == COSMIC_PHYSICS_ARGUMENT,"Null commands accepted");
    std::cout << "Checked creation limits, invalid numeric data, batch atomicity, empty and stale worlds.\n";
}

void restingAccuracy() {
    // At the solver's default slop a 25 cm sphere released from 2 m
    // stopped 20 mm inside the floor. Check actual resting poses, with
    // and without continuous collision and with a substepped clock.
    float maximum{},hover{};
    int samples = 0;
    bool sleeping = true;
    for (uint32_t substeps : {1u,2u,4u}) {
        auto cfg = settings();
        cfg.steps = substeps;
        std::vector<CosmicBody> bodies{box(1,{0,0,-0.1f},{75,75,0.1f})};
        std::vector<float> target{0};
        for (auto shape : {COSMIC_SPHERE,COSMIC_BOX,COSMIC_CAPSULE})
            for (float size : {0.01f,0.05f,0.25f,0.5f})
                for (bool continuous : {false,true}) {
                    auto b = ball(bodies.size()+1,{float(bodies.size())*2-24,0,2},size);
                    if (shape==COSMIC_BOX) b = box(b.object,b.position,{size,size,size},COSMIC_DYNAMIC);
                    if (shape==COSMIC_CAPSULE) {
                        b.shape = COSMIC_CAPSULE;
                        b.size.y = size; // Lie it flat, along Y.
                    }
                    if (continuous) b.flags = COSMIC_CONTINUOUS;
                    b.linearDamping = b.angularDamping = 0.05f;
                    bodies.push_back(b);
                    target.push_back(size);
                }
        World scene(bodies,cfg);
        for (int tick=0; tick<600; ++tick) scene.advance();
        for (size_t i=1; i<bodies.size(); ++i) {
            const auto& pose = scene.poses[i];
            const float depth = target[i]-pose.position.z;
            check(std::isfinite(depth),"Invalid resting height");
            maximum = std::max(maximum,depth);
            hover = std::max(hover,-depth);
            sleeping &= !pose.active;
            if (pose.active || std::abs(depth)>=0.0015f)
                std::cout << "Rest shape=" << bodies[i].shape << " size=" << target[i]
                          << " ccd=" << bodies[i].flags << " steps=" << substeps << " depth=" << depth
                          << " active=" << pose.active << '\n';
            ++samples;
        }
    }
    std::cout << "Grounded " << samples << " bodies, max depth=" << maximum << " m, hover=" << hover << " m.\n";
    check(sleeping && maximum<0.0015f && hover<0.0015f,"Incorrect resting height or persistent jitter");
}

void primitiveStorage() {
    // Sixteen adjacent IDs share a shape. Give those bodies different
    // motion, mass, layer and sensor status. More than 64 different
    // geometries forces evictions while all bodies are still alive.
    constexpr uint32_t count = 16*99;
    std::vector<CosmicBody> layout;
    std::vector<CosmicPhysicsCommand> resume, impulses, park;
    const CosmicQuaternion identity{0,0,0,1};
    for (uint32_t slot=0; slot<count; ++slot) {
        const auto group = slot/16;
        const CosmicVector3 center{4*float(slot%40),4*float(slot/40),3};
        const auto radius = (32+float(group))/256;
        auto initial = box(uint64_t(count-slot)*0x100000001ull,center,{radius,0.5f,0.25f},slot%3);
        if (group%3==1) {
            initial.shape = COSMIC_SPHERE;
            initial.size = {radius,0,0};
        } else if (group%3==2) {
            initial.shape = COSMIC_CAPSULE;
            initial.size = {radius,0.375f,0};
        }
        initial.layer = (slot/2)%8;
        if (slot%2) initial.flags = COSMIC_SENSOR;
        if (initial.motion==COSMIC_DYNAMIC) {
            initial.mass = float(1+slot%7);
            impulses.push_back({slot,COSMIC_IMPULSE,{1,0,0},{}});
        }
        if (slot%5==1) {
            initial.flags |= COSMIC_START_SUSPENDED;
            resume.push_back({slot,COSMIC_RESUME,center,identity});
        }
        park.push_back({slot,COSMIC_SUSPEND,center,identity});
        layout.push_back(initial);
    }
    for (auto workers : {1u,4u}) {
        auto cfg = settings(workers);
        cfg.gravity = {};
        World game(layout,cfg);
        check(game.frame.suspended==resume.size(),"Mixed initial membership");
        game.advance(resume);
        check(!game.frame.suspended && game.frame.membershipChanges==resume.size(),"Lost resumed shape");
        for (const auto& desc : layout) {
            const bool sensor = (desc.flags & COSMIC_SENSOR)!=0;
            auto at = desc.position;
            auto ray = CosmicRay{{at.x,at.y,at.z+1.5f},{0,0,-3},0,1u<<desc.layer,1};
            const auto vertical = game.cast(ray);
            const auto depth = desc.shape==COSMIC_BOX ? desc.size.z : desc.size.x;
            check(vertical.object==desc.object && bool(vertical.sensor)==sensor &&
                  near(vertical.point.z,at.z+depth),"Incorrect primitive depth or sensor");
            ray.includeSensors = 0;
            check(game.cast(ray).object==(sensor ? 0 : desc.object),"Sensor leaked between bodies");
            ray.includeSensors = 1;
            ray.mask ^= 255;
            check(!game.cast(ray).object,"Layer leaked between bodies");
            ray = {{at.x+1.5f,at.y,at.z},{-3,0,0},0,255,1};
            const auto side = game.cast(ray);
            check(side.object==desc.object && near(side.point.x,at.x+desc.size.x),"Wrong shape width");
            ray = {{at.x,at.y+1.5f,at.z},{0,-3,0},0,255,1};
            const auto top = game.cast(ray);
            const auto height = desc.shape==COSMIC_BOX ? desc.size.y : desc.size.x+desc.size.y;
            check(top.object==desc.object && near(top.point.y,at.y+height),"Wrong shape height");
        }
        game.advance(impulses);
        for (size_t i=0; i<layout.size(); ++i) {
            const auto& desc = layout[i];
            const auto& pose = game.poses[i];
            check(pose.object==desc.object && near(pose.linear.x,desc.motion==COSMIC_DYNAMIC ? 1/desc.mass : 0),
                  "Shape sharing changed body mass or identity");
        }
        game.advance(park);
        check(!game.frame.active && game.frame.suspended==count &&
              game.frame.membershipChanges==count,"Full suspension lost bodies");
        auto again = park;
        for (auto& command : again) command.op = COSMIC_RESUME;
        game.advance(again);
        check(!game.frame.suspended && game.frame.membershipChanges==count && !game.frame.events,
              "Restart changed geometry");
        for (size_t i=0; i<layout.size(); ++i) {
            const auto at = layout[i].position;
            check(game.cast({{at.x,at.y,at.z+1.5f},{0,0,-3},0,255,1}).object==layout[i].object,
                  "Shape missing after restart");
        }
    }
}

void delta() {
    {
        World empty({});
        uint32_t count=UINT32_MAX;
        ok(cosmic_physics_step_delta(empty.get(),empty.frame.stamp,nullptr,0,nullptr,nullptr,0,&count,&empty.frame));
        check(!count && empty.frame.stamp.tick==1,"Empty update list");
    }
    for (uint32_t workers : {1u,4u}) {
        // Register in reverse object order so no code can confuse Jolt's
        // internal ID with its externally owned slot. Cross two word edges.
        auto bodies = field(129,false,false);
        for (auto& b : bodies) b.flags|=COSMIC_START_SUSPENDED;
        std::reverse(bodies.begin(),bodies.end());
        World game(bodies,settings(workers));
        World baseline(bodies,settings(workers));
        constexpr uint32_t total=130;
        std::array<uint32_t,total> slots;
        slots.fill(UINT32_MAX);
        uint32_t count=UINT32_MAX;
        auto initial=game.frame;
        auto before=game.poses;
        auto* current=game.get();
        const auto token=initial.stamp;
        auto invalidOutput=[&](uint32_t capacity,uint32_t* list,uint32_t* used,CosmicPhysicsFrame* frame) {
            check(cosmic_physics_step_delta(current,token,nullptr,0,game.poses.data(),list,capacity,used,frame)
                  ==COSMIC_PHYSICS_ARGUMENT,"Bad delta buffer accepted");
        };
        invalidOutput(total-1,slots.data(),&count,&game.frame);
        invalidOutput(total,nullptr,&count,&game.frame);
        invalidOutput(total,slots.data(),nullptr,&game.frame);
        invalidOutput(total,slots.data(),&count,nullptr);
        invalidOutput(total,slots.data(),&slots.back(),&game.frame);
        invalidOutput(total,reinterpret_cast<uint32_t*>(game.poses.data()+total-1),&count,&game.frame);
        invalidOutput(total,slots.data(),&game.frame.active,&game.frame);
        CosmicPhysicsCommand bad{1,COSMIC_IMPULSE,{0,0,4},{}};
        check(cosmic_physics_step_delta(current,token,&bad,1,game.poses.data(),slots.data(),total,&count,&game.frame)
              ==COSMIC_PHYSICS_ARGUMENT && cosmic_physics_error_command()==0,"Delta command validation");
        check(count==UINT32_MAX && slots[0]==UINT32_MAX && !std::memcmp(&game.frame,&initial,sizeof(initial)) &&
              !std::memcmp(game.poses.data(),before.data(),total*sizeof(CosmicBodyPose)),"An error touched outputs");

        auto advance=[&](std::span<const CosmicPhysicsCommand> input = {}) {
            before=game.poses;
            slots.fill(UINT32_MAX);
            ok(cosmic_physics_step_delta(current,game.frame.stamp,input.data(),uint32_t(input.size()),
                                         game.poses.data(),slots.data(),total,&count,&game.frame));
            baseline.advance(input);
            check(count<=total && (count==total || slots[count]==UINT32_MAX) &&
                  game.frame.stamp.tick==baseline.frame.stamp.tick && game.frame.events==baseline.frame.events &&
                  game.frame.active==baseline.frame.active && game.frame.suspended==baseline.frame.suspended &&
                  !std::memcmp(game.poses.data(),baseline.poses.data(),total*sizeof(CosmicBodyPose)),
                  "Sparse output diverged from a full step");
            uint32_t cursor=0;
            for (uint32_t i=0; i<total; ++i) {
                if (cursor<count && slots[cursor]==i) ++cursor;
                else check(!std::memcmp(&game.poses[i],&before[i],sizeof(CosmicBodyPose)),"Unlisted pose update");
            }
            check(cursor==count,"Invalid, duplicate or unordered update");
        };
        advance();
        check(!count,"A dormant pool generated pose updates");
        check(cosmic_physics_step_delta(current,token,nullptr,0,game.poses.data(),slots.data(),total,&count,&game.frame)
              ==COSMIC_PHYSICS_STALE && !count && game.frame.stamp.tick==1,"Stale delta stepped a second time");
        std::array selected{129u,0u,127u,63u,64u,65u,128u,1u};
        std::vector<CosmicPhysicsCommand> input;
        for (auto i : selected) input.push_back({i,COSMIC_RESUME,bodies[i].position,bodies[i].rotation});
        advance(input);
        check(count==selected.size() && slots[0]==0 && slots[count-1]==129,"Skipped a static or dynamic insertion");
        for (int i=0; i<230; ++i) advance();
        check(!count && !game.frame.active,"Sleeping slots kept publishing");
        input.clear();
        input.push_back({64,COSMIC_IMPULSE,{0,0,1},{}});
        advance(input);
        check(count==1 && slots[0]==64,"A wake disturbed other slots");
        input[0]={129,COSMIC_SUSPEND,{0,0,-8},{0,0,0,1}};
        advance(input);
        check(count==selected.size() && game.frame.active==count-1,"Lost sleeping neighbours of a removed support");
        // Exercise dense output and its return to sparse updates.
        input.clear();
        for (uint32_t i=0; i<total; ++i) if (game.poses[i].suspended)
            input.push_back({i,COSMIC_RESUME,bodies[i].position,bodies[i].rotation});
        advance(input);
        check(count==total && game.frame.active==total-1,"Incomplete bulk resume");
        input.clear();
        for (uint32_t i=total; i; --i) input.push_back({i-1,COSMIC_SUSPEND,bodies[i-1].position,bodies[i-1].rotation});
        advance(input);
        check(count==total && game.frame.suspended==total,"Incomplete bulk suspension");
        advance();
        check(!count && !game.frame.bufferFallbacks && !game.frame.scratchFallbacks,"Parked slots still active");
    }
    std::cout << "Incremental poses match full reads through sleep, wake and bulk transitions on one and four workers\n";
}

void membership() {
    constexpr CosmicQuaternion identity{0,0,0,1};
    const auto rejected=[](World& game, std::initializer_list<CosmicPhysicsCommand> input, uint32_t bad) {
        const auto frame = game.frame;
        const auto poses = game.poses;
        check(game.attempt({input.begin(),input.size()})==COSMIC_PHYSICS_ARGUMENT &&
              cosmic_physics_error_command()==bad,"Invalid membership command was accepted or not attributed");
        check(std::memcmp(&frame,&game.frame,sizeof(frame))==0,"Rejected command advanced the frame");
        ok(cosmic_physics_poses(game.get(),game.frame.stamp,game.poses.data(),game.frame.bodies));
        check(!std::memcmp(poses.data(),game.poses.data(),poses.size()*sizeof(CosmicBodyPose)),
              "Rejected batch changed body state");
    };
    for (uint32_t workers : {1u,4u}) {
        auto dormant = ball(20,{0,0,3});
        dormant.flags = COSMIC_START_SUSPENDED | COSMIC_CONTINUOUS;
        const auto ground = box(10,{0,0,-1},{6,6,1});
        World game({dormant,ground},settings(workers));
        const CosmicRay ray{{0,0,6},{0,0,-10},0,255,1};
        check(!game.frame.active && game.frame.bodies==2 && game.poses[0].suspended &&
              !game.poses[0].active && game.cast(ray).object==10,"Suspended body joined the broad phase");
        for (int i=0;i<30;++i) game.advance();
        check(game.poses[0].position.z==3 && !game.frame.events,"Integration of absent body");

        const CosmicPhysicsCommand park{0,COSMIC_SUSPEND,{0,0,5},identity};
        const CosmicPhysicsCommand start{0,COSMIC_RESUME,{0,0,2},identity};
        const CosmicPhysicsCommand push{0,COSMIC_IMPULSE,{0,0,3},{}};
        rejected(game,{push},0);
        rejected(game,{park},0);
        rejected(game,{{0,COSMIC_RESUME,{0,0,invalid},identity}},0);
        rejected(game,{{0,COSMIC_RESUME,{0,0,2},{}}},0);
        rejected(game,{start,start},1);
        rejected(game,{start,push,park},2);
        rejected(game,{start,push,{99,COSMIC_FORCE,{},{}}},2);
        check(game.cast(ray).object==10,"Invalid batch published a collider");
        const std::array launch{start,push,push};
        game.advance(launch);
        check(game.cast(ray).object==20 && game.poses[0].object==20 &&
              game.poses[0].linear.z>5.8f && !game.poses[0].suspended,"Resume and impulse order changed");
        rejected(game,{start},0);
        rejected(game,{push,park},1);
        rejected(game,{park,push},1);
        rejected(game,{park,park},1);
        rejected(game,{park,start},1);
        rejected(game,{{0,COSMIC_SUSPEND,{100001,0,1},identity}},0);

        uint32_t landed=0;
        for (int i=0;i<600;++i) {
            game.advance();
            for (const auto& event : game.contacts()) {
                if (event.transition==COSMIC_CONTACT_ADDED) ++landed;
                else check(false,"Sleep generated a spurious exit");
            }
        }
        check(landed==1 && !game.frame.active && !game.poses[0].suspended,"Resting setup");
        // Remove a static support under a sleeping body. It must fall
        // without an explicit command to awaken it. The retained pair
        // owes exactly one exit, even with no overlap at the new pose.
        game.command(1,COSMIC_SUSPEND,{0,0,-9},identity);
        check(game.poses[1].suspended && game.poses[1].position.z==-9 && game.poses[0].active &&
              game.poses[0].linear.z<0 && game.frame.events==1 &&
              game.contacts()[0].transition==COSMIC_CONTACT_REMOVED,"A suspended support kept its contact");
        game.advance();
        check(!game.frame.events,"Duplicate support exit");
        game.command(1,COSMIC_RESUME,{0,0,-1},identity);
        check(!game.poses[1].suspended && !game.poses[1].active && game.poses[1].position.z==-1 &&
              game.frame.events==1 && game.contacts()[0].transition==COSMIC_CONTACT_ADDED,
              "Static support did not return");
        for (int i=0;i<300;++i) game.advance();
        check(!game.frame.active,"Support test failed to settle");
        game.advance({&park,1});
        check(game.poses[0].suspended && !game.poses[0].active && game.poses[0].position.z==5 &&
              !game.poses[0].linear.z && game.frame.events==1 &&
              game.contacts()[0].transition==COSMIC_CONTACT_REMOVED,"Suspended sleeping body lost final exit");
        game.advance();
        check(!game.frame.events && game.cast(ray).object==10,"Suspended slot still collides");
        game.advance({&start,1});
        check(game.poses[0].position.z<2 && game.poses[0].linear.z<0 &&
              game.cast(ray).object==20,"Old launch velocity leaked on resume");

        auto gate = box(30,{0,0,1},{1,1,1},COSMIC_KINEMATIC);
        gate.flags = COSMIC_SENSOR | COSMIC_START_SUSPENDED;
        auto settings2=settings(workers);
        settings2.gravity={};
        settings2.steps=3;
        World sensor({gate,ball(7,{0,0,1})},settings2);
        const CosmicPhysicsCommand enter{0,COSMIC_RESUME,{0,0,1},identity};
        const CosmicPhysicsCommand move{0,COSMIC_KINEMATIC_TARGET,{0,.2f,1},identity};
        rejected(sensor,{enter,move},1);
        for (int i=0;i<80;++i) {
            sensor.advance({&enter,1});
            check(sensor.frame.events==1 && sensor.contacts()[0].transition==COSMIC_CONTACT_ADDED &&
                  sensor.contacts()[0].sensor && sensor.contacts()[0].first==7 &&
                  sensor.contacts()[0].second==30,"Resumed sensor lost an entry");
            sensor.advance({&move,1});
            check(!sensor.frame.events,"Duplicate sensor entry");
            sensor.command(0,COSMIC_SUSPEND,{0,0,1},identity);
            check(sensor.frame.events==1 && sensor.contacts()[0].transition==COSMIC_CONTACT_REMOVED &&
                  sensor.poses[0].suspended && !sensor.poses[0].linear.y,"Overlapping sensor lost exit");
            sensor.advance();
            check(!sensor.frame.events,"Duplicate exit while suspended");
        }
        check(!sensor.frame.scratchFallbacks && !sensor.frame.bufferFallbacks,"Membership spilled buffers");
    }
    std::cout << "Suspension, batch rollback, sleeping supports, impulses and 160 sensor cycles passed\n";
}

void handoff() {
    const CosmicQuaternion identity{0,0,0,1};
    auto item=ball(77,{0,0,1});
    item.flags=COSMIC_CONTINUOUS;
    World game({item});
    const CosmicPhysicsCommand release{0,COSMIC_RELEASE_DYNAMIC,{},{}};
    const CosmicPhysicsCommand first{0,COSMIC_DRIVE_KINEMATIC,{.1f,0,1},identity};
    const CosmicPhysicsCommand kick{0,COSMIC_IMPULSE,{1,0,0},{}};
    check(game.attempt({&release,1})==COSMIC_PHYSICS_ARGUMENT,"Released an unowned body");
    check(game.attempt(std::array{first,kick})==COSMIC_PHYSICS_ARGUMENT &&
          cosmic_physics_error_command()==1 && !game.frame.stamp.tick,"Conflicting motion accepted");
    game.advance({&first,1});
    check(near(game.poses[0].position.x,.1f) && near(game.poses[0].position.z,1.f) &&
          near(game.poses[0].linear.x,12),"Driven target did not land");
    game.command(0,COSMIC_DRIVE_KINEMATIC,{.15f,0,1},identity);
    check(game.attempt({&kick,1})==COSMIC_PHYSICS_ARGUMENT,"Forced a driven body");
    auto prior=game.poses[0];
    item.position=prior.position;
    item.rotation=prior.rotation;
    item.linear=prior.linear;
    item.angular=prior.angular;
    item.flags|=COSMIC_RESTORE_DRIVEN;
    World restored({item});
    const std::array commands{release,kick};
    game.advance(commands);
    restored.advance(commands);
    check(!std::memcmp(&game.poses[0],&restored.poses[0],sizeof(CosmicBodyPose)),
          "Saved drive lost release timing or momentum");
    check(near(game.poses[0].linear.x,7) && game.poses[0].position.z<1 &&
          game.poses[0].position.x>.2f,"Driven handoff lost velocity or gravity");
    game.command(0,COSMIC_DRIVE_KINEMATIC,{.25f,0,1},identity);
    game.advance();
    game.command(0,COSMIC_RELEASE_DYNAMIC,{});
    check(near(game.poses[0].linear.x,0),"Paused hold preserved stale drive velocity");
    game.command(0,COSMIC_DRIVE_KINEMATIC,{.3f,0,1},identity);
    game.command(0,COSMIC_SUSPEND,{},identity);
    const CosmicPhysicsCommand resume{0,COSMIC_RESUME,prior.position,prior.rotation};
    const CosmicPhysicsCommand restore{0,COSMIC_RESTORE_DRIVE,prior.linear,{}};
    game.advance(std::array{resume,restore,release,kick});
    check(near(game.poses[0].linear.x,7) && near(game.poses[0].position.x,restored.poses[0].position.x),
          "Pooled drive lost release momentum");
    game.command(0,COSMIC_SUSPEND,{},identity);
    game.advance(std::array{resume,restore});
    game.advance();
    check(near(game.poses[0].position.x,.15f) && near(game.poses[0].position.z,1.f),
          "Pooled drive failed to hold");
    game.command(0,COSMIC_SUSPEND,{},identity);
    game.advance({&resume,1});
    check(game.poses[0].position.z<1,"Pooled drive leaked to a different lifetime");
}

void mechanics() {
    handoff();
    restingAccuracy();
    auto cfg = settings();
    auto b = ball(1,{2,0,30});
    b.mass = 2;
    b.linear.x = 2;
    const float dt = cfg.deltaSeconds;
    for (uint32_t steps : {1u,2u,4u,8u}) {
        cfg.steps = steps;
        World world({b},cfg);
        for (uint32_t i=1; i<=180; ++i) {
            world.advance();
            const auto& pose = world.poses[0];
            float t = float(i)*dt;
            // Independent constant-acceleration solution for semi-implicit Euler.
            float z = 30 + 0.5f*cfg.gravity.z*t*(t + dt/float(steps));
            check(near(pose.position.z,z,0.001f) && near(pose.linear.z,cfg.gravity.z*t,0.001f) &&
                  near(pose.position.x,2+2*t,0.001f),"Free fall disagreed with the analytic step");
        }
    }
    cfg.steps = 1;
    cfg.gravity = {};
    World force({b},cfg);
    force.command(0,COSMIC_FORCE,{0,240,0});
    check(near(force.poses[0].linear.y,1),"Mass or force integration");
    force.advance();
    check(near(force.poses[0].linear.y,1),"Force lasted more than one tick");
    force.command(0,COSMIC_IMPULSE,{-4,0,0});
    check(near(force.poses[0].linear.x,0),"Impulse");
    force.command(0,COSMIC_ANGULAR_IMPULSE,{0,0,0.2f});
    check(near(force.poses[0].angular.z,1),"Solid sphere inertia");
    force.command(0,COSMIC_TORQUE,{0,0,-24});
    check(near(force.poses[0].angular.z,0),"Torque");
    force.command(0,COSMIC_ANGULAR_VELOCITY,{0,1,0});
    force.command(0,COSMIC_LINEAR_VELOCITY,{10,0,0});
    check(near(force.poses[0].linear.x,10) && near(force.poses[0].angular.y,1),"Velocity assignment");

    b.flags = COSMIC_LOCK_ROTATION;
    World locked({b},cfg);
    CosmicPhysicsCommand spin{0,COSMIC_TORQUE,{0,0,1},{}};
    check(locked.attempt({&spin,1}) == COSMIC_PHYSICS_ARGUMENT,"Torque applied to locked rotation");

    auto lift = box(55,{0,0,0},{1,1,0.2f},COSMIC_KINEMATIC);
    World driven({lift},cfg);
    constexpr float quarter = 0.70710678f;
    driven.command(0,COSMIC_KINEMATIC_TARGET,{0,0,1},{0,0,quarter,quarter});
    check(near(driven.poses[0].position.z,1) && near(std::abs(driven.poses[0].rotation.w),quarter,0.0002f),
          "Kinematic target missed");
    for (int i=0; i<10; ++i) driven.advance();
    check(near(driven.poses[0].position.z,1) && near(driven.poses[0].linear.z,0),"Kinematic target drifted");
    std::cout << "Verified 720 analytic free-fall ticks, force, torque, impulses, inertia and kinematic hold.\n";
}

// Sample the surface analytically. Build each query outward from a
// known face, edge or corner, then rotate the pair about (1,1,1).
// The expected witnesses are independent of the solver's projection.
void sphereContacts() {
    constexpr uint32_t count = 768;
    struct Expected { bool hit, sensor; CosmicVector3 normal, point; };
    size_t checks{}, hits{};
    for (uint32_t batch=0; batch<8; ++batch) {
        const bool reversed = batch&1;
        const bool sensor = batch&2;
        auto cfg = settings(batch>=4 ? 4 : 1);
        cfg.gravity = {};
        std::vector<CosmicBody> bodies;
        std::vector<Expected> expected;
        for (uint32_t i=0; i<count; ++i) {
            const float theta = float(i%37)*0.163f;
            const auto c = std::cos(theta), s = std::sin(theta)/std::sqrt(3.f);
            const CosmicVector3 at{6*float(i%12)-33,6*float(i/12%8)-21,6*float(i/96)-21};
            auto rotate = [=](CosmicVector3 v) {
                const float f = (1-c)*(v.x+v.y+v.z)/3;
                return CosmicVector3{f+c*v.x+s*(v.z-v.y),f+c*v.y+s*(v.x-v.z),f+c*v.z+s*(v.y-v.x)};
            };
            auto place = [=](CosmicVector3 v) {
                const auto p = rotate(v);
                return CosmicVector3{at.x+p.x,at.y+p.y,at.z+p.z};
            };
            auto block = box(2*i+1+reversed,at,{1,1.25f,1.5f});
            if (sensor) block.flags = COSMIC_SENSOR;
            const float k = std::sin(0.5f*theta)/std::sqrt(3.f);
            block.rotation = {k,k,k,std::cos(0.5f*theta)};

            const unsigned where = i%4;
            const float x = i&4 ? -1.f : 1.f;
            const float y = i&8 ? -1.f : 1.f;
            const float z = i&16 ? -1.f : 1.f;
            const float u = where==1 ? 1/std::sqrt(2.f) : where==2 ? 1/std::sqrt(3.f) : 1.f;
            const CosmicVector3 axis{x*u,where==1 || where==2 ? y*u : 0,where==2 ? z*u : 0};
            const CosmicVector3 origin{.95f*x,where==1 || where==2 ? 1.20f*y : 0,where==2 ? 1.45f*z : 0};
            constexpr float gaps[]{-.04f,-.21f,-.001f,.002f,.011f,.028f};
            float gap = where==3 ? -.55f : gaps[(i/32)%6];
            auto along = [=](float d) {
                return place({origin.x+d*axis.x,origin.y+d*axis.y,origin.z+d*axis.z});
            };
            auto sphere = ball(2*i+2-reversed,along(.30f+gap),.25f);
            bodies.push_back(sphere);
            bodies.push_back(block);
            const float sign = reversed ? -1.f : 1.f;
            expected.push_back({gap<(sensor ? 0.f : .02f),sensor,rotate({axis.x*sign,axis.y*sign,axis.z*sign}),
                                along(.05f+gap*.5f)});
        }
        World world(bodies,cfg);
        world.advance();
        auto events = world.contacts();
        size_t cursor{};
        for (size_t i=0; i<expected.size(); ++i) {
            ++checks;
            const auto& wanted = expected[i];
            const bool found = cursor<events.size() && events[cursor].first==i*2+1;
            if (found!=wanted.hit)
                throw std::runtime_error("Sphere transition mismatch at "+std::to_string(batch)+"/"+std::to_string(i));
            if (!found) continue;
            const auto& event = events[cursor++];
            auto close = [](CosmicVector3 a, CosmicVector3 b) {
                return near(a.x,b.x,.00015f) && near(a.y,b.y,.00015f) && near(a.z,b.z,.00015f);
            };
            check(event.second==event.first+1 && event.transition==COSMIC_CONTACT_ADDED &&
                  bool(event.sensor)==wanted.sensor,"Wrong sphere event");
            if (!close(event.normal,wanted.normal) || !close(event.point,wanted.point))
                throw std::runtime_error("Sphere manifold mismatch at "+std::to_string(batch)+"/"+std::to_string(i));
            ++hits;
        }
        check(events.size()==cursor,"Unexpected additional contacts");
    }
    std::cout << "Checked " << checks << " rotated sphere/box pairs and " << hits << " contact manifolds.\n";
}

void collisions() {
    auto cfg = settings(2);
    cfg.gravity = {};
    auto gate = box(55,{0,0,0},{2,2,0.2f});
    gate.flags = COSMIC_SENSOR;
    gate.layer = 3;
    gate.mask = 1u<<5;
    auto b = ball(10,{0,0,-3});
    b.layer = 5;
    b.mask = 1u<<3;
    b.linear.z = 12;
    World test({gate,b},cfg);
    const CosmicRay segment{{0,0,4},{0,0,-10},0,255,1};
    auto hit = test.cast(segment);
    check(hit.object==55 && hit.sensor && near(hit.point.z,0.2f) && near(hit.fraction,0.38f),"First sensor hit");
    auto ray = segment;
    ray.includeSensors = 0;
    hit = test.cast(ray);
    check(hit.object==10 && !hit.sensor && near(hit.point.z,-2.5f),"Ray sensor exclusion");
    ray.mask = 1u<<3;
    check(test.cast(ray).object==0,"Ray layer exclusion");
    ray.mask = 1u<<5;
    ray.origin.z = -3;
    hit = test.cast(ray);
    check(hit.object==10 && hit.fraction==0 && hit.normal.z==0,"Inside shape");
    ray.ignore = 10;
    check(!test.cast(ray).object,"Ray ignore");
    {
        std::array<CosmicRay,4> rays{segment,segment,segment,ray};
        rays[1].includeSensors = 0;
        rays[2].mask = 1u<<3;
        std::array<CosmicRayHit,4> results{};
        const auto castBatch = [&](uint32_t count = 4, uint32_t capacity = 4) {
            return cosmic_physics_rays(test.get(),test.frame.stamp,rays.data(),count,results.data(),capacity);
        };
        check(castBatch(4,3)==COSMIC_PHYSICS_ARGUMENT,"Short result buffer accepted");
        check(castBatch(65537,65537)==COSMIC_PHYSICS_ARGUMENT,"Excess rays accepted");
        auto* overlap = reinterpret_cast<CosmicRayHit*>(rays.data()+1);
        check(cosmic_physics_rays(test.get(),test.frame.stamp,rays.data(),2,overlap,2)==COSMIC_PHYSICS_ARGUMENT,
              "Overlapping query accepted");
        rays[3].displacement = {};
        check(castBatch()==COSMIC_PHYSICS_ARGUMENT && results[0].object==0,"Invalid ray batch partially applied");
        rays[3] = ray;
        ok(castBatch());
        for (size_t i=0; i<rays.size(); ++i) {
            const auto one = test.cast(rays[i]);
            check(std::memcmp(&one,&results[i],sizeof(one))==0,"Ray batch mismatch");
        }
        ok(cosmic_physics_rays(test.get(),test.frame.stamp,nullptr,0,nullptr,0));
    }
    int enters{}, leaves{};
    for (int i=0; i<60; ++i) {
        test.advance();
        for (const auto& event : test.contacts()) {
            check(event.first==10 && event.second==55 && event.sensor,"Contact identities or sensor");
            if (event.transition==COSMIC_CONTACT_ADDED) {
                check(event.normal.z>0.99f && !leaves,"Invalid sensor enter normal or order");
                ++enters;
            } else {
                check(event.transition==COSMIC_CONTACT_REMOVED && enters==1,"Invalid sensor exit");
                ++leaves;
            }
        }
        check(near(test.poses[1].linear.z,12),"Sensor applied an impulse");
    }
    check(enters==1 && leaves==1 && near(test.poses[1].position.z,3),"Sensor lifetime");
    for (int side : {0,1}) {
        auto a = b;
        auto g = gate;
        if (side) a.mask = 1; else g.mask = 1;
        World filtered({a,g},cfg);
        for (int i=0; i<60; ++i) {
            filtered.advance();
            check(filtered.contacts().empty(),"One-sided mask admitted contact");
        }
    }

    auto floor = box(77,{0,0,-0.5f},{10,10,0.5f});
    auto column = ball(1,{0,0,3},0.25f);
    column.shape = COSMIC_CAPSULE;
    column.size.y = 0.75f;
    column.rotation = {0.70710678f,0,0,0.70710678f}; // local Y to world Z
    column.flags = COSMIC_LOCK_ROTATION;
    World rest({floor,column},settings(2));
    for (int i=0; i<480; ++i) rest.advance();
    check(!rest.poses[1].active && !rest.frame.active &&
          near(rest.poses[1].position.z,1,0.035f),"Sleeping rotated capsule");
    auto platform = box(2,{0,-1,0},{8,1,8});
    auto down = settings(1);
    down.gravity = {0,-9.81f,0};
    column.rotation = {0,0,0,1};
    column.position = {0,3,0};
    World yUp({column,platform},down);
    for (int i=0; i<480; ++i) yUp.advance();
    check(!yUp.frame.active && near(yUp.poses[0].position.y,1,0.035f),"Sleeping upright capsule");
    rest.command(1,COSMIC_IMPULSE,{0,0,2});
    check(rest.poses[1].active && rest.poses[1].linear.z>1.8f,"Sleep and wake");

    auto wall = box(3,{0,0,0},{0.02f,3,3});
    auto rapid = ball(7,{-1,0,0},0.1f);
    rapid.flags = COSMIC_CONTINUOUS;
    rapid.linear.x = 400;
    World sweep({rapid,wall},cfg);
    sweep.advance();
    check(sweep.poses[0].position.x<0 && sweep.poses[0].linear.x<1 && sweep.frame.events>0,
          "Continuous collision missed a thin barrier");
    rapid.position.x = -2;
    rapid.linear.x = 10;
    rapid.flags = 0;
    rapid.restitution = 0.8f;
    World bounce({rapid,wall},cfg);
    for (int i=0; i<40; ++i) bounce.advance();
    check(near(bounce.poses[0].linear.x,-8,0.05f),"Restitution");
    std::cout << "Checked sensors, ray batches, sleeping Y and Z up capsules, spheres and continuous contacts.\n";
}

void extendedLayers() {
    auto tile=box(101,{0,-.25f,0},{3,.25f,3});
    tile.layer=31;
    tile.mask=1u<<16;
    auto cargo=ball(102,{1,.15f,0},.2f);
    cargo.layer=16;
    cargo.mask=1u<<31;
    World example({cargo,tile});
    check(example.cast({{0,2,0},{0,-3,0},0,1u<<31,0}).object==101,"Layer 31 ray missed the floor");
    check(!example.cast({{0,2,0},{0,-3,0},0,255,0}).object,"Implicitly widened an old mask");
    auto step=motion::move();
    step.mask=1u<<31;
    check(motion::test(example,step).surface==101,"Layer 31 character contact");
    CosmicShapeQuery cast{0,{0,2,0},COSMIC_SPHERE,{.2f,0,0},1u<<31,{0,0,0,1},{0,-3,0},0};
    CosmicShapeHit hit{};
    ok(cosmic_physics_query_shapes(example.get(),example.frame.stamp,&cast,1,&hit,1));
    check(hit.object==101,"Layer 31 shape cast");
    example.advance();
    check(example.frame.events==1 && example.contacts()[0].first==101,"High mutual masks did not match");
    tile.mask=1;
    World blocked({cargo,tile});
    blocked.advance();
    check(!blocked.frame.events,"One-sided high mask admitted a contact");
}

void limits() {
    extendedLayers();
    auto cfg = settings();
    cfg.scratchBytes = 1024;
    World small(field(32,false,true),cfg);
    for (int i=0; i<300; ++i) small.advance();
    check(small.frame.scratchPeak <= 1024 && small.frame.scratchFallbacks>0,"Scratch spill hidden");
    cfg = settings(2);
    cfg.maxEvents = 1;
    auto gate = box(27,{0,0,0},{4,4,4});
    gate.flags = COSMIC_SENSOR;
    World crowded({gate,ball(2,{1,0,0}),ball(3,{-1,0,0})},cfg);
    auto before = crowded.poses;
    check(crowded.attempt({}) == COSMIC_PHYSICS_CAPACITY && !crowded.frame.stamp.tick &&
          !std::memcmp(before.data(),crowded.poses.data(),before.size()*sizeof(CosmicBodyPose)),
          "Event overrun published an incomplete frame");
    CosmicPhysicsBudgetInfo report{};
    cosmic_physics_error_budget(&report);
    check(report.exhausted==COSMIC_BUDGET_RAW_EVENTS && report.capacity==1 && report.required==2 &&
          report.tick==1 && report.terminal && std::strstr(cosmic_physics_error(),"maxEvents"),
          "Lost event pressure information");
    check(crowded.attempt({}) == COSMIC_PHYSICS_CLOSED &&
          cosmic_physics_poses(crowded.get(),crowded.frame.stamp,before.data(),3) == COSMIC_PHYSICS_CLOSED,
          "Partially updated world could be reused");
    cosmic_physics_error_budget(&report);
    check(!report.exhausted && !report.tick,"Stale budget failure leaked into the next call");
    auto pad=box(1,{0,0,-.25f},{400,1,.25f});
    std::vector<CosmicBody> field{pad};
    for (unsigned i=0;i<512;++i) field.push_back(ball(2+i,{float(i)-256,0,.2f},.2f));
    for (bool pairs:{true,false}) {
        cfg=settings();
        cfg.maxPairs=pairs ? 64 : 2048;
        cfg.maxConstraints=64;
        // Jolt shares storage for body pairs and manifolds. A large
        // sphere creates broad-phase candidates in the empty corners of
        // its AABB, while the flat floor creates true contact constraints.
        auto scene=field;
        if (pairs) {
            scene[0]=box(1,{}, {1000,0,0});
            scene[0].shape=COSMIC_SPHERE;
            for (size_t i=1;i<scene.size();++i)
                scene[i].position={990,990,float(i)-256};
            for (uint32_t i=0;i<512;++i)
                scene.push_back(ball(514+i,{-990,990,float(i)-256},.2f));
        }
        World spike(scene,cfg);
        check(spike.attempt({})==COSMIC_PHYSICS_CAPACITY,pairs ?
              "The body-pair stress scene did not exhaust the pair cache" :
              "The contact stress scene did not exhaust constraints");
        cosmic_physics_error_budget(&report);
        check((report.exhausted & (pairs ? COSMIC_BUDGET_BODY_PAIRS :
                COSMIC_BUDGET_MANIFOLDS|COSMIC_BUDGET_CONSTRAINTS)) && report.capacity==64 &&
              report.pairLimit==cfg.maxPairs && report.constraintLimit==cfg.maxConstraints &&
              report.tick==1 && report.terminal,"Incorrect solver pressure diagnosis");
    }
    cfg=settings();
    auto edge = ball(42,{99999,0,0});
    edge.linear.x = 500;
    World bounds({edge},cfg);
    check(bounds.attempt({}) == COSMIC_PHYSICS_FAILED && !bounds.frame.stamp.tick &&
          bounds.poses[0].position.x == 99999,"Out of domain motion published");
    check(bounds.attempt({}) == COSMIC_PHYSICS_CLOSED,"Out of domain status did not persist");
    std::cout << "Scratch fallback accounted. Event overflow and invalid solver poses exposed no partial results.\n";
}

uint64_t replay(uint32_t workers, bool reverse, uint32_t count, int ticks, bool stacks) {
    auto layout = field(count,stacks,true);
    if (reverse) std::reverse(layout.begin(),layout.end());
    World sim(layout,settings(workers));
    uint64_t hash = 14695981039346656037ull;
    unsigned transitions{};
    for (int i=0; i<ticks; ++i) {
        if (i%120==89)
            sim.command(reverse ? count-1 : 1,COSMIC_IMPULSE,{1,0,2});
        else sim.advance();
        check(!sim.frame.scratchFallbacks,"Default scratch exhausted");
        check(!sim.frame.bufferFallbacks,"Update used the general heap");
        check(std::is_sorted(sim.contacts().begin(),sim.contacts().end(),[](const auto& a, const auto& b) {
            return std::tie(a.first,a.second) < std::tie(b.first,b.second);
        }),"Contact order");
        for (const auto& event : sim.contacts()) {
            ++transitions;
            hash = mix(hash,&event,sizeof(event));
        }
        for (uint32_t j=0; j<=count; ++j) {
            const auto& pose = sim.poses[reverse ? count-j : j];
            check(pose.object == (j ? uint64_t(j)*0x100000001ull : UINT64_MAX),"Incorrect output slot");
            hash = mix(hash,&pose,sizeof(pose));
        }
    }
    check(transitions>=count,"No contact workload");
    return hash;
}

void restingContacts() {
    // A sleeping sphere overlaps both a solid floor and a sensor. A jump
    // must produce exactly one exit and one re-entry for each. A downward
    // impulse that wakes the body without separation must produce neither.
    for (auto workers : {1u,4u}) {
        for (auto substeps : {1u,3u}) {
            auto cfg = settings(workers);
            cfg.steps = substeps;
            auto floor = box(2,{0,-1,0},{16,1,16});
            auto sensor = box(8,{0,0.5f,0},{3,0.1f,3});
            sensor.flags = COSMIC_SENSOR;
            auto sphere = ball(4,{0,2,0});
            sphere.flags = COSMIC_CONTINUOUS;
            cfg.gravity = {0,-9.81f,0};
            World world({sensor,sphere,floor},cfg);
            unsigned enters[2]{}, leaves[2]{};
            const auto update = [&] {
                for (const auto& event : world.contacts()) {
                    auto index = event.sensor;
                    check(index<=1 && event.first==(index?4u:2u) && event.second==(index?8u:4u),
                          "Unexpected sleeping pair");
                    if (event.transition==COSMIC_CONTACT_ADDED) {
                        check(enters[index]==leaves[index],"Repeated contact at wake");
                        ++enters[index];
                    } else {
                        check(enters[index]==leaves[index]+1,"Duplicate separation");
                        ++leaves[index];
                    }
                }
            };
            const auto rest = [&](unsigned drops) {
                for (int step=0; step<360; ++step) { world.advance(); update(); }
                check(!world.frame.active,"Body never slept");
                for (auto i : {0,1})
                    check(enters[i]==drops && leaves[i]+1==drops,"Sleep changed gameplay overlap");
                for (int step=0; step<12; ++step) {
                    world.advance();
                    check(!world.frame.events,"Repeated inactive contact");
                }
            };
            rest(1);
            world.command(1,COSMIC_IMPULSE,{0,-0.1f,0});
            update();
            rest(1);
            for (unsigned drop=2; drop<=5; ++drop) {
                world.command(1,COSMIC_IMPULSE,{0,5,0});
                update();
                rest(drop);
            }
            check(!world.frame.bufferFallbacks && !world.frame.scratchFallbacks,"Resting contact allocated");
        }
    }
    std::cout << "Sleeping solid and trigger pairs retained across wake, separation and re-entry.\n";
}

void deterministic() {
    for (bool stacks : {false,true}) {
        uint64_t reference{};
        for (auto workers : {1u,2u,4u})
            for (bool reverse : {false,true}) {
                auto hash = replay(workers,reverse,512,480,stacks);
                std::cout << (stacks ? "Boxes" : "Spheres") << " workers=" << workers << " reversed=" << reverse
                          << " state=" << std::hex << hash << std::dec << '\n';
                if (!reference) reference = hash;
                check(hash == reference,"Changing worker count or input order changed the replay");
            }
    }
}

void race() {
    constexpr int sessions = 6;
    std::array<std::future<uint64_t>,sessions> work;
    std::barrier start(sessions);
    for (int i=0; i<sessions; ++i)
        work[i] = std::async(std::launch::async,[&start,i] {
            start.arrive_and_wait();
            return replay(1u+uint32_t(i%2),i%3==0,64,240,true);
        });
    std::set<uint64_t> answers;
    for (auto& f : work) answers.insert(f.get());
    check(answers.size()==1,"Concurrent worlds disagreed");

    World game({ball(1,{0,0,15})});
    for (int i=0; i<64; ++i) {
        const auto initial = game.frame.stamp;
        std::barrier contenders(2);
        auto send = [&] {
            CosmicPhysicsFrame frame{};
            CosmicBodyPose pose{};
            contenders.arrive_and_wait();
            int rc = cosmic_physics_step(game.get(),initial,nullptr,0,&pose,1,&frame);
            if (rc == COSMIC_PHYSICS_STALE)
                check(std::strstr(cosmic_physics_error(),"Stale") != nullptr,"Lost thread-local error");
            return std::pair{rc,frame};
        };
        auto background = std::async(std::launch::async,send);
        auto a = send();
        auto b = background.get();
        if (a.first != 0) std::swap(a,b);
        check(!a.first && b.first == COSMIC_PHYSICS_STALE && a.second.stamp.tick==initial.tick+1,
              "Two commands advanced the same tick");
        game.frame = a.second;
    }
    std::cout << "Six concurrent first-use worlds agreed. One update won each of 64 races.\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 2) throw std::invalid_argument("Provide a test name");
        const std::string_view test = argv[1];
        if (test=="validation") validation();
        else if (test=="mechanics") mechanics();
        else if (test=="geometry") { geometry(); articulated(); }
        else if (test=="membership") membership();
        else if (test=="delta") delta();
        else if (test=="bulk") bulk::run();
        else if (test=="storage") primitiveStorage();
        else if (test=="queries") queries::run();
        else if (test=="motion") motion::run();
        else if (test=="collision") collisions();
        else if (test=="sensors") sensorSweeps();
        else if (test=="sphere") sphereContacts();
        else if (test=="limits") limits();
        else if (test=="sleep") restingContacts();
        else if (test=="determinism") deterministic();
        else if (test=="parallel") race();
        else throw std::invalid_argument("Unknown test");
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
