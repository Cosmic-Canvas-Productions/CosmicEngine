#pragma once

#include <Scene/Document.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <stdexcept>

namespace scene_test {
using namespace cosmic::scene;
inline void check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

template<class Error = std::logic_error>
void reject(auto operation) {
    try { operation(); }
    catch (const Error&) { return; }
    throw std::runtime_error("Invalid scene operation succeeded");
}

inline glm::mat4 pose(float x, float y = 0, float z = 0) {
    return glm::translate(glm::mat4(1),glm::vec3(x,y,z));
}

inline Document example() {
    // Intentionally unsorted, with a large asset ID and one shared mesh.
    Document doc{17};
    doc.objects.push_back({{4,1,pose(0)},"First",Mesh{UINT64_MAX,{301}}});
    doc.objects.push_back({{2,1,pose(0,0,4)},"Camera",{},Camera{1.04f}});
    doc.objects.push_back({{1,0,pose(0)},"Root"});
    doc.objects.push_back({{5,1,pose(3)},"Second",Mesh{UINT64_MAX,{302}}});
    doc.objects.push_back({{3,1,pose(1,2,2)},"Key light",{},{},PointLight{{40,60,55},12,.1f}});
    return doc;
}

} // namespace scene_test
