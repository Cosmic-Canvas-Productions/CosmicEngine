#pragma once

#include <Content/Library.hpp>
#include <Renderer/StandardModel.hpp>
#include <Scene/MotionPlan.hpp>
#include <Scene/Publication.hpp>

namespace cosmic::content {

// Appends a private direct-pose stream for each requested instance. The
// publication assigns owners in stable ID order within each asset. The
// source upload can be released independently after finalize().
class MotionView final {
public:
    using Slots=std::span<const scene::AssetId>;
    static uint64_t uploadBytes(std::span<const Mesh> meshes,Slots plan);
    static std::unique_ptr<MotionView> append(std::span<const Mesh> meshes,Slots plan,
        std::vector<standard::MeshSource>& sources,std::vector<uint32_t>& order,std::stop_token cancel);
    ~MotionView();
    MotionView(const MotionView&)=delete;
    MotionView& operator=(const MotionView&)=delete;
    std::span<const scene::Publication::MotionSlot> slots() const { return table; }
    void finalize(const standard::Model& model,std::vector<uint32_t>& direct);
    void sample(const scene::Session& scene,const scene::Publication& publication,RenderScene& target,
                WorkBatch* workers=nullptr);
private:
    MotionView();
    struct State;
    std::unique_ptr<State> state;
    std::vector<scene::Publication::MotionSlot> table;
};

} // namespace cosmic::content
