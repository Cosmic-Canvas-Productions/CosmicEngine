#include <Renderer/Emitters.hpp>
#include <Renderer/Deformation.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace cosmic;
using glm::vec3;
using glm::mat4;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class T>
void rejects(T action) {
    try { action(); } catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("Accepted invalid deformation");
}

bool encloses(Bounds b, vec3 p) {
    return glm::all(glm::greaterThanEqual(p,b.lower-0.00001f)) &&
           glm::all(glm::lessThanEqual(p,b.upper+0.00001f));
}

void morphStreams() {
    using glm::vec2;
    using glm::vec4;
    const std::array<Vertex,3> face{{
        {{0,0,0},{0,0,1},{0,0}},{{1,0,0},{0,0,1},{1,0}},{{0,1,0},{0,0,1},{0,1}}
    }};
    std::vector<Vertex> source(face.begin(),face.end());
    source.insert(source.end(),face.begin(),face.end());
    const std::array indices{0u,1u,2u,3u,4u,5u};
    const Bounds bounds{{0,0,0},{1,1,0}};
    const std::vector<MeshPrimitive> parts{{{0,3},bounds,0},{{3,3},bounds,1}};
    const std::array selected{1u,0u};
    std::vector<vec4> tangents(3,vec4(1,0,0,-1)), colors(3,vec4(1));
    std::vector<vec2> extra(9,vec2(.125f));
    const MorphAttributes rest{tangents,colors,extra};
    const std::array bind{MorphBinding{1,rest},MorphBinding{0,rest}};
    const std::span<const SkinBinding> noSkin;
    for (int fault=0;fault<4;++fault) {
        auto wrong=bind;
        if (!fault) wrong[1].primitive=1;
        if (fault==1) wrong[1].rest.tangents=std::span(tangents).first(2);
        if (fault==2) wrong[1].rest.colors=std::span(colors).last(1);
        if (fault==3) wrong[1].rest.additionalUV=std::span(extra).first(8);
        rejects([&] { DeformationLayout invalid(source,indices,parts,selected,noSkin,wrong); });
    }
    const auto layout=std::make_shared<DeformationLayout>(source,indices,parts,selected,noSkin,bind);
    const MeshAsset mesh{bounds,0,0,2,5};
    RenderScene scene({mesh},parts,{{{}},{{},true,false,0,false,true}},layout);
    const auto handle=scene.add(0,mat4(1),std::array{1u,0u});
    scene.submitted();
    const auto emission=scene.emissionRevision(), shadow=scene.shadowRevision();
    auto vertices=face;
    vertices[0].uv={.5f,.125f};
    vertices[2].uv1={-.25f,1.25f};
    colors[0]={.125f,.5f,.75f,1};
    tangents[1]={0,1,0,1};
    extra[7]={1,2};
    const PoseUpdate painted{0,PoseUpdate::Morph{vertices,rest}};
    PoseWorkspace storage;
    scene.setPose({&painted,1},storage);
    require(scene.meshChanges()[0].appearanceRevision==1 && scene.meshChanges()[0].travel==0 &&
            scene.emissionRevision()==emission+1 && scene.shadowRevision()==shadow+1 &&
            scene.morphAttributes(0).additionalUV[7]==extra[7] && scene.morphAttributes(1).colors[0]==vec4(1),
            "A shading-only morph lost its revision, attributes or slot isolation");
    scene.setPose({&painted,1},storage);
    require(scene.deformationRevision()==1,"Repeated morph invalidated the pose");
    MaterialLights lights({vec3(0),vec3(1)},[&](uint32_t,uint32_t) {
        return EmittingSection{face,std::span(indices).first(3)};
    },{0.f,1.f});
    Lighting result;
    lights.bind(scene,result);
    require(result.emitterPaint.size()==1 && result.emitterPaint[0].a.uv==vertices[0].uv &&
            result.emitterPaint[0].a.tint.x==glm::packUnorm2x16(vec2(colors[0])),
            "Emission sampled bind UVs or tint after a morph");

    vertices[0].position.z=2;
    const std::array swapIn{painted,PoseUpdate{1,PoseUpdate::Morph{face,rest}}};
    for (int fault=0;fault<7;++fault) {
        auto bad=swapIn;
        auto& next=std::get<PoseUpdate::Morph>(bad[1].data);
        auto broken=face;
        auto tint=colors, frame=tangents;
        auto uv=extra;
        const auto nan=std::numeric_limits<float>::quiet_NaN();
        if (!fault) next.vertices={};
        if (fault==1) next.attributes.additionalUV=std::span(uv).first(6);
        if (fault==2) { broken[2].uv1.y=nan; next.vertices=broken; }
        if (fault==3) { uv[8].x=nan; next.attributes.additionalUV=uv; }
        if (fault==4) { tint[2].z=-1; next.attributes.colors=tint; }
        if (fault==5) { frame[1].w=0; next.attributes.tangents=frame; }
        if (fault==6) next.attributes.colors={};
        rejects([&] { scene.setPose(bad,storage); });
        require(scene.deformationRevision()==1 && scene.instance(handle).upper.z==0 &&
                scene.posedSection(0)[0].position.z==0 && scene.morphAttributes(1).colors[0]==vec4(1),
                "A failed morph batch changed geometry, color or bounds");
    }
    scene.setPose({&painted,1},storage);
    const auto live=[&](uint32_t id) { return PoseUpdate::Morph{scene.posedSection(id),scene.morphAttributes(id)}; };
    const std::array exchange{PoseUpdate{0,live(1)},PoseUpdate{1,live(0)}};
    scene.setPose(exchange,storage);
    const auto moved=live(1);
    require(scene.posedSection(0)[0].position.z==0 && scene.instance(handle).upper.z==2 &&
            moved.vertices[0].position.z==2 && moved.vertices[2].uv1==vertices[2].uv1 &&
            moved.attributes.tangents[1]==tangents[1] && moved.attributes.colors[0]==colors[0] &&
            moved.attributes.additionalUV[7]==extra[7],"Borrowed morph streams corrupted a simultaneous swap");
    scene.resetDeformation(1);
    require(scene.instance(handle).upper.z==0 && scene.posedSection(1)[2].uv1==vec2(0) &&
            scene.morphAttributes(1).colors[0]==vec4(1) && scene.morphAttributes(1).tangents[1]==vec4(1,0,0,-1) &&
            scene.morphAttributes(1).additionalUV[7]==vec2(.125f),"Morph reset missed a bind attribute");
    // Flipping a sheet across its own plane can leave its vertices and
    // shading frame unchanged. All material sections must agree atomically.
    const std::array reflect{PoseUpdate{0,live(0),true},PoseUpdate{1,live(1),true}};
    const auto revision=scene.deformationRevision(),world=scene.worldRevision();
    rejects([&] { scene.setPose(std::span(reflect).first(1),storage); });
    require(scene.deformationRevision()==revision && scene.worldRevision()==world &&
            !scene.instance(handle).lower.w,"A partial reflection changed the mesh");
    scene.setPose(reflect,storage);
    require(scene.meshChanges()[0].appearanceRevision==revision+1 && scene.worldRevision()==world+1 &&
            scene.instance(handle).lower.w<0,"A winding-only edit did not invalidate lighting");
    scene.setPose(reflect,storage);
    require(scene.deformationRevision()==revision+1,"An unchanged reflection invalidated the pose");
    rejects([&] { scene.resetDeformation(1); });
    const std::array reset{PoseUpdate{0},PoseUpdate{1}};
    scene.setPose(reset,storage);
    require(!scene.instance(handle).lower.w,"A full reset retained the reflected winding");
    // The animation payload retains every accessor row, while culling
    // and authored bounds use the indexed triangles.
    const std::array gaps{0u,2u,4u};
    const std::array solo{0u};
    const std::array stream{MorphBinding{0}};
    const auto single=std::span(parts).first(1);
    auto sparse=std::make_shared<DeformationLayout>(source,gaps,single,solo,noSkin,stream);
    for (float step:{0x1p-90f,0x1p70f}) {
        RenderScene panel({{bounds,0,0,1,1}},{parts.front()},{{{}}},sparse);
        auto frame=source;
        frame[2].position.z=step;
        const PoseUpdate morph{0,PoseUpdate::Morph{std::span(frame).first(5)}};
        panel.setPose({&morph,1});
        require(panel.meshChanges()[0].travel==double(step),"Local units changed morph displacement");
    }
    RenderScene isolated({{bounds,0,0,1,1}},{parts.front()},{{{}}},sparse);
    const auto object=isolated.add(0,mat4(1),solo);
    source[1].position.z=9000;
    source[2].position.z=1;
    const PoseUpdate change{0,PoseUpdate::Morph{std::span(source).first(5)}};
    isolated.setPose({&change,1});
    require(isolated.instance(object).upper.z==1 && isolated.posedSection(0)[1].position.z==9000,
            "Dormant morph rows contaminated indexed culling bounds");
}
} // namespace

