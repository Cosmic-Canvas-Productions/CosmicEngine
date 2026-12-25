#include "Physics.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr,"C ABI check failed on line %d. %s\n",__LINE__,cosmic_physics_error()); \
    cosmic_physics_close(world); return 1; } } while (0)

int main(void) {
    CosmicPhysics* world = NULL;
    CosmicPhysicsFrame frame = {0};
    CosmicPhysicsSettings cfg = {0};
    CosmicBody input[2] = {0};
    CosmicBodyPose poses[2] = {0};
    CosmicContact events[8] = {0};
    CosmicPhysicsCommand impulse = {0};
    CosmicRay ray = {0};
    CosmicRayHit hit = {0};
    int collisions = 0;
    CHECK(cosmic_physics_version() == COSMIC_PHYSICS_VERSION);
    CHECK(sizeof(CosmicBody) == 160 && sizeof(CosmicBodyPose) == 64 && sizeof(CosmicPhysicsFrame) == 56);
    cfg.version = COSMIC_PHYSICS_VERSION;
    cfg.deltaSeconds = 1.0f / 120;
    cfg.maxPairs = cfg.maxConstraints = 256;
    cfg.maxEvents = 8;
    cfg.workers = cfg.steps = 1;
    cfg.scratchBytes = 4u << 20;
    cfg.gravity.z = -9.81f;
    input[0].object = UINT64_MAX;
    input[0].shape = COSMIC_SPHERE;
    input[0].size.x = 0.5f;
    input[0].position.z = 3;
    input[0].motion = COSMIC_DYNAMIC;
    input[0].mass = 2;
    input[0].gravityFactor = 1;
    input[0].flags = COSMIC_NO_SLEEP;
    input[1].object = 45;
    input[1].shape = COSMIC_BOX;
    input[1].size.x = input[1].size.y = 5;
    input[1].size.z = 0.5f;
    input[1].position.z = -0.5f;
    input[0].mask = input[1].mask = 255;
    input[0].rotation.w = input[1].rotation.w = 1;
    CHECK(sizeof(CosmicShapeQuery)==72 && sizeof(CosmicShapeHit)==48);
    CHECK(!cosmic_physics_open(&cfg,input,2,&world,&frame));
    CHECK(world && frame.stamp.world && !frame.stamp.tick && frame.bodies == 2);
    CosmicShapeQuery cast = {0};
    cast.origin.z = 10;
    cast.shape = COSMIC_SPHERE;
    cast.size.x = 0.25f;
    cast.rotation.w = 1;
    cast.mask = 255;
    cast.displacement.z = -11;
    CosmicShapeHit swept[2] = {0};
    uint32_t total = 0;
    CHECK(!cosmic_physics_query_shapes(world,frame.stamp,&cast,1,swept,2));
    CHECK(swept[0].object==UINT64_MAX && fabsf(swept[0].fraction*11-6.25f)<0.001f);
    CHECK(!cosmic_physics_query_all(world,frame.stamp,&cast,NULL,0,&total) && total==2);
    CHECK(!cosmic_physics_query_all(world,frame.stamp,&cast,swept,2,&total) && total==2);
    CHECK(swept[1].object==45 && swept[1].normal.z>0.99f && fabsf(swept[1].point.z)<0.001f);
    CHECK(sizeof(CosmicCapsuleMove)==80 && sizeof(CosmicCapsuleResult)==112);
    CosmicCapsuleMove movement={0};
    movement.up.y=1;
    movement.position.z=1.3f;
    movement.mask=255;
    movement.velocity.z=-180;
    movement.radius=.3f;
    movement.halfCylinderLength=.5f;
    movement.slopeDegrees=45;
    CosmicCapsuleResult landing={0};
    CHECK(!cosmic_physics_test_move(world,frame.stamp,&movement,&landing));
    CHECK(landing.surface==45 && fabsf(landing.position.z-.3f)<.004f);
    CHECK(landing.support==COSMIC_TOUCHING && !landing.ceiling && !landing.reserved && !landing.reserved2);
    memset(input,0,sizeof(input));
    CHECK(!cosmic_physics_poses(world,frame.stamp,poses,2));
    CHECK(poses[0].object == UINT64_MAX && poses[0].position.z == 3 && poses[1].object == 45);
    CHECK(cosmic_physics_step(world,frame.stamp,NULL,0,poses,1,&frame) == COSMIC_PHYSICS_ARGUMENT);
    CHECK(strstr(cosmic_physics_error(),"buffer") && !frame.stamp.tick);
    for (int i=0; i<480; ++i) {
        const CosmicPhysicsStamp before = frame.stamp;
        CHECK(!cosmic_physics_step(world,before,NULL,0,poses,2,&frame));
        CHECK(frame.stamp.tick == before.tick+1 && frame.stamp.world == before.world);
        CHECK(cosmic_physics_poses(world,before,poses,2) == COSMIC_PHYSICS_STALE);
        CHECK(!cosmic_physics_contacts(world,frame.stamp,events,8));
        for (uint32_t j=0; j<frame.events; ++j) {
            CHECK(events[j].first == 45 && events[j].second == UINT64_MAX && !events[j].sensor);
            if (events[j].transition == COSMIC_CONTACT_ADDED) {
                CHECK(events[j].normal.z > 0.99f && fabsf(events[j].point.z) < 0.05f);
                ++collisions;
            }
        }
    }
    CHECK(collisions && fabsf(poses[0].position.z-0.5f) < 0.03f);
    CHECK(frame.scratchPeak && !frame.scratchFallbacks && !frame.bufferFallbacks);
    ray.origin.z = 10;
    ray.displacement.z = -11;
    ray.mask = 255;
    CHECK(!cosmic_physics_ray(world,frame.stamp,&ray,&hit));
    CHECK(hit.object == UINT64_MAX && hit.normal.z > 0.99f);
    ray.ignore = hit.object;
    CHECK(!cosmic_physics_ray(world,frame.stamp,&ray,&hit));
    CHECK(hit.object == 45 && fabsf(hit.point.z) < 0.001f);
    impulse.op = COSMIC_IMPULSE;
    impulse.value.z = 8;
    CHECK(!cosmic_physics_step(world,frame.stamp,&impulse,1,poses,2,&frame));
    CHECK(poses[0].linear.z > 3.9f && poses[0].linear.z < 4.0f && frame.stamp.tick == 481);
    CosmicPhysicsCommand park = {0};
    park.op = COSMIC_SUSPEND;
    park.value.z = 5;
    park.rotation.w = 1;
    CHECK(!cosmic_physics_step(world,frame.stamp,&park,1,poses,2,&frame));
    CHECK(frame.suspended==1 && frame.membershipChanges==1);
    CHECK(!poses[0].active && poses[0].suspended && poses[0].position.z == 5 && !poses[0].linear.z);
    CHECK(poses[0].object == UINT64_MAX && !poses[1].suspended);
    ray.ignore = 0;
    CHECK(!cosmic_physics_ray(world,frame.stamp,&ray,&hit) && hit.object == 45);
    CHECK(!cosmic_physics_query_all(world,frame.stamp,&cast,swept,1,&total));
    CHECK(total==1 && swept[0].object==45);
    park.op = COSMIC_RESUME;
    uint32_t slots[2] = {UINT32_MAX,UINT32_MAX}, updates = UINT32_MAX;
    CHECK(!cosmic_physics_step_delta(world,frame.stamp,&park,1,poses,slots,2,&updates,&frame));
    CHECK(updates==1 && slots[0]==0 && slots[1]==UINT32_MAX);
    CHECK(frame.suspended==0 && frame.membershipChanges==1);
    CHECK(poses[0].active && !poses[0].suspended && poses[0].linear.z < 0 && frame.stamp.tick == 483);
    CHECK(!cosmic_physics_ray(world,frame.stamp,&ray,&hit) && hit.object == UINT64_MAX);
    cast.origin.z = 5.5f;
    cast.displacement.z = 0;
    CHECK(!cosmic_physics_query_all(world,frame.stamp,&cast,swept,2,&total));
    CHECK(total==1 && swept[0].object==UINT64_MAX && swept[0].depth>0.24f && swept[0].fraction==0);
    cosmic_physics_close(world);
    cosmic_physics_close(NULL);
    puts("C17 physics client passed 483 ticks, stable IDs, contacts, ray, sweep, overlap, impulse and suspension.");
    return 0;
}
