#include <Simulation/Cloth.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace cosmic::simulation;
using glm::vec3;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void rejects(auto call) {
    try { call(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("Invalid cloth input accepted");
}

void membrane() {
    // A nonrectangular strip with unequal triangles and a folded tip.
    const std::array<vec3,5> bind{{{0,0,0},{.4f,0,0},{0,-.4f,0},{.38f,-.5f,.03f},{.08f,-.7f,.13f}}};
    const std::array<uint32_t,9> faces{0,1,2,2,3,1,2,3,4};
    const std::array<uint8_t,5> pinned{1,1,0,0,0};
    ClothPatch sheet(bind,faces,pinned);
    const vec3 calm{}, wind{0,0,2};
    for (unsigned i=0;i<60;++i) sheet.advance({&calm,1},calm);
    for (size_t i=0;i<bind.size();++i)
        check(glm::distance(sheet.positions()[i],bind[i])<1e-5f,"Rest folds changed without an applied force");
    const ClothSphere ball{bind[4],.08f};
    const ClothPlane wall{{0,0,1},-.04f};
    auto play=[&] {
        sheet.reset();
        auto targets=bind;
        for (unsigned i=0;i<480;++i) {
            targets[0].y=targets[1].y=std::sin(float(i)*.01f)*.08f;
            sheet.advance({&wind,1},{0,-9.81f,0},{&wall,1},{&ball,1},targets);
            const auto ps=sheet.positions();
            check(ps[0]==targets[0] && ps[1]==targets[1],"Moving cloth anchors drifted");
            for (auto v:ps.subspan(2))
                check(glm::distance(v,ball.center)>=ball.radius-1e-6f && glm::length(v)<2,"Cloth sphere contact or stability failure");
        }
        check(sheet.positions()[4].z>bind[4].z,"No response to transverse air");
        return std::vector<vec3>(sheet.positions().begin(),sheet.positions().end());
    };
    check(play()==play(),"Triangulated cloth replay changed");
    rejects([&] { ClothPatch invalid(bind,faces,std::span(pinned).first(3)); });
    rejects([&] { auto bad=faces;bad[7]=19;ClothPatch invalid(bind,bad,pinned); });
    rejects([&] { auto bad=faces;bad[6]=1;bad[7]=3;bad[8]=2;ClothPatch invalid(bind,bad,pinned); });
    rejects([&] { const ClothSphere invalid{bind[0],0};sheet.advance({&calm,1},calm,{},{&invalid,1}); });
    rejects([&] { sheet.advance({&calm,1},calm,{},{},std::span(bind).first(1)); });
}

void pressure() {
    // At rest on a flat sheet, each free vertex has a lumped mass
    // proportional to its projected triangle area. Test normal pressure
    // analytically, including sign, on both windward sides.
    std::array<vec3,12> flat;
    for (int i = 0; i < 12; ++i) flat[i] = {0.1f*(i%3),-0.1f*(i/3),0};
    ClothMaterial m;
    m.bending = {0,0};
    ClothPatch cloth(3,4,flat,false,m);
    check(std::abs(cloth.totalMass()-m.massPerArea*0.06f)<1e-7f,"Wrong areal mass");
    for (float speed : {-3.f,0.f,3.f}) {
        cloth.reset();
        const vec3 wind{0,0,speed};
        cloth.advance({&wind,1},vec3(0));
        const float dz = 0.5f*1.225f*m.pressure*speed*std::abs(speed)*cloth.step*cloth.step/m.massPerArea;
        for (size_t i = 0; i < flat.size(); ++i)
            check(std::abs(cloth.positions()[i].z - (i<3 ? 0.f : dz))<2e-7f,"Inconsistent two-sided wind force");
    }
    rejects([&] { ClothPatch invalid(2,7,flat,false); });
    rejects([&] { ClothPatch invalid(3,4,flat,false,{.massPerArea=0.f}); });
    rejects([&] { cloth.advance({},vec3(0)); });
    rejects([&] { cloth.advance({flat.data(),2},vec3(0)); });
    const auto old = flat[4];
    flat[4] = flat[0];
    rejects([&] { ClothPatch invalid(3,4,flat,false); });
    flat[4] = old;
    ClothPlane p{{0,1.3f,0},1};
    rejects([&] { cloth.advance(flat,vec3(0),{&p,1}); });
}

void lattice() {
    constexpr uint32_t w = 25, h = 21;
    std::vector<vec3> wave;
    for (uint32_t j = 0; j < h; ++j)
        for (uint32_t i = 0; i < w; ++i)
            wave.push_back({i*0.05f,-0.13f*j,0.036f*std::sin(1.05f*i)*float(j)/(h-1)});
    const ClothPlane wall{{0,0,1},-0.15f};
    const vec3 gravity{0,-9.80665f,0};
    std::vector<vec3> field(w*h);
    ClothPatch cloth(w,h,wave,false);
    float maxZ = 0, minZ = 1, maxStretch = 1;
    auto run = [&] {
        for (int frame = 0; frame < 5*int(cloth.frequency); ++frame) {
            const float t = float(frame)*cloth.step;
            const float speed = 3.6f*std::sin(3*t);
            for (size_t i = 0; i < field.size(); ++i)
                field[i] = {1.f,wave[i].z,speed+0.5f*std::sin(t*12 + wave[i].y*4)};
            cloth.advance(field,gravity,{&wall,1});
            const auto x = cloth.positions();
            for (size_t i = 0; i < x.size(); ++i) {
                if (i<w) check(x[i]==wave[i] && cloth.velocities()[i] == vec3(0),"Unpinned a fixed attachment");
                check(glm::length(x[i]) < 4 && x[i].z >= wall.offset-1e-6f,"Nonfinite position, runaway or penetration");
                maxZ = std::max(maxZ,x[i].z);
                minZ = std::min(minZ,x[i].z);
                if (i>=w)
                    maxStretch = std::max(maxStretch,glm::distance(x[i],x[i-w])/glm::distance(wave[i],wave[i-w]));
            }
        }
        return std::vector<vec3>(cloth.positions().begin(),cloth.positions().end());
    };
    const auto first = run();
    cloth.reset();
    check(run()==first,"Fixed-step cloth replay mismatch");
    std::cout << "Cloth Z range " << minZ << ".." << maxZ << ", peak warp strain " << maxStretch-1 << '\n';
    check(maxZ > 0.3f && minZ < -0.149f && maxStretch < 1.08f,"Missing sway, wall response or tensile restraint");

    ClothPatch sail(w,h,wave,true);
    for (unsigned i = 0; i < 300; ++i) sail.advance(field,gravity);
    for (size_t i = 0; i < w; ++i)
        check(sail.positions()[i] == wave[i] && sail.positions()[wave.size()-1-i] == wave[wave.size()-1-i],
              "Slipped canopy edge");
}
} // namespace

int main() {
    try {
        pressure();
        membrane();
        lattice();
    } catch (const std::exception& e) {
        std::cerr << "Cloth test failed: " << e.what() << '\n';
        return 1;
    }
}
