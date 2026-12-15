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
        lattice();
    } catch (const std::exception& e) {
        std::cerr << "Cloth test failed: " << e.what() << '\n';
        return 1;
    }
}
