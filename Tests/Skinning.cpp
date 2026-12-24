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

void verifyMath() {
    rejects([] { SkinWeights::blend({},{0,0,0,0}); });
    rejects([] { SkinWeights::blend({0,1,2,65536},{0,0,0,1}); });
    rejects([] { SkinWeights::blend({},{2,-1,0,0}); });
    rejects([] { SkinWeights::blend({},{1,1,std::numeric_limits<float>::infinity(),1}); });
    rejects([] { auto m = mat4(1); m[1].w = 1; SkinTransform pose(m); });
    rejects([] { SkinTransform pose(mat4(0)); });
    const auto single = SkinWeights::blend({1,3,65535,0},{0,1e-8f,1,0});
    require(single.joint(0) == 65535 && single.weight(0) == 65535 && !single.weight(1),"Incorrect weight packing");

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
    SkinTransform singular;
    singular.x = singular.y = singular.z = vec4(0);
    require(singular.normal(vec3(0,0,1)) == vec3(0,0,1),"Undefined normal on collapsed blend");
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
    invalid[1].x = {};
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
    std::cout << "Validated 96,000 affine blends, atomic poses, support bounds and skinned software refits\n";
}
