#pragma once

#include "TestWorld.hpp"

#include <cmath>
#include <limits>

namespace trial::queries {

inline bool near(float a, float b, float tolerance = 0.0005f) { return std::abs(a-b)<=tolerance; }
inline bool same(const CosmicShapeHit& a, const CosmicShapeHit& b) { return !std::memcmp(&a,&b,sizeof(a)); }
inline CosmicShapeQuery sphere(CosmicVector3 at, float radius, CosmicVector3 direction = {}) {
    return {0,at,COSMIC_SPHERE,{radius,0,0},255,{0,0,0,1},direction,0};
}

inline void validation() {
    World game({box(5,{0,0,0},{1,1,1})});
    auto* w = game.get();
    const auto s = game.frame.stamp;
    auto q = sphere({0,0,3},0.25f,{0,0,-6});
    constexpr CosmicShapeHit untouched{777,{1,2,3},4,{5,6,7},8,9,10};
    CosmicShapeHit hits[]{untouched,untouched};
    uint32_t total=241;
    constexpr int bad = COSMIC_PHYSICS_ARGUMENT;
    auto rejects = [&](auto change) {
        CosmicShapeQuery batch[]{q,q};
        change(batch[1]);
        check(cosmic_physics_query_shapes(w,s,batch,2,hits,2)==bad,"Invalid query accepted");
        check(cosmic_physics_query_all(w,s,batch+1,hits,2,&total)==bad,"Invalid all query accepted");
        check(same(hits[0],untouched) && same(hits[1],untouched) && total==241,"Partial query output");
    };
    rejects([](auto& v) { v.origin.x=std::numeric_limits<float>::quiet_NaN(); });
    rejects([](auto& v) { v.origin.y=100001; });
    rejects([](auto& v) { v.shape=0; });
    rejects([](auto& v) { v.shape=COSMIC_BOX; });
    rejects([](auto& v) { v.shape=COSMIC_CAPSULE; });
    rejects([](auto& v) { v.size.x=0; });
    rejects([](auto& v) { v.size.x=10001; });
    rejects([](auto& v) { v.size.y=1.0e-26f; });
    rejects([](auto& v) { v.rotation.w=0; });
    rejects([](auto& v) { v.rotation.z=std::numeric_limits<float>::infinity(); });
    rejects([](auto& v) { v.displacement.x=-200001; });
    rejects([](auto& v) { v.displacement.z=1.0e-8f; });
    rejects([](auto& v) { v.displacement.y=std::numeric_limits<float>::quiet_NaN(); });
    rejects([](auto& v) { v.mask=256; });
    rejects([](auto& v) { v.includeSensors=2; });
    auto* overlap = reinterpret_cast<CosmicShapeHit*>(&q);
    check(cosmic_physics_query_shapes(w,s,nullptr,1,hits,1)==bad &&
          cosmic_physics_query_shapes(w,s,&q,1,nullptr,1)==bad &&
          cosmic_physics_query_shapes(w,s,&q,1,hits,0)==bad &&
          cosmic_physics_query_shapes(w,s,&q,65537,hits,65537)==bad &&
          cosmic_physics_query_shapes(w,s,&q,1,overlap,1)==bad,"Invalid batch buffers");
    check(cosmic_physics_query_all(w,s,nullptr,hits,1,&total)==bad &&
          cosmic_physics_query_all(w,s,&q,nullptr,1,&total)==bad &&
          cosmic_physics_query_all(w,s,&q,hits,1,nullptr)==bad &&
          cosmic_physics_query_all(w,s,&q,hits,65537,&total)==bad &&
          cosmic_physics_query_all(w,s,&q,overlap,1,&total)==bad &&
          cosmic_physics_query_all(w,s,&q,hits,1,&q.mask)==bad &&
          cosmic_physics_query_all(w,s,&q,hits,2,&hits[1].sensor)==bad,"Invalid all buffers");
    ok(cosmic_physics_query_shapes(w,s,nullptr,0,nullptr,0));
    game.advance();
    check(cosmic_physics_query_shapes(w,s,&q,1,hits,2)==COSMIC_PHYSICS_STALE &&
          cosmic_physics_query_all(w,s,&q,hits,2,&total)==COSMIC_PHYSICS_STALE &&
          same(hits[0],untouched) && same(hits[1],untouched) && total==241 && q.mask==255,
          "Query accepted a stale stamp or touched rejected output");
    ok(cosmic_physics_query_shapes(w,game.frame.stamp,&q,1,hits,2));
    check(hits[0].object==5 && same(hits[1],untouched),"Recovery or trailing output");
    q.mask=0;
    check(game.queryAll(q,hits)==0 && hits[0].object==5 && same(game.query(q),{}),"Masked query");
    World empty({});
    q.mask=255;
    check(!empty.queryAll(q) && !empty.query(q).object,"Empty query");
}

inline void surfaces() {
    auto floor = box(55,{0,0,-0.5f},{8,8,0.5f});
    auto zone = box(12,{0,0,2},{2,2,0.25f});
    zone.layer=7;
    zone.flags=COSMIC_SENSOR;
    auto spare = ball(4,{0,0,3.5f},0.125f);
    spare.flags=COSMIC_START_SUSPENDED;
    World game({floor,zone,spare},settings(4));
    const auto cast = sphere({0,0,5},0.5f,{0,0,-10});
    auto floorHit = game.query(cast);
    check(floorHit.object==55 && near(floorHit.fraction,0.45f) && !floorHit.sensor &&
          floorHit.normal.z>0.999f && near(floorHit.point.z,0) && floorHit.depth==0,"Sphere sweep");
    auto q = cast;
    q.includeSensors=1;
    auto sensor = game.query(q);
    check(sensor.object==12 && sensor.sensor && near(sensor.fraction,0.225f) &&
          near(sensor.point.z,2.25f) && sensor.normal.z>0.999f,"Sensor sweep");
    q.ignore=12;
    check(same(game.query(q),floorHit),"Ignored sensor");
    q.mask = 128;
    check(!game.query(q).object,"Excluded floor");
    q.ignore=0;
    check(same(game.query(q),sensor),"Sensor layer");
    q = cast;
    q.shape=COSMIC_BOX;
    q.size={0.25f,0.75f,0.125f};
    check(near(game.query(q).fraction,0.4875f),"Box sweep");
    const float h = std::sqrt(0.5f);
    q.rotation={h,0,0,h};
    check(near(game.query(q).fraction,0.425f),"Oriented box sweep");
    q.shape=COSMIC_CAPSULE;
    q.size={0.25f,0.75f,0};
    check(near(game.query(q).fraction,0.4f),"Oriented capsule sweep");
    q.rotation={0,0,0,1};
    check(near(game.query(q).fraction,0.475f),"Horizontal capsule sweep");
    q = sphere({0,0,0.25f},0.5f);
    const auto touching = game.query(q);
    check(touching.object==55 && touching.normal.z>0.999f && near(touching.depth,0.25f) &&
          near(touching.point.z,0) && touching.fraction==0,"Stationary overlap");
    q.displacement.z=10;
    auto inside = game.query(q);
    check(inside.object==55 && inside.fraction==0 && inside.normal.z>0.999f &&
          near(inside.depth,0.25f),"Sweep leaving an initial overlap");
    q.origin.z=0.625f;
    check(!game.query(q).object,"Sweep moving away");
    q = cast;
    q.displacement.z = -4.25f;
    check(!game.query(q).object,"Sweep past end point");
    q.displacement.z = -4.5f;
    check(near(game.query(q).fraction,1),"Sweep at end point");
    game.command(2,COSMIC_RESUME,spare.position,spare.rotation);
    check(game.query(cast).object==4,"Missed resumed body");
    game.command(2,COSMIC_SUSPEND,spare.position,spare.rotation);
    check(same(game.query(cast),floorHit),"Swept against a suspended body");
    auto wall = box(37,{90000,0,0},{1,4,0.5f});
    wall.rotation={0,h,0,h};
    World far({wall});
    auto side = far.query(sphere({90004,0,0},0.5f,{-8,0,0}));
    check(side.object==37 && near(side.fraction,0.375f) && near(side.point.x,90000.5f) &&
          side.normal.x>0.999f,"World-space contact at large coordinates");
}

inline void order() {
    std::vector<CosmicBody> bodies;
    // Groups of four coincident blockers. The order of the IDs and
    // distance is different. Broad-phase traversal order is internal.
    for (uint32_t i=0; i<128; ++i) {
        const auto group = i/4;
        const auto id = 128-i;
        auto body = box(id,{3*float(group),0,0},{0.5f,1,1});
        body.layer=i%4;
        if (i%2) body.flags=COSMIC_SENSOR;
        bodies.push_back(body);
    }
    auto q = sphere({-2,0,0},0.25f,{100,0,0});
    q.includeSensors=1;
    std::array<CosmicShapeHit,128> result{}, reference{};
    for (auto workers : {1u,4u}) {
        World game(bodies,settings(workers));
        auto n = game.queryAll(q,result);
        check(n==128 && n==game.queryAll(q) && same(game.query(q),result[0]),"Incomplete hit count");
        for (uint32_t i=0; i<n; ++i) {
            const auto group = i/4;
            const auto& hit = result[i];
            check(hit.object==125-4*group+i%4 && near(hit.fraction,(1.25f+3*float(group))/100) &&
                  hit.sensor==hit.object%2 && near(hit.point.x,3*float(group)-0.5f,0.001f) &&
                  hit.normal.x < -0.999f && hit.depth==0,"Hit ordering or contact");
            if (workers==4) check(same(hit,reference[i]),"Query changed with workers or input order");
        }
        reference=result;
        for (auto k : {1u,2u,3u,4u,7u,16u,45u,64u,125u,127u}) {
            std::array<CosmicShapeHit,128> truncated{};
            check(game.queryAll(q,std::span(truncated).first(k))==n && !truncated[k].object,
                  "Truncated result changed the hit count or suffix");
            for (uint32_t i=0; i<k; ++i) check(same(truncated[i],reference[i]),"Lost closest prefix");
        }
        std::reverse(bodies.begin(),bodies.end());
    }

    auto deep = box(8,{0,0,-1},{2,2,1.25f});
    auto shallow = box(2,{0,0,-1},{2,2,1});
    auto tie = deep;
    tie.object = 6;
    World layers({deep,shallow,tie});
    for (float move : {0.0f,-1.0f,1.0f}) {
        auto checkDepth = sphere({0,0,0.25f},0.5f,{0,0,move});
        check(layers.queryAll(checkDepth,result)==3 && result[0].object==6 &&
              result[1].object==8 && result[2].object==2 && near(result[0].depth,0.5f) &&
              near(result[2].depth,0.25f) && same(layers.query(checkDepth),result[0]),
              "Deepest overlap and ID tie break");
    }
}

inline void endpoints() {
    // At lambda==1 a rounded value can exceed the strict narrow-phase
    // search bound even on a flat face. Check both the contact and a
    // representable gap many times larger than solver tolerance.
    for (float half : {1.f,4.f,8.f,64.f,2048.f}) {
        World game({box(1,{0,0,-0.5f},{half,half,0.5f})});
        for (auto shape : {COSMIC_SPHERE,COSMIC_BOX,COSMIC_CAPSULE}) {
            for (float distance : {0.001f,0.01f,0.05f,0.1f,0.25f,0.5f,0.75f,1.0f,
                                   1.5f,3.5f,4.5f,6.25f,8.0f,9.5f,10.0f,12.0f,
                                   16.0f,24.0f,32.0f,64.0f,128.0f,1000.0f,65535.0f,99998.0f}) {
                auto cast = sphere({0,0,distance+0.5f},0.5f,{0,0,-distance});
                cast.shape=shape;
                if (shape==COSMIC_BOX) cast.size={0.2f,0.25f,0.5f};
                if (shape==COSMIC_CAPSULE) cast.size={0.5f,0.75f,0};
                const auto hit = game.query(cast);
                check(hit.object==1 && hit.fraction<=1 && hit.fraction>=0.98f,"Lost endpoint contact");
                cast.origin.z+=std::max(0.001f,distance*0.00001f);
                check(!game.query(cast).object,"Extended the sweep to reach a distant body");
            }
        }
    }
}

inline void coverage() {
    // All shape pairs, rotated blockers and casts, off-centre overlaps
    // and coincident starts. Compare batched results with the unpruned
    // full list and all bounded prefixes.
    uint32_t state=843159;
    auto random = [&] {
        state = state*1664525u+1013904223u;
        return float(state>>8)*(1.0f/16777216);
    };
    auto center = [&] { return CosmicVector3{random()*16-8,random()*16-8,random()*8-4}; };
    auto turn = [&] {
        const float angle = random()*3.14f;
        return CosmicQuaternion{0,std::sin(angle),0,std::cos(angle)};
    };
    std::vector<CosmicBody> bodies;
    for (uint32_t i=0; i<384; ++i) {
        auto body = box(i+1,center(),{0.25f+random(),0.45f,0.5f});
        body.rotation=turn();
        body.layer=i%8;
        if (i%7==2) body.flags=COSMIC_SENSOR;
        if (i%3==1) {
            body.shape=COSMIC_SPHERE;
            body.size={0.45f,0,0};
        } else if (i%3==2) {
            body.shape=COSMIC_CAPSULE;
            body.size={0.3f,0.5f,0};
        }
        bodies.push_back(body);
    }
    World game(bodies,settings(4));
    constexpr uint32_t count=768;
    std::vector<CosmicShapeQuery> batch;
    for (uint32_t i=0; i<count; ++i) {
        auto q = sphere(i%11==1 ? bodies[i%bodies.size()].position : center(),0.25f+0.125f*random());
        if (i%4) q.displacement=center();
        q.rotation=turn();
        q.mask=(i%2) ? 255u : (i*37u)%256;
        q.includeSensors=(i/3)%2;
        if (i%3==1) {
            q.shape=COSMIC_BOX;
            q.size={0.4f,0.275f,0.25f};
        } else if (i%3==2) {
            q.shape=COSMIC_CAPSULE;
            q.size={0.23f,0.34f,0};
        }
        batch.push_back(q);
    }
    std::vector<CosmicShapeHit> first(count),full(bodies.size()),few(7);
    ok(cosmic_physics_query_shapes(game.get(),game.frame.stamp,batch.data(),count,first.data(),count));
    uint32_t pairs{}, truncated{}, total{};
    for (uint32_t i=0; i<count; ++i) {
        const auto& q = batch[i];
        const auto n = game.queryAll(q,full);
        const uint32_t limit=1+i%7;
        check(n<=bodies.size() && n==game.queryAll(q,std::span(few).first(limit)),"Different prefix count");
        check(same(first[i],n ? full.front() : CosmicShapeHit{}),"Batch hit differs from full query");
        truncated+=uint32_t(n>limit);
        total+=n;
        std::array<bool,384> seen{};
        for (uint32_t j=0; j<n; ++j) {
            const auto& hit = full[j];
            if (j<limit) check(same(hit,few[j]),"Lost bounded query order");
            check(hit.object>0 && hit.object<=bodies.size() && !seen[hit.object-1],"Duplicate body");
            seen[hit.object-1]=true;
            const auto& body = bodies[hit.object-1];
            pairs|=1u<<((q.shape-1)*3+body.shape-1);
            const auto& v=hit.normal;
            const auto length=v.x*v.x+v.y*v.y+v.z*v.z;
            check((q.mask & (1u<<body.layer)) && (!hit.sensor || q.includeSensors) &&
                  hit.sensor==uint32_t((body.flags&COSMIC_SENSOR)!=0) && !hit.reserved &&
                  (length==0 || near(length,1)) && std::isfinite(hit.point.x) &&
                  std::isfinite(hit.point.y) && std::isfinite(hit.point.z) &&
                  hit.fraction>=0 && hit.fraction<=1 && hit.depth>=0 &&
                  (hit.depth==0 || hit.fraction==0),"Invalid shape hit");
            if (j) {
                const auto& prev=full[j-1];
                check(prev.fraction<hit.fraction || (prev.fraction==hit.fraction &&
                      (prev.depth>hit.depth || (prev.depth==hit.depth && prev.object<hit.object))),
                      "Incorrect shape query order");
            }
        }
    }
    check(pairs==511 && total>=500 && truncated>=16,"Missing shape query coverage");
}

inline void run() {
    validation();
    surfaces();
    order();
    endpoints();
    coverage();
}

} // namespace trial::queries
