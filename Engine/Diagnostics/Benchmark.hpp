#pragma once
#include <Renderer/Renderer.hpp>
#include <chrono>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace cosmic::diagnostics {

struct PresentationSummary {
    uint64_t requested{},reported{},visible{};
    // Each timestamp belongs only to its reported surface and time domain.
    cosmic::PresentTiming firstReported{},firstVisible{};
    cosmic::PresentationInfo final{};
};

class Benchmark {
public:
    explicit Benchmark(size_t expectedFrames);
    void gpu(std::span<const cosmic::PassTiming> passes);
    void inset(std::span<const cosmic::PassTiming> passes);
    void submitted(double ms, double preparation, bool cut, bool capture, const cosmic::Renderer& renderer,
                   cosmic::ViewportHandle insetView = {});
    // Launch diagnostics can collect feedback with no per-frame CSV history.
    void requestPresentation(bool timed) noexcept { if (timed) ++summary.requested; }
    const PresentationSummary& presentations() const noexcept { return summary; }
    void collectPresentation(cosmic::Renderer& renderer, bool finish = false);
    void report(const std::filesystem::path& file = {}, bool offscreen = false) const;
    static void reportMemory(const cosmic::MemoryStats& stats, bool detailed);
private:
    struct Frame {
        double ms, preparation, interval;
        bool cut, capture;
        cosmic::HostTimings host;
        uint64_t library;
        uint32_t iteration, captured;
        cosmic::TextureStats textures;
        uint64_t submissionId{}, surfaceRevision{};
        bool requested{};
        cosmic::PresentTiming present{};
    };
    using Histogram = std::vector<double>;
    void record(std::span<const cosmic::PassTiming> passes, Histogram& stream, std::string_view prefix);
    size_t expected;
    std::string passName;
    std::chrono::steady_clock::time_point previous{};
    std::vector<Frame> frames;
    std::string deviceIdentity;
    PresentationSummary summary{};
    bool measurePresentation{};
    cosmic::PresentationInfo feedback{};
    Histogram gpuTime, insetTime;
    std::map<std::string, std::vector<std::pair<size_t, double>>> byPass;
};

} // namespace cosmic::diagnostics
