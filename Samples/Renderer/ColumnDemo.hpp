#pragma once

#include <Renderer/RenderScene.hpp>
#include <string>

struct ColumnDemo {
    cosmic::InstanceHandle source{}, copy{};
    int step{};

    void advance(cosmic::RenderScene& scene);
    void animate(cosmic::RenderScene& scene, double seconds);
    void testFrame(int frame, cosmic::RenderScene& scene, cosmic::SceneStats stats, const cosmic::View& view, bool mappedSun);
    static std::string capturePath(const char* base, int frame);
    static void verify(const char* base);
};
