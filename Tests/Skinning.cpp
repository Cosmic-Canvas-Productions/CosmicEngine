#include <Renderer/RenderScene.hpp>
#include <Renderer/Emitters.hpp>
#include <Core/WorkBatch.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>

namespace {
using namespace cosmic;
using glm::vec3;
using glm::vec4;
using glm::mat4;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class T>
void rejects(T action) {
    try { action(); } catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("Accepted invalid skin data");
}

bool encloses(Bounds b, vec3 p) {
    return glm::all(glm::greaterThanEqual(p,b.lower)) && glm::all(glm::lessThanEqual(p,b.upper));
}

void verifyTangents() {
    // The authored tangent is intentionally oblique to both the UV axes
    // and triangle edges. Include negative determinants and a small mesh.
    const auto t=glm::normalize(vec3(.4f,.9f,0));
    const std::array authored{vec4(t,1),vec4(t,-1),vec4(0)};
    const std::array<uint32_t,3> indices{5,6,7};
    for (auto size:{1.f,1.e-6f}) {
        std::array<Vertex,3> rest{},posed{};
        rest[1].position.x=size;
        rest[2].position.y=size;
        for (auto& vertex:rest) vertex.normal=vec3(0,0,1);
        for (auto scale:{1.25f,-1.25f}) {
            auto matrix=glm::rotate(mat4(1),.85f,glm::normalize(vec3(1,-2,3)));
            matrix=glm::scale(matrix,vec3(scale,.45f,2));
            matrix[1]+=.2f*matrix[0];
            SkinTransform transform(matrix);
            for (size_t i=0;i<rest.size();++i) {
                posed[i].position=transform.point(rest[i].position);
                posed[i].normal=transform.normal(rest[i].normal);
            }
            const auto mapped=glm::normalize(vec3(matrix*vec4(t,0)));
            std::array<vec4,3> direct{};
            deformTangents(rest,posed,indices,5,authored,direct);
            for (size_t i=0;i<rest.size();++i) {
                const auto expected=authored[i].w==0 ? vec4(0) : vec4(mapped,scale<0 ? -authored[i].w : authored[i].w);
                const auto skinned=transform.tangent(authored[i],posed[i].normal);
                require(glm::length(skinned-expected)<1.e-5f && glm::length(direct[i]-expected)<1.e-5f &&
                        std::abs(glm::dot(vec3(direct[i]),posed[i].normal))<1.e-5f,
                        "A deformation changed tangent orientation or handedness");
            }
            deformTangents(rest,rest,indices,5,authored,direct);
            require(direct==authored,"Returning to the original pose changed authored tangents");
        }
    }
}

void verifyDualQuaternions() {
    // At halfway between opposite 60 degree rotations a linear skin
    // shortens this spoke by half. A dual-quaternion skin keeps its
    // radius and moves it beyond the AABB of both joint endpoints.
    const std::array<Vertex,1> rest{{{{1,0,0},{1,0,0}}}};
    std::array<Vertex,1> result{};
    const auto rotate=[](float angle){
        return SkinTransform(glm::rotate(mat4(1),glm::radians(angle),vec3(0,0,1)));
    };
    const std::array palette{rotate(-60),rotate(60)};
    const std::array<SkinElement,2> pair{{{0,.5f},{1,.5f}}};
    for (const float fraction:{.25f,1.f}) {
        const std::array rows{SkinWeights::extended(0,2,fraction)};
        SkinSection section;
        section.build(rest,{0,2,rows,pair},0,0);
        section.apply(rest,rows,palette,result);
        const auto expected=vec3(.5f+.5f*fraction,0,0);
        require(rows[0].dualTagged() && rows[0].dualWeight()==fraction &&
                glm::length(result[0].position-expected)<1.e-6f &&
                glm::length(result[0].normal-vec3(1,0,0))<1.e-6f &&
                encloses(section.measure(palette,palette).bounds,expected),
                "Dual quaternion twist changed length or escaped culling bounds");
        const std::array mirrored{rotate(-120),rotate(120)};
        section.apply(rest,rows,mirrored,result);
        require(glm::length(result[0].position+expected)<1.e-6f,
                "Opposite quaternion signs selected the long rotation");
    }
    rejects([]{SkinWeights::extended(0,2,0);});
    rejects([]{SkinWeights::extended(0,0,1);});
    rejects([]{SkinWeights::extended(0,2,-.25f);});
    rejects([]{SkinWeights::extended(0,2,1.01f);});
    rejects([]{SkinWeights::extended(0,1,std::numeric_limits<float>::quiet_NaN());});

    std::mt19937 engine(415);
    std::uniform_real_distribution<float> random(-1,1);
    const auto vector=[&] { return vec3(random(engine),random(engine),random(engine)); };
    std::vector<SkinElement> stream;
    std::vector<SkinWeights> rows;
    std::vector<Vertex> source;
    for (unsigned i=0;i<96;++i) {
        source.push_back({vector()*20.f,glm::normalize(vector())});
        const auto count=1+i%7;
        rows.push_back(SkinWeights::extended(uint32_t(stream.size()),count,float(i%3+1)/3.f));
        float sum{};
        for (unsigned j=0;j<count;++j) {
            const float weight=.01f+std::abs(random(engine));
            sum+=weight;
            stream.push_back({(i+j)%9,weight});
        }
        for (unsigned j=1;j<=count;++j) stream[stream.size()-j].weight/=sum;
    }
    SkinSection skin;
    skin.build(source,{0,9,rows,stream},0,0);
    std::array<SkinTransform,9> previous{},next{};
    auto prior=source,posed=source;
    for (int step=0;step<256;++step) {
        for (auto& m:next) {
            auto frame=glm::rotate(glm::translate(mat4(1),vector()*25.f),
                                   random(engine)*3.14f,glm::normalize(vector()));
            frame=glm::scale(frame,vector()*2.f);
            frame[0]+=.3f*frame[2];
            if (step%11==0) frame[1]=vec4(0);
            m=SkinTransform(frame);
        }
        const auto measured=skin.measure(previous,next);
        skin.apply(source,rows,next,posed);
        for (size_t i=0;i<source.size();++i)
            require(encloses(measured.bounds,posed[i].position) &&
                    glm::length(posed[i].position-prior[i].position)<=measured.travel,
                    "DQ support excludes a posed vertex or underestimates displacement");
        previous=next;
        prior.swap(posed);
    }
}

void verifyMath() {
    verifyDualQuaternions();
    verifyTangents();
    rejects([] { SkinWeights::blend({},{0,0,0,0}); });
    rejects([] { SkinWeights::blend({0,1,2,65536},{0,0,0,1}); });
    rejects([] { SkinWeights::blend({},{2,-1,0,0}); });
    rejects([] { SkinWeights::blend({},{1,1,std::numeric_limits<float>::infinity(),1}); });
    rejects([] { auto m = mat4(1); m[1].w = 1; SkinTransform pose(m); });
    rejects([] { SkinTransform pose(mat4(0)); });
    const auto single = SkinWeights::blend({1,3,65535,0},{0,1e-8f,1,0});
    require(single.joint(0) == 65535 && single.weight(0) == 65535 && !single.weight(1),"Incorrect weight packing");

    {
        const std::array<Vertex,1> rest{{{{0,1,0},{0,1,0}}}};
        std::array<Vertex,1> result{};
        std::array<SkinTransform,10> palette{};
        for (size_t i=0;i<palette.size();++i) palette[i].x.w=float(i);
        const std::array rows{SkinWeights::extended(0,5)};
        std::array<SkinElement,5> influences{{{0,.125f},{2,.25f},{4,.375f},{7,.125f},{9,.125f}}};
        SkinSection extended;
        extended.build(rest,{0,10,rows,influences},0,0);
        extended.apply(rest,rows,palette,result);
        require(extended.supports.size()==5 && result[0].position==vec3(4,1,0) &&
                encloses(extended.measure(palette,palette).bounds,result[0].position),
                "A later joint was missing from deformation or its conservative bounds");
        rejects([&]{rows[0].evaluate(palette);});
        rejects([&]{extended.build(rest,{0,10,rows},0,0);});
        for (auto invalid:std::array<SkinElement,5>{{{0,.125f},{10,.125f},{9,-.125f},{9,.25f},
                                                   {9,std::numeric_limits<float>::quiet_NaN()}}}) {
            influences.back()=invalid;
            rejects([&]{extended.build(rest,{0,10,rows,influences},0,0);});
        }
    }

    std::mt19937 rng(627);
    std::uniform_real_distribution<float> distribution(-1.f,1.f);
    auto value = [&] { return distribution(rng); };
    auto random = [&] { return vec3(value(),value(),value()); };
    std::vector<Vertex> source;
    std::vector<SkinWeights> inputs;
    for (unsigned i = 0; i < 96; ++i) {
        source.push_back({random()*25.f,glm::normalize(random()),{value(),value()},{value(),value()}});
        const auto weights = glm::abs(vec4(random(),value()));
        const auto w = SkinWeights::blend({2,0,3,1},weights);
        uint32_t sum = 0;
        for (int j = 0; j < 4; ++j) sum += w.weight(j);
        require(sum == 65535,"Non-convex packed influence");
        inputs.push_back(w);
    }
    SkinSection skin;
    skin.build(source,{0,4,inputs},0,0);
    std::vector<Vertex> out(source), prior(source);
    SkinTransform previous[4], next[4];
    mat4 matrices[4];
    for (int iteration = 0; iteration < 1000; ++iteration) {
        for (int j = 0; j < 4; ++j) {
            auto m = glm::rotate(glm::translate(mat4(1),random()*30.f),value()*1.5f,glm::normalize(random()));
            m = glm::scale(m,vec3(1)+random()*0.4f);
            if (!(iteration%2)) m[0] *= -1.f;
            m[1] += value()*0.2f*m[2];
            matrices[j] = m;
            next[j] = SkinTransform(m);
        }
        const auto measure = skin.measure(previous,next);
        skin.apply(source,inputs,next,out);
        for (size_t i = 0; i < out.size(); ++i) {
            const auto& w = inputs[i];
            mat4 blended(0);
            for (int j = 0; j < 4; ++j)
                blended += (float(w.weight(j))/65535.f)*matrices[w.joint(j)];
            const auto p = vec3(blended*vec4(source[i].position,1));
            const auto n = glm::normalize(glm::transpose(glm::inverse(glm::mat3(blended)))*source[i].normal);
            require(encloses(measure.bounds,out[i].position) &&
                    glm::length(out[i].position-prior[i].position) <= measure.travel,"Skin support excludes vertex travel");
            require(glm::length(out[i].position-p)<0.00005f && glm::dot(n,out[i].normal)>0.99999f &&
                    out[i].uv==source[i].uv && out[i].uv1==source[i].uv1,"Inaccurate affine skin or shading frame");
        }
        std::copy_n(next,4,previous);
        out.swap(prior);
    }
    for (float step:{0x1p-90f,0x1p70f}) {
        SkinTransform start[4],end[4];
        for (auto& m:end) m.x.w=step;
        require(skin.measure(start,end).travel==double(step),"Local units changed joint displacement");
    }
    const SkinTransform singular(glm::scale(mat4(1),vec3(0)));
    require(singular.normal(vec3(0,0,1)) == vec3(0,0,1),"Undefined normal on collapsed joint");
    const SkinTransform flat(glm::scale(mat4(1),vec3(2,3,0)));
    require(flat.point({1,1,1})==vec3(2,3,0) && flat.normal({1,1,1})==vec3(0,0,1) &&
            flat.tangent({1,0,1,-1},{0,0,1})==vec4(1,0,0,-1),"Collapsed surface lost its shading frame");
    const auto turn=glm::rotate(mat4(1),.8f,vec3(0,1,0));
    // The affine determinant can overflow or underflow while the surviving
    // normal has resolvable components. Keep the tangent hand in sync.
    const auto signedScale=[&](int x,int y,int z) {
        for (float sign:{-1.f,1.f}) {
            const vec3 scale(std::ldexp(sign,x),std::ldexp(1.f,y),std::ldexp(1.f,z));
            const SkinTransform scaled(glm::scale(turn,scale));
            const auto n=scaled.normal({0,0,1});
            const auto t=scaled.tangent({1,0,0,-1},n);
            require(glm::dot(n,vec3(turn[2]))>.99999f &&
                    glm::length(t-vec4(sign*vec3(turn[0]),-sign))<1.e-5f,
                    "A valid signed scale reversed or dropped the shading frame");
        }
    };
    for (int exponent:{-120,-90,-70,-60,-55,-52,-50,-49,-44,-24,0,24,40,43,50,70,90,120})
        signedScale(exponent,exponent,exponent);
    signedScale(-120,-60,0);
    signedScale(-120,-52,20);
    signedScale(0,-76,-120);
    signedScale(40,-120,-70);
    signedScale(20,35,-90);
    for (const float scale : {1.e-6f,1.e-24f,1.e12f}) {
        const SkinTransform scaled(glm::scale(turn,vec3(scale,2*scale,0)));
        require(glm::dot(scaled.normal(vec3(0,0,1)),vec3(turn[2]))>.99999f,
                "A surviving surface lost its rotated normal");
    }
}
} // namespace

