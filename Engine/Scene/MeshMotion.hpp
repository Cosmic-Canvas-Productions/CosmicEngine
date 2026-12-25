#pragma once

#include <glm/vec3.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cosmic::scene {

// SI units in world space. A positive radius identifies a sphere.
// Otherwise the normal and offset define a plane.
struct FabricContact {
    glm::vec3 normal{0,1,0}, center{};
    float offset{}, radius{}, friction=.38f;
    bool operator==(const FabricContact&) const = default;
};

struct MeshMotion {
    enum class Kind : uint32_t { Wind, Cloth };
    Kind kind{};
    // Signed direction from fixed to free in mesh space. A fraction of
    // zero pins the minimum. A negative fraction selects explicit pins only.
    glm::vec3 axis{0,1,0};
    float anchored{};
    std::vector<uint32_t> pins;
    glm::vec3 wind{};
    bool sceneWind{}, weld=true;
    float gust{}, frequency=.4f, wavelength=8.f;
    float flexibility=.03f, exponent=2.f;
    glm::vec3 gravity{0,-9.81f,0};
    float massPerArea=.32f, stretch=3200.f, bending=.006f;
    float damping=.62f, pressure=1.05f, skinFriction=.035f;
    std::vector<FabricContact> contacts;

    void validate() const;
    size_t storageBytes() const noexcept;
    std::string encode() const;
    static MeshMotion decode(std::string_view bytes);
    bool operator==(const MeshMotion&) const = default;
};

// Most objects are rigid. Immutable settings can be shared by undo history,
// the play world and a background level upload.
class MotionComponent {
public:
    MotionComponent() = default;
    explicit MotionComponent(MeshMotion settings);
    explicit operator bool() const noexcept { return bool(data); }
    const MeshMotion* operator->() const { return data.get(); }
    const MeshMotion& operator*() const { return *data; }
    size_t storageBytes() const noexcept { return data ? data->storageBytes() : 0; }
    bool operator==(const MotionComponent& other) const {
        return data==other.data || (data && other.data && *data==*other.data);
    }
private:
    std::shared_ptr<const MeshMotion> data;
};

} // namespace cosmic::scene
