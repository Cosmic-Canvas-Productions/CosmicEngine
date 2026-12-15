#pragma once

#include <Renderer/Renderer.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <vector>

// A long run keeps one bounded timing window. GPU callbacks can arrive
// several frames late. Drain before snapshotting counters for an interval.
class SoakRun {
public:
    void start(const std::filesystem::path& csv, unsigned interval);
    explicit operator bool() const { return period != 0; }
    void gpu(std::span<const cosmic::PassTiming> passes);
    void frame(cosmic::Renderer& renderer, double milliseconds, bool cut, bool last);

private:
    using Clock = std::chrono::steady_clock;
    Clock::time_point started;
    std::ofstream output;
    unsigned period{}, completed{}, cuts{};
    uint64_t previousSerial{}, timedViews{};
    std::vector<double> timings;
    double gpuSum{};
};
