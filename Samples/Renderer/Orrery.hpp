#pragma once

#include <Renderer/Renderer.hpp>
#include <vector>

class Orrery {
public:
    Orrery();
    cosmic::Geometry geometry() const { return {vertices, indices}; }
    std::vector<cosmic::Draw> pose(float time) const;

private:
    struct Part {
        cosmic::MeshRange mesh;
        glm::vec4 material;
        int joint;
        glm::vec3 offset;
        float scale;
    };
    void add(cosmic::MeshRange mesh, glm::vec4 material, int joint = 0,
             glm::vec3 offset = {}, float scale = 1);
    cosmic::MeshRange sphere(int rings, int slices);
    cosmic::MeshRange band(float radius, float width, float thickness,
                           int ticks = 1, float coverage = 1);

    std::vector<cosmic::Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<Part> parts;
};
