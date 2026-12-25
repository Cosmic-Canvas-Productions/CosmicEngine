#include "SceneFixture.hpp"
#include <Scene/VisualBoundsIndex.hpp>

#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>

namespace {
using namespace scene_test;
using cosmic::Bounds;
const Bounds unitBox{{-1,-1,-1},{1,1,1}};

void queries() {
    Session scene(example());
    uint32_t reads=0;
    auto mesh=[&](AssetId id)->const Bounds* { ++reads; return id==UINT64_MAX ? &unitBox : nullptr; };
    const auto find=[&](ObjectId id){return scene.world().find(id);};
    const auto query=[&](Entity root,bool children,const glm::mat4& frame=glm::mat4(1)) {
        return measureVisuals(scene,root,children,frame,mesh);
    };
    const auto before=scene.revision();
    auto root=find(1);
    auto empty=query(root,false);
    check(empty.objects==1 && !empty.meshes && !reads,"Unexpected geometry on transform root");
    auto result=query(root,true);
    check(result.objects==5 && result.meshes==2 && reads==1 && result.box.lower==glm::vec3(-1) &&
          result.box.upper==glm::vec3(4,1,1),"Incomplete branch bounds");
    const auto leaf=query(find(5),true,pose(3));
    check(leaf.objects==1 && leaf.meshes==1 && leaf.box.lower==glm::vec3(-1) && leaf.box.upper==glm::vec3(1),
          "Branch traversal escaped into a sibling");
    reject([&] { (void)query({},true); });
    reject([&] { (void)query(root,true,glm::scale(pose(0),glm::vec3(1,-1,1))); });
    reject([&] { (void)query(root,true,pose(100001)); });
    auto bad=pose(0); bad[1].w=1;
    reject([&] { (void)query(root,true,bad); });
    bad[1].w=0; bad[2].x=.05f;
    reject([&] { (void)query(root,true,bad); });
    bad[2].x=0; bad[0].x=std::numeric_limits<float>::quiet_NaN();
    reject([&] { (void)query(root,true,bad); });
    const auto invalid=[&](const Bounds* input) {
        reject([&] { (void)measureVisuals(scene,root,true,pose(0),[&](AssetId) { return input; }); });
    };
    invalid(nullptr);
    Bounds malformed{{0,2,0},{1,1,1}};
    invalid(&malformed);
    malformed.lower.y=-std::numeric_limits<float>::infinity();
    invalid(&malformed);
    check(before==scene.revision() && !scene.canUndo(),"A bounds read changed the authoring world");
    scene.enterPlay(before);
    reject([&] { (void)query(root,true); });
    scene.simulate(std::array{TransformEdit{find(5),pose(0,0,9),{}}});
    const auto live=query(find(1),true);
    check(live.meshes==2 && live.box.upper==glm::vec3(1,1,10),"Measured authored poses during play");
    scene.simulate({},nullptr,std::array{VisibilityEdit{find(5),false}});
    const auto partial=query(find(1),true);
    check(partial.objects==5 && partial.meshes==1 && partial.box.upper==glm::vec3(1),
          "Hidden mesh extended the visible bounds");
    const auto calls=reads;
    scene.simulate({},nullptr,std::array{VisibilityEdit{find(1),false}});
    const auto absent=query(find(1),true);
    check(absent.objects==5 && !absent.meshes && reads==calls,"Hidden branch still requested geometry");
    scene.leavePlay(scene.revision());
    check(query(find(1),true).box.upper==result.box.upper,"Play changed the authoring bounds");
    scene.transform(scene.revision(),std::array{Transform{5,0,glm::scale(pose(0),glm::vec3(8))}});
    check(query(find(1),true).meshes==1,"Detached branch still included");
    const auto max=std::numeric_limits<float>::max();
    Bounds huge{{-max,0,0},{max,0,0}};
    reject([&] { (void)measureVisuals(scene,find(5),false,pose(0),[&](AssetId){return &huge;}); });
    scene.undo(scene.revision());
    check(query(find(1),true).box.upper==result.box.upper,"Undo failed to restore bounds");
}

void corners() {
    // Independent corner expansion, including skew, reflections, thin
    // planes, large translations and a frame with arbitrary orientation.
    constexpr uint32_t count=2048;
    Document doc{count};
    std::mt19937 random(137);
    const auto draw=[&] {return float(int(random()%2001)-1000)/1000.f;};
    std::array<Bounds,32> shapes;
    for (auto& b : shapes) {
        b.lower={draw()-1,draw()-1,draw()-1};
        b.upper={draw()+1,draw()+1,draw()+1};
    }
    shapes[0].lower.y=shapes[0].upper.y=0;
    for (uint32_t i=0; i<count; ++i) {
        auto m=glm::rotate(pose(draw()*70000,draw()*300,draw()),draw()*3,glm::normalize(glm::vec3(2,-3,draw())));
        m=glm::scale(m,glm::vec3((i&1 ? -2 : 2)+draw(),5+draw(),.05f+.04f*draw()));
        m[1]+=m[0]*draw();
        doc.objects.push_back({{i+1,0,m},"Visual",Mesh{1+i%shapes.size(),{30}}});
    }
    Session scene(std::move(doc));
    const auto resolve=[&](AssetId id){return &shapes.at(size_t(id-1));};
    const auto& graph=scene.world();
    for (uint32_t i=0; i<count; ++i) {
        auto frame=glm::rotate(pose(draw()*53000,draw(),draw()*450),draw()*3,glm::normalize(glm::vec3(draw(),1,2)));
        if (i%2) frame[3]=graph.matrices()[i][3];
        // Every scalar interval and every packed interval must agree
        // before conversion to float. Check both single and folded boxes.
        const auto compare=[&]<bool aligned>(glm::mat4 axes) {
            cosmic::scene::detail::PlainProjection<aligned> reference(axes);
            cosmic::scene::detail::VisualProjection<aligned> current(axes);
            for (uint32_t k=0;k<8;++k) {
                const auto row=(i+k*139)%count;
                const auto& pose=graph.matrices()[row];
                const auto& shape=shapes[row%shapes.size()];
                reference.include(pose,shape);
                current.include(pose,shape);
                check(current.minimum()==reference.minimum() && current.maximum()==reference.maximum(),
                      "Packed bounds differ from scalar projection");
            }
        };
        compare.template operator()<true>(pose(frame[3].x,frame[3].y,frame[3].z));
        compare.template operator()<false>(frame);
        const auto result=measureVisuals(scene,graph.at(i),false,frame,resolve).box;
        const auto& b=shapes[i%shapes.size()];
        const auto m=glm::inverse(glm::dmat4(frame))*glm::dmat4(graph.matrices()[i]);
        glm::dvec3 low(1.e20),high(-1.e20);
        for (int k=0; k<8; ++k) {
            glm::dvec4 corner(1);
            for (int a=0; a<3; ++a) corner[a]=(k>>a)&1 ? b.upper[a] : b.lower[a];
            const auto v=glm::dvec3(m*corner);
            low=glm::min(low,v);
            high=glm::max(high,v);
        }
        for (int a=0; a<3; ++a) {
            const double e=1.e-10;
            check(result.lower[a]<=low[a]+e && result.upper[a]>=high[a]-e &&
                  low[a]-result.lower[a]<=e+1.3e-7*std::abs(low[a]) &&
                  result.upper[a]-high[a]<=e+1.3e-7*std::abs(high[a]),"Incorrect transformed corner range");
        }
    }
}

void lookupReuse() {
    // All map entries are visited, including the 64-bit word boundary.
    // The highest ID intentionally collides with 127.
    Document doc{514};
    doc.objects.push_back({{1,0,pose(0)}});
    for (uint32_t slot=0;slot<512;++slot)
        doc.objects.push_back({{slot+2,1,pose(0)},"Part",Mesh{slot%128+1,{30}}});
    const Bounds larger{{-2,-3,-5},{2,3,5}};
    auto verify=[&](Document source,bool collision) {
        Session scene(std::move(source));
        uint32_t reads=0;
        const auto result=measureVisuals(scene,scene.world().find(1),true,pose(0),[&](AssetId id) {
            ++reads;
            return id==UINT64_MAX ? &larger : &unitBox;
        });
        check(result.objects==(collision ? 514u : 513u) && result.meshes+1==result.objects &&
              result.box.lower==(collision ? larger.lower : unitBox.lower) &&
              result.box.upper==(collision ? larger.upper : unitBox.upper),"An ID alias changed a mesh extent");
        check(collision ? reads>=129 && reads<=130 : reads==128,"Incorrect repeated lookup count");
    };
    verify(doc,false);
    doc.objects.push_back({{514,1,pose(0)},"Large",Mesh{UINT64_MAX,{30}}});
    verify(std::move(doc),true);
}

void movingReference() {
    // Partial last block, missing meshes, transformed roots, arbitrary
    // rotations, reflections and thin geometry. The reference always
    // visits the entire branch in document traversal order.
    constexpr uint32_t count=11127;
    Document source{count};
    source.objects.reserve(count);
    std::mt19937 random(138);
    const auto draw=[&] {return float(int(random()%2001)-1000)/1000.f;};
    std::array<Bounds,64> boxes;
    for (auto& b : boxes) {
        b.lower={draw()-1,draw()-1,draw()-1};
        b.upper={draw()+1,draw()+1,draw()+1};
    }
    boxes[0].upper.y=boxes[0].lower.y=0;
    source.objects.push_back({{1,0,pose(0)}});
    for (uint32_t i=1;i<count;++i) {
        auto m=glm::rotate(pose(float(i)*.1f,draw(),draw()*5),draw()*3,glm::normalize(glm::vec3(2,-3,draw())));
        m=glm::scale(m,glm::vec3((i%2 ? -1.f : 1.f)+draw()*.6f,2+draw(),.05f+.04f*draw()));
        m[1]+=m[0]*draw();
        source.objects.push_back({{i+1,1,m},"Part"});
        if (i%10) source.objects.back().mesh=Mesh{1+i%boxes.size(),{30}};
    }
    Session scene(std::move(source));
    const auto resolve=[&](AssetId id) { return &boxes.at(size_t(id-1)); };
    uint64_t assets=1;
    VisualBoundsIndex index;
    const auto read=[&](VisualBoundsIndex& data,glm::mat4 frame,ObjectId id=1) {
        const auto root=scene.world().find(id);
        const auto full=measureVisuals(scene,root,true,frame,resolve);
        const auto actual=data.measure(scene,root,true,frame,assets,resolve);
        check(actual.objects==full.objects && actual.meshes==full.meshes &&
              actual.box.lower==full.box.lower && actual.box.upper==full.box.upper,
              "Skipped a possible extremum during an indexed measurement");
        return actual;
    };
    reject([] { (void)VisualBoundsIndex(nullptr); });
    // This resource denies every allocation, including checked iterator
    // bookkeeping. Construction and multiple reads must still succeed.
    VisualBoundsIndex fallback(std::pmr::null_memory_resource());
    read(fallback,pose(0));
    read(fallback,pose(0));
    read(fallback,pose(4,5,6));
    check(fallback.reservedBytes()==0,"Allocation failure changed the storage policy");
    const auto baseline=read(index,pose(0));
    check(index.reservedBytes()==0 && index.evaluatedMeshes()==baseline.meshes,"Indexed a single read");
    uint32_t lookups=0;
    reject([&] {
        (void)index.measure(scene,scene.world().find(1),true,pose(0),assets,[&](AssetId id)->const Bounds* {
            return ++lookups==20 ? nullptr : resolve(id);
        });
    });
    read(index,pose(0));
    const auto capacity=index.reservedBytes();
    check(capacity>0 && capacity<=baseline.meshes*9,"Out of bounds index storage");
    uint64_t measured=0;
    for (uint32_t i=0;i<96;++i) {
        auto frame=glm::rotate(pose(draw()*98000,draw(),draw()*300),draw()*3,glm::normalize(glm::vec3(draw(),1,2)));
        if (i%7==0) frame=pose(draw()*300,draw()*20,draw()*7);
        read(index,frame);
        measured+=index.evaluatedMeshes();
    }
    check(measured<baseline.meshes*50,"Failed to exclude interior blocks");
    // The Y and Z equations stay fixed as the X pivot moves.
    read(index,pose(0));
    for (int i=1;i<=16;++i) {
        read(index,pose(float(i)*.25f));
        check(index.evaluatedMeshes()<baseline.meshes/3,"Redundant scan of unchanged projection axes");
    }
    check(index.reservedBytes()==capacity,"Changed the capacity during a moving-frame query");
    read(index,pose(0),5);
    reject([&] { (void)index.measure(scene,scene.world().find(1),true,pose(-100001),assets,resolve); });

    // Compare every translated result to a new scan. Include distant pivots,
    // a tiny delta, almost coincident extrema and projection-axis changes.
    uint32_t translated=0;
    for (uint32_t i=0;i<32;++i) {
        const auto axis=glm::normalize(glm::vec3(draw(),1,draw()));
        auto frame=glm::rotate(pose(draw()*169,1,7),draw()*3,axis);
        read(index,frame);
        for (auto translation : {glm::vec3(99999.98f,-99999.f,3),glm::vec3(draw()*99,draw(),draw()*9),
                                 glm::vec3(1e-20f),glm::vec3(0)}) {
            frame[3]=glm::vec4(translation,1);
            read(index,frame);
            if (!index.evaluatedMeshes()) ++translated;
        }
    }
    check(translated>80,"Pivot translations caused redundant projections");
    auto invalid=pose(37);
    invalid[1].w=1;
    reject([&] { (void)index.measure(scene,scene.world().find(1),true,invalid,assets,resolve); });

    // Sparse poses, repeated updates and undo. Refitting a block must
    // detect a former interior point that becomes the leading extreme.
    const auto adjust=[&](ObjectId id,float x,ObjectId parent=1) {
        scene.transform(scene.revision(),std::array{Transform{id,parent,pose(x,4,0)}});
    };
    for (int i=0;i<36;++i) {
        adjust(1749,(i%2 ? -1.f : 1.f)*(4048+i*.25f));
        index.follow(scene);
        auto now=read(index,pose(0));
        check(index.evaluatedMeshes()<now.meshes/2,"Did not refit a sparse pose");
        read(index,pose(-2,3,7));
        scene.undo(scene.revision());
        index.follow(scene);
    }
    const auto restored=read(index,pose(0));
    check(restored.box.lower==baseline.box.lower && restored.box.upper==baseline.box.upper,
          "Undo retained a moved extremum");
    adjust(5,12345);
    index.follow(scene);
    adjust(4,-12345);
    index.follow(scene);
    reject([&] { (void)index.measure(scene,scene.world().find(1),true,pose(-100001),assets,resolve); });
    read(index,pose(0));
    // Missing publications, changing parents and changing mesh presence
    // must all fall back. The target handle remains valid throughout.
    scene.undo(scene.revision());
    scene.undo(scene.revision());
    read(index,pose(0));
    check(index.evaluatedMeshes()==baseline.meshes,"Used incomplete transform history");
    read(index,pose(0));
    adjust(5,30000,0);
    index.follow(scene);
    auto orphan=read(index,pose(0));
    check(orphan.meshes+1==baseline.meshes && orphan.box.upper.x<30000,"Kept a moved branch");
    scene.undo(scene.revision());
    read(index,pose(0));
    read(index,pose(0));
    scene.setComponents(scene.revision(),scene.world().find(4),{},{},{});
    check(read(index,pose(0)).meshes+1==baseline.meshes,"Kept removed mesh");
    scene.undo(scene.revision());
    read(index,pose(0));
    read(index,pose(0));
    for (int i=0;i<18;++i) {
        adjust(7,3500+float(i));
        index.follow(scene);
    }
    read(index,pose(0));
    check(index.evaluatedMeshes()==baseline.meshes,"Exceeded bounded transform history");
    for (int i=0;i<18;++i) scene.undo(scene.revision());
    read(index,pose(0));
    read(index,pose(0));
    // A very large basis in a moving block must expand the translation
    // error bound. A subsequent play/stop and a provider reload must also
    // respect the reference calculation.
    const auto stretched=glm::scale(pose(99999.98f),glm::vec3(8e10f,1e-10f,2));
    scene.transform(scene.revision(),std::array{Transform{5,1,stretched}});
    read(index,pose(0));
    read(index,pose(99999.98f,1,0));
    scene.undo(scene.revision());
    read(index,pose(0));
    std::cout << "Reused " << translated << " of 128 translated projections\n";

    // A provider can report new extents with unchanged asset identities.
    boxes[2].upper.x=37000;
    ++assets;
    auto changed=read(index,pose(0));
    check(changed.box.upper!=baseline.box.upper && index.evaluatedMeshes()==changed.meshes,"Reused stale asset data");
    read(index,pose(0));
    auto old=scene.world().find(1);
    scene.erase(scene.revision(),scene.world().find(2));
    reject([&] { (void)index.measure(scene,old,true,pose(0),assets,resolve); });
    check(read(index,pose(0)).meshes==baseline.meshes-1,"Measured a deleted object");
    scene.undo(scene.revision());
    read(index,pose(0));
    read(index,pose(0));
    scene.transform(scene.revision(),std::array{Transform{5,1,pose(0,0,-99800)}});
    read(index,pose(0));
    auto current=read(index,pose(0));
    scene.enterPlay(scene.revision());
    read(index,pose(0));
    scene.simulate(std::array{TransformEdit{scene.world().find(5),pose(0,0,99800),{}}});
    const auto live=read(index,pose(0));
    check(live.box.upper!=current.box.upper && index.evaluatedMeshes()==live.meshes,"Reused an authored pose");
    scene.leavePlay(scene.revision());
    check(read(index,pose(0)).box.lower==current.box.lower,"Failed to restore the branch on stop");
    std::cout << "Moving axes visited " << measured << " of " << baseline.meshes*96
              << " meshes, reserving " << capacity << " bytes\n";
}

void dividedBranches() {
    // The branch spans multiple disjoint strips in storage. One entire
    // partition has no meshes, and a sibling outside the branch extends
    // far beyond all of the included geometry.
    constexpr uint32_t count=65539;
    Document source{count};
    source.objects.reserve(count);
    for (uint32_t i=1;i<=count;++i) {
        const auto parent=i==1 ? 0u : (i%11==0 ? 1u : (i==2 ? 1u : 2u));
        auto m=pose(i%11==0 ? 96200.f : 271.f+float(i%112),9,72.f+float(i/112));
        m[0].y=float(i%5)*-.31f;
        m[1].z=float(i%3)*.73f;
        m[2].x=float(i%7)*-.15f;
        if (i<3) m=pose(0);
        source.objects.push_back({{i,parent,m},"Tile"});
        if (i>2 && (i<15000 || i>36000))
            source.objects.back().mesh=Mesh{i==45671 ? 17u : 12u,{22}};
    }
    Session scene(std::move(source));
    const auto& graph=scene.world();
    std::array<TransformGraph::SubtreePart,8> parts;
    auto whole=graph.find(1), branch=graph.find(2);
    reject([&] { (void)graph.partition(whole,{},1); });
    reject([&] { (void)graph.partition({},parts,1); });
    reject([&] { graph.visitPart({},[](uint32_t){}); });
    const auto verify=[&](Entity root,uint32_t minimum) {
        const auto ranges=graph.partition(root,parts,minimum);
        check(ranges && ranges<=parts.size(),"Invalid part count");
        std::vector<uint32_t> direct,split;
        graph.visitSubtree(root,[&](uint32_t slot) {direct.push_back(slot);});
        for (const auto& part : std::span(parts).first(ranges)) {
            const auto prior=split.size();
            graph.visitPart(part,[&](uint32_t slot) {split.push_back(slot);});
            check(split.size()==prior+part.size() && part.size(),"Partition length is inconsistent");
        }
        if (root==whole) {
            std::sort(direct.begin(),direct.end());
            check(std::is_sorted(split.begin(),split.end()),"Whole-scene partitions lost storage order");
        }
        check(direct==split,"Incomplete or overlapping subtree partition");
    };
    verify(whole,1);
    verify(branch,8192);
    verify(graph.find(7),UINT32_MAX);
    const auto retained=parts[0];
    const Bounds sheet{{-.1f,-.5f,-3},{.7f,.5f,-3}};
    const auto lookup=[&](AssetId id) {return id==17 ? &sheet : &unitBox;};
    const auto rejectSheet=[](AssetId id)->const Bounds* { return id==17 ? nullptr : &unitBox; };
    const auto rotation=glm::rotate(pose(99999.f,2,7),.824f,glm::normalize(glm::vec3(2,-3,1)));
    const auto tilt=glm::rotate(pose(0,0,-12),-1.11f,glm::normalize(glm::vec3(1,-2,7)));
    for (uint32_t workers : {1u,2u,4u,8u}) {
        VisualBoundsIndex index(std::pmr::get_default_resource(),workers);
        const auto probe=[&](Entity root,const glm::mat4& frame) {
            const auto actual=index.measure(scene,root,true,frame,19,lookup);
            const auto full=measureVisuals(scene,root,true,frame,lookup);
            check(actual.objects==full.objects && actual.meshes==full.meshes &&
                  actual.box.lower==full.box.lower && actual.box.upper==full.box.upper,
                  "Parallel extrema disagreed with a full traversal");
            return actual;
        };
        reject([&] { (void)index.measure(scene,whole,true,pose(0),19,rejectSheet); });
        probe(whole,pose(0));
        reject([&] { (void)index.measure(scene,whole,true,rotation,19,rejectSheet); });
        probe(whole,rotation);
        probe(whole,tilt);
        const auto bytes=index.reservedBytes();
        check(bytes>0 && bytes<=count*9,"Unbounded index capacity for multiple workers");
        probe(whole,pose(0));
        const auto sub=probe(branch,pose(0));
        check(sub.box.upper.x<2000 && sub.box.lower.x>0,"Branch included an empty partition or a sibling");
        if (workers==2) index.releaseWorkers();
        probe(branch,tilt);
        probe(branch,rotation);
        probe(branch,pose(99999.98f));
        index.releaseWorkers();
        scene.transform(scene.revision(),std::array{Transform{45671,2,pose(-890,0,0)}});
        index.follow(scene);
        check(probe(branch,pose(0)).box.lower.x<0,"Parallel partition lost a moved object");
        reject([&] { graph.visitPart(retained,[](uint32_t){}); });
        scene.undo(scene.revision());
        index.follow(scene);
        probe(branch,pose(0));
        probe(whole,pose(0));
        probe(whole,tilt);
    }
    std::cout << "Complete and partial trees, missing metadata, refits and invalidation passed with 1, 2, 4 and 8 worker limits\n";
}

void movingInstances() {
    struct Samples {
        glm::mat4 nodeTransform(AssetId asset) const {
            check(asset==12,"Expected the rigid stream");
            return glm::scale(pose(9),glm::vec3(-2,1,1));
        }
        const Bounds* operator()(AssetId) const { return &unitBox; }
    } lookup;
    constexpr uint32_t count=33000;
    Document source{count+1};
    source.objects.reserve(count+1);
    source.objects.push_back({{1,0,pose(3)}});
    for (uint32_t i=0;i<count;++i) {
        Mesh mesh{i%2 ? 13u : 12u,{22}};
        mesh.attributes=InstanceAttributes({},InstancePose{pose(float(i)),!(i%2)});
        source.objects.push_back({{i+2,1,pose(0)},"Part",std::move(mesh)});
    }
    Session scene(std::move(source));
    const auto root=scene.world().find(1);
    reject([&] { (void)measureVisuals(scene,root,true,pose(0),[](AssetId) { return &unitBox; }); });
    VisualBoundsIndex index(std::pmr::get_default_resource(),4);
    auto inspect=[&](glm::mat4 axes,float lo,float hi) {
        const auto full=measureVisuals(scene,root,true,axes,lookup);
        const auto exact=index.measure(scene,root,true,axes,1,lookup);
        check(exact.meshes==count && full.box.lower==exact.box.lower && full.box.upper==exact.box.upper &&
              full.box.lower.x==lo && full.box.upper.x==hi,
              "Dropped or double-applied placement during an indexed measurement");
    };
    const auto tilt=glm::rotate(pose(0),.7f,glm::vec3(1,0,0));
    inspect(pose(0),-65986,33003);
    inspect(tilt,-65986,33003);
    inspect(pose(0),-65986,33003);
    const Transform moved{2,1,pose(-80000)};
    scene.transform(scene.revision(),std::span(&moved,1));
    inspect(tilt,-79990,33003);
    inspect(pose(0),-79990,33003);
    std::cout << "Animated bounds for 33,000 mirrored and skinned copies with refits passed\n";
}

void stackDepth() {
    constexpr uint32_t count=64000;
    Document source{count};
    source.objects.reserve(count);
    for (uint32_t i=0; i<count; ++i)
        source.objects.push_back({{i+1,i,pose(0,.25f)}});
    source.objects.back().mesh=Mesh{12,{22}};
    Session scene(std::move(source));
    const auto result=measureVisuals(scene,scene.world().find(1),true,pose(0),[](AssetId) { return &unitBox; });
    check(result.objects==count && result.meshes==1 && result.box.lower.y==15999 && result.box.upper.y==16001,
          "Deep bounds traversal lost the leaf");
}

} // namespace

int main() {
    try {
        queries();
        corners();
        lookupReuse();
        movingReference();
        dividedBranches();
        movingInstances();
        stackDepth();
        std::cout << "Visual bounds for 2,048 transformed boxes, play, undo and 64,000-level branch passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