void checkSkinning() {
    verifyMath();
    std::vector<Vertex> source;
    std::vector<uint32_t> indices;
    std::vector<MeshPrimitive> parts;
    for (unsigned j = 0; j < 3; ++j) {
        const vec3 n(0,0,0.999f);
        const auto z = float(j);
        source.insert(source.end(),{{{0,0,z},n},{{1,0,z},n},{{0,1,z},n}});
        indices.insert(indices.end(),{3*j,3*j+1,3*j+2});
        parts.push_back({{3*j,3},{{0,0,z},{1,1,z}},j});
    }
    const uint32_t selected[]{1,2,0};
    std::vector<SkinWeights> weights{SkinWeights::rigid(0),SkinWeights::rigid(1),
                                    SkinWeights::blend({0,1,0,0},{0.5f,0.5f,0,0})};
    SkinBinding skins[]{{2,2,weights},{0,3,weights}};
    rejects([&] { const SkinBinding duplicate[]{skins[0],skins[0]}; DeformationLayout a(source,indices,parts,selected,duplicate); });
    rejects([&] { const SkinBinding invalid[]{{2,1,weights}}; DeformationLayout a(source,indices,parts,selected,invalid); });
    rejects([&] { const SkinBinding invalid[]{{2,2,std::span(weights).first(2)}}; DeformationLayout a(source,indices,parts,selected,invalid); });
    auto layout = std::make_shared<DeformationLayout>(source,indices,parts,selected,skins);
    weights[1] = SkinWeights::rigid(0);
    require(layout->jointCount()==5 && layout->skinWeights().size()==6 && layout->section(0)->skin.firstJoint==2 &&
            layout->section(2)->skin.firstWeight==0 && !layout->section(1)->skin,"Mismatched palette offsets");
    const MeshAsset mesh{{{0,0,0},{1,1,2}},0,0,3,1};
    {
        // Both float palettes are identical. A native 180-degree relative
        // rotation changes hemisphere between the two clock samples.
        const std::array dualRows{SkinWeights::rigid(0),SkinWeights::extended(0,2,1),SkinWeights::rigid(1)};
        const std::array<SkinElement,2> pair{{{0,.5f},{1,.5f}}};
        const SkinBinding oriented[]{{0,2,dualRows,pair}};
        auto orientedLayout=std::make_shared<DeformationLayout>(source,indices,parts,selected,oriented);
        RenderScene target({mesh},parts,{{{}}},orientedLayout);
        const auto turn=[](double degrees) {
            return glm::rotate(glm::dmat4(1),glm::radians(degrees),glm::dvec3(0,0,1));
        };
        const auto left=turn(45.-1.e-7),right=turn(45.+1.e-7),other=turn(-135.);
        const std::array matrices{SkinTransform(mat4(left)),SkinTransform(mat4(other))};
        require(matrices[0]==SkinTransform(mat4(right)),"The orientation probe needs a shared float frame");
        std::array basis{glm::dmat3(left),glm::dmat3(other)};
        const PoseUpdate edits[]{{0,PoseUpdate::OrientedJoints{matrices,basis}}};
        target.setPose(edits);
        const auto first=target.posedSection(0)[1].position;
        const auto revision=target.poseRevision(0);
        target.setPose(edits);
        require(target.poseRevision(0)==revision,"A repeated orientation advanced transport");
        basis[0]=glm::dmat3(right);
        target.setPose(edits);
        const auto second=target.posedSection(0)[1].position;
        require(target.poseRevision(0)>revision && first.y<-.7f && second.y>.7f &&
                glm::length(first+second)<1.e-6f,"A rounded joint matrix erased a DQ hemisphere change");
        basis[0][0][0]=std::numeric_limits<double>::quiet_NaN();
        rejects([&]{target.setPose(edits);});
        require(target.posedSection(0)[1].position==second,"A rejected joint basis changed the visible pose");
        const PoseUpdate reset[]{{0}};
        target.setPose(reset);
        require(target.posedSection(0)[1].position==source[1].position,"A stale joint basis survived a reset");
    }
    RenderScene scene({mesh},parts,{{{}}},layout);
    const uint32_t bindings[]{0,0,0};
    const auto t = SkinTransform(glm::translate(mat4(1),vec3(0,0,4)));
    const SkinTransform palette[]{SkinTransform{},t};
    const auto parked = scene.worldRevision();
    scene.setSkin(2,palette);
    require(scene.worldRevision()==parked && scene.poseRevision(2)==1,
            "An uninstantiated rig invalidated transport");
    const auto handle = scene.add(0,mat4(1),bindings);
    scene.submitted();
    const auto next = scene.duplicate(handle,glm::scale(mat4(1),vec3(1,1,-2)));
    const auto version = scene.worldRevision();
    scene.setSkin(2,palette);
    const DeformedVertex plane[]{{{0,0,-1},{0,0,1}},{{1,0,-1},{0,0,1}},{{0,1,-1},{0,0,1}}};
    rejects([&] { scene.setDeformation(0,plane); });
    rejects([&] { scene.setSkin(0,palette); });
    rejects([&] { scene.setSkin(1,palette); });
    rejects([&] { scene.directPose(2); });
    SkinTransform invalid[3]{t,t,t};
    invalid[2].x.w = std::numeric_limits<float>::infinity();
    rejects([&] { scene.setSkin(0,invalid); });
    invalid[2] = SkinTransform{};
    invalid[1].x.y = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { scene.setSkin(0,invalid); });
    require(scene.worldRevision()==version && scene.poseRevision(2)==1 && !scene.poseRevision(0) &&
            scene.instance(handle).upper.z>=6 && scene.instance(next).lower.z<=-12,"Incorrect skin edit transaction");

    const auto frozenPose=scene.deformationRevision();
    const auto frozenVisible=scene.visibleDeformationRevision();
    const auto frozenShadow=scene.shadowRevision();
    const auto sceneVersion=scene.revision();
    const SkinTransform unused[]{SkinTransform{},SkinTransform{},t};
    scene.setSkin(0,unused);
    require(scene.jointTransforms()[4]==t && scene.revision()==sceneVersion+1 &&
            scene.worldRevision()==version && scene.poseRevision(0)==0 &&
            scene.deformationRevision()==frozenPose && scene.visibleDeformationRevision()==frozenVisible &&
            scene.shadowRevision()==frozenShadow,"An unweighted joint dirtied geometry");
    scene.setSkin(0,unused);
    require(scene.revision()==sceneVersion+1,"An identical unused joint advanced the scene");
    const PoseUpdate resetUnused[]{{0},{1,std::span(plane)}};
    scene.setPose(resetUnused);
    require(scene.jointTransforms()[4]==SkinTransform{} && scene.poseRevision(0)==0 &&
            scene.deformationRevision()==frozenPose+1,"A mixed pose lost an unused joint edit");
    require(scene.directPose(1)[1].position.z==-1 && scene.posedVertices()[1].position.z==0 &&
            scene.posedVertices()[7].position.z==6 && std::abs(scene.posedVertices()[8].position.z-4)<0.00004f,
            "Incorrect mixed skin and direct streams");
    const auto hierarchy = TriangleHierarchy::build(source,indices,parts);
    DeformationRefit refit;
    refit.build(*layout,hierarchy);
    std::vector<HierarchyNode> staged(refit.size());
    refit.evaluate(scene.posedVertices(),staged);
    bool found = false;
    for (const auto& range : refit.ranges()) {
        auto slot = hierarchy.roots[2].node-range.destination;
        if (slot < range.count) found = staged[range.first+slot].upper.z==6;
    }
    require(found,"Software refit missed skinned triangle");
    scene.resetDeformation(2);
    require(scene.posedVertices()[7].position == source[7].position && scene.posedVertices()[7].normal == source[7].normal &&
            scene.instance(handle).upper.z == 2 && scene.instance(handle).lower.z == -1,"Failed to restore bind pose");
    WorkBatch workers(3);
    const SkinTransform branch[]{t,t,SkinTransform{}};
    const PoseUpdate edits[]{{1},{2,std::span(palette)},{0,std::span(branch)}};
    const PoseUpdate duplicate[]{{1},{1,std::span(plane)}};
    const PoseUpdate bad[]{{1},{2,std::span(palette)},{0,std::span(invalid)}};
    scene.setPose({},&workers);
    const auto frozen = scene.deformationRevision();
    rejects([&] { scene.setPose(duplicate,&workers); });
    rejects([&] { scene.setPose(bad,&workers); });
    const auto large = scene.duplicate(handle,glm::scale(mat4(1),vec3(1,1,6e37f)));
    const auto frozenWorld = scene.worldRevision();
    rejects([&] { scene.setPose(edits,&workers); });
    require(scene.deformationRevision()==frozen && scene.worldRevision()==frozenWorld &&
            scene.directPose(1)[1].position.z==-1 && scene.instance(handle).upper.z==2 &&
            std::ranges::all_of(scene.jointTransforms(),[](const auto& m) { return m == SkinTransform{}; }),
            "Partial commit after a failed pose batch");
    scene.remove(large);
    const auto world = scene.worldRevision(), shadow = scene.shadowRevision();
    scene.setPose(edits,&workers);
    require(scene.worldRevision()==world+1 && scene.shadowRevision()==shadow+1 &&
            scene.deformationRevision()==frozen+1 && scene.poseRevision(0)==frozen+1 &&
            scene.poseRevision(1)==frozen+1 && scene.poseRevision(2)==frozen+1 &&
            scene.recordRevision(next.slot)==scene.revision() && scene.instance(next).lower.z<=-12 &&
            scene.posedVertices()[1].position.z==4 && scene.posedVertices()[4].position.z==1 &&
            scene.posedVertices()[7].position.z==6,"Batched pose and instance bounds disagree");
    scene.setPose(edits);
    require(scene.worldRevision()==world+1,"An identical pose advanced world history");
    // The second input overlaps the first destination. Read all inputs as
    // they were on entry, including spans borrowed from the scene itself.
    const auto original = scene.jointTransforms();
    const PoseUpdate swap[]{{2,original.subspan(2,2)},{0,original.first(3)}};
    scene.setPose(swap,&workers);
    const SkinTransform expected[]{t,t,SkinTransform{},t,t};
    require(std::ranges::equal(scene.jointTransforms(),expected) && scene.poseRevision(1)==frozen+1 &&
            scene.posedVertices()[0].position.z==0 && scene.posedVertices()[6].position.z==6,
            "Pose batch consumed overwritten input or marked untouched sections dirty");
    const PoseUpdate restore[]{{0},{1},{2}};
    scene.setPose(restore,&workers);
    require(scene.instance(handle).upper.z==2 && scene.instance(handle).lower.z==0 &&
            scene.posedVertices()[6].position==source[6].position,"Pose reset did not restore all sections");
    // A light should only need CPU positions from its own section.
    // The full CPU fallback must still resolve both pending palettes.
    RenderScene emitters({mesh},parts,{{{}},{{},true,false,0,false,true}},layout);
    const auto light = emitters.add(0,mat4(1),std::array{1u,0u,0u});
    const auto cpu = emitters.posedVertices();
    emitters.setPose(edits);
    EmitterGeometry lamps;
    lamps.add(0,parts[0].range,source,indices);
    lamps.add(1,parts[1].range,source,indices);
    auto rig = lamps.build(emitters,vec3(120),15);
    require(rig.sources.size()==1 && rig.sources[0].position.z==4 && cpu[0].position.z==4 &&
            cpu[7].position.z==2,"A mesh light skinned unrelated actors");
    emitters.setMaterial(light,0,0);
    emitters.setMaterial(light,1,1);
    emitters.setDeformation(1,plane);
    rig = lamps.build(emitters,vec3(120),15);
    require(rig.sources.size()==1 && rig.sources[0].position.z==-1 && cpu[7].position.z==2,
            "A direct emitter skinned unrelated actors");
    require(emitters.posedVertices()[7].position.z==6 && cpu[0].position.z==4,
            "The CPU fallback missed pending skin changes");
    std::cout << "Validated 96,000 affine blends, 24,576 dual quaternion samples, atomic poses, support bounds and skinned software refits\n";
}
