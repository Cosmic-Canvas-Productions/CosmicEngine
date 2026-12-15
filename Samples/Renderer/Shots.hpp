#pragma once
#include "Sponza.hpp"
#include <filesystem>
#include <optional>

struct CameraTrack {
    bool play{};
    std::optional<double> startSeconds;
    std::optional<glm::vec3> eye, target;
    std::optional<float> verticalDegrees;
    unsigned fps = 30;
    static constexpr int shotSeconds = 6;
    static constexpr int shotCount = 5;

    struct Time {
        double seconds, camera, scene;
    };
    Time exposure(const cosmic::ExposureSlice& slice, double fraction,
                  std::optional<double> sceneCenter, bool animated) const;

    bool configured() const;
    void validate() const;
    FlyCamera camera(int preset) const;
    int sample(double seconds, FlyCamera& camera) const;
};

std::string framePath(const std::filesystem::path& directory, unsigned index, bool linear = false);