void checkDeformation() {
    morphStreams();
    // Deform two isolated sheets. A rigid primitive between the two spans
    // tests addressing in vertex memory and the software acceleration tree.
    std::vector<Vertex> source;
    std::vector<uint32_t> indices;
    std::vector<MeshPrimitive> parts;
    for (unsigned sheet = 0; sheet < 3; ++sheet) {
        auto first = uint32_t(indices.size());
        for (int j = 0; j <= 8; ++j) for (int i = 0; i <= 8; ++i) {
            uint32_t k = uint32_t(source.size());
            source.push_back({vec3(float(i),float(j),float(sheet)),vec3(0,0,1),{float(i)/8,float(j)/8}});
            if (i && j) indices.insert(indices.end(),{k-10,k-9,k,k-10,k,k-1});
        }
        parts.push_back({{first,uint32_t(indices.size())-first},{{0,0,float(sheet)},{8,8,float(sheet)}},sheet});
    }
    const uint32_t ids[]{2,0};
    auto layout = std::make_shared<DeformationLayout>(source,indices,parts,ids);
    require(!layout->section(1) && layout->section(2)->firstVertex == 162 && layout->rest(0).size() == 81,
            "Incorrect bind vertex slices");
    rejects([&]{ layout->rest(1); });
    rejects([&]{ const uint32_t duplicate[]{2,2}; DeformationLayout invalid(source,indices,parts,duplicate); });
    {
        auto copy = indices;
        copy[parts[1].range.firstIndex] = 0;
        rejects([&]{ layout->validate(source,copy); });
        std::swap(copy[0],copy[1]);
        rejects([&]{ layout->validate(source,copy); });
        auto vertices = source;
        vertices[0].position.x = 2;
        rejects([&]{ layout->validate(vertices,indices); });
    }
    const MeshAsset mesh{{{0,0,0},{8,8,2}},0,0,3,1};
    RenderScene scene({mesh},parts,{{{}},{{},true,false,0,false,true}},layout);
    const auto origin = mat4(1);
    const uint32_t bindings[]{0,0,0};
    auto a = scene.add(0,origin,bindings);
    auto mirror = glm::scale(glm::translate(origin,{7,-3,1}),{-1.6f,2,0.5f});
    mirror[2].x = 0.45f;
    const auto b = scene.duplicate(a,mirror);
    scene.submitted();
    const auto topology = scene.topologyRevision(), shadow = scene.shadowRevision();
    const auto motion = glm::translate(origin,{0,0,3});
    scene.setTransform(a,motion);
    std::vector<DeformedVertex> changed;
    for (auto v : layout->rest(0))
        changed.push_back({v.position+vec3(0,0,-0.75f*v.position.x),glm::normalize(vec3(0.75f,0,1))});
    rejects([&]{ scene.setDeformation(1,changed); });
    rejects([&]{ scene.setDeformation(0,std::span(changed).first(80)); });
    auto invalid = changed;
    invalid.back().position.x = std::numeric_limits<float>::quiet_NaN();
    rejects([&]{ scene.setDeformation(0,invalid); });
    invalid.back() = {{},{}};
    rejects([&]{ scene.setDeformation(0,invalid); });
    require(!scene.deformationRevision() && scene.posedVertices()[1].position == source[1].position,
            "Partial mutation after rejected shape");
    scene.setDeformation(0,changed);
    require(scene.motionHistoryValid(),"A moving opaque pose lost its previous positions");
    require(scene.instance(a).previous == origin && scene.instance(a).world == motion &&
            scene.instance(b).previous == mirror && scene.topologyRevision() == topology &&
            scene.shadowRevision() == shadow+2 && !scene.emissionRevision() && scene.poseRevision(0) == 1 &&
            scene.meshChanges()[0].travel >= 6,"Pose lost transform history or invalidated unrelated state");
    const auto firstPose = scene.meshChanges()[0].deformable;
    require(firstPose && firstPose->lower.z == -6 && firstPose->upper.z == 2,
            "Section envelope must include unchanged movable sheets");
    for (auto handle : {a,b}) {
        const auto& instance = scene.instance(handle);
        for (auto v : changed)
            require(encloses({vec3(instance.lower),vec3(instance.upper)},vec3(instance.world*glm::vec4(v.position,1))),
                    "Deformed instance outside world bounds");
    }
    const auto stable = scene.worldRevision();
    scene.setDeformation(0,changed);
    require(stable == scene.worldRevision(),"Identical pose invalidated transport");
    scene.setMaterial(a,0,1);
    const auto emission = scene.emissionRevision();
    EmitterGeometry lights;
    lights.add(0,parts[0].range,source,indices);
    auto rig = lights.build(scene,vec3(120),15);
    require(rig.sources.size() == 1 && std::abs(rig.sources[0].position.z) < 1e-5f,
            "Mesh light ignored deformed geometry");

    {
        RenderScene overlay({mesh},parts,{{{}},{{},false,true}},layout);
        overlay.add(0,origin,std::array{1u,0u,0u});
        overlay.submitted();
        overlay.setDeformation(0,changed);
        require(!overlay.motionHistoryValid(),"Posed overlay retained opaque motion history");
        require(overlay.overlayMotion().size()==2 && overlay.overlayMotion().back().lower.z<=-6.f,
                "Posed overlay omitted its new extent");
        overlay.submitted();
        overlay.resetDeformation(0);
        require(overlay.overlayMotion().size()==2 && overlay.overlayMotion().front().lower.z<=-6.f,
                "Restored overlay omitted its old extent");
    }

    const auto hierarchy = TriangleHierarchy::build(source,indices,parts);
    DeformationRefit refit;
    refit.build(*layout,hierarchy);
    std::vector<HierarchyNode> staged(refit.size());
    auto updated = hierarchy.nodes;
    refit.evaluate(scene.posedVertices(),staged);
    // Refit either end of the layout in isolation. Unrelated nodes
    // must not be touched, even in the CPU scratch used by other batches.
    for (size_t i = 0; i < layout->sections().size(); ++i) {
        const auto& section = layout->sections()[i];
        const auto local = scene.posedSection(section.primitive);
        std::vector<HierarchyNode> sparse(refit.size());
        for (auto& n : sparse) n.first = UINT32_MAX;
        rejects([&]{ refit.evaluateSection(i,local.subspan(1),sparse); });
        rejects([&]{ refit.evaluateSection(i,local,std::span(sparse).subspan(1)); });
        const auto copies = refit.evaluateSection(i,local,sparse);
        bool hasRoot = false;
        for (const auto& copy : copies) {
            for (uint32_t j = 0; j < copy.count; ++j) {
                hasRoot |= copy.destination+j == hierarchy.roots[section.primitive].node;
                const auto& expected = staged.at(copy.first+j);
                auto& node = sparse.at(copy.first+j);
                require(node.first == expected.first && node.count == expected.count &&
                        node.lower == expected.lower && node.upper == expected.upper,
                        "Partial refit differs from the full hierarchy");
                node.first = UINT32_MAX;
            }
        }
        require(hasRoot,"Section refit missed the root");
        for (const auto& n : sparse) require(n.first == UINT32_MAX,"Partial refit wrote an unrelated node");
    }
    for (auto range : refit.ranges()) {
        for (uint32_t j = 0; j < range.count; ++j) {
            const auto& node = staged[range.first+j];
            auto& destination = updated.at(range.destination+j);
            require(node.first == destination.first && node.count == destination.count,"Refit changed topology");
            destination = node;
        }
    }
    require(refit.ranges().size() == 2 && updated[hierarchy.roots[1].node].upper.z == 1,
            "Software refit overwrote rigid geometry");
    auto check = [&](auto& recurse, uint32_t address) -> void {
        const auto& n = updated.at(address);
        if (!n.count) {
            for (auto c : {n.first,n.first+1}) {
                require(encloses(n.box(),updated.at(c).lower) && encloses(n.box(),updated.at(c).upper),
                        "Refitted branch excludes child");
                recurse(recurse,c);
            }
            return;
        }
        for (uint32_t j = 0; j < n.count; ++j) {
            uint32_t tri = hierarchy.triangles.at(n.first+j);
            for (int k = 0; k < 3; ++k)
                require(encloses(n.box(),changed.at(indices.at(3*tri+k)).position),"Refit excludes geometry");
        }
    };
    check(check,hierarchy.roots[0].node);
    require(updated[hierarchy.roots[0].node].lower.z == -6,"Incorrect deformed root bounds");
    scene.resetDeformation(0);
    require(scene.emissionRevision() == emission+1 && scene.primitive(0).bounds.lower.z == 0 &&
            scene.instance(b).lower.z == 1 && scene.posedVertices()[7].uv == source[7].uv &&
            scene.posedVertices()[7].normal == source[7].normal,"Failed to restore bind pose");
    // Put both movable sheets below the rigid one. Only the complete
    // instance needs to cover that fixture on a deformation-only edit.
    scene.setDeformation(2,changed);
    const auto secondPose = scene.meshChanges()[0].deformable;
    require(secondPose && secondPose->lower.z == -6 && secondPose->upper.z == 0 &&
            scene.instance(a).upper.z == 4 && firstPose->upper.z == 2,
            "Mixed mesh exposed the wrong visibility or instance bounds");
    // The two instances share a pose. Hiding an emitting copy must
    // leave the other copy's shadows live without relighting the lamp.
    scene.setVisible(a,false);
    const auto parkedLight = scene.emissionRevision(), visibleShadow = scene.shadowRevision();
    scene.setDeformation(0,changed);
    require(scene.emissionRevision()==parkedLight && scene.shadowRevision()==visibleShadow+1,
            "Hidden emitter changed illumination for a visible sibling");
    scene.setVisible(b,false);
    const auto parkedWorld = scene.worldRevision(), parkedShadow = scene.shadowRevision();
    const auto hiddenRevision = scene.deformationRevision();
    scene.resetDeformation(0);
    scene.resetDeformation(2);
    require(scene.worldRevision()==parkedWorld && scene.shadowRevision()==parkedShadow &&
            scene.emissionRevision()==parkedLight && scene.deformationRevision()==hiddenRevision+2 &&
            scene.instance(a).lower.z==3 && scene.instance(a).upper.z==5,
            "Hidden pose invalidated transport or lost current bounds");
    scene.setVisible(a,true);
    require(scene.worldRevision()==parkedWorld+1 && scene.emissionRevision()==parkedLight+1 &&
            scene.shadowRevision()==parkedShadow+1,"Showing a posed emitter failed to publish lighting");
    std::cout << "Deformable streams, shared bounds, mesh lights and " << staged.size()
              << " software nodes passed\n";
}
