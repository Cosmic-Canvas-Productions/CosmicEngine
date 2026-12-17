#pragma once

#include <Renderer/Vulkan/PipelineProbe.hpp>

#include <atomic>
#include <charconv>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace cosmic::tests {

// The controlled diagnostic run pays for synchronized, flushed output.
// Each file belongs to one test process. Compare these with uninstrumented
// runs too, because logging changes the timing of concurrent builds.
class PipelineInspection final : public vk::pipeline_jobs::Probe {
    std::mutex gate;
    std::ofstream output;
    std::atomic<bool> failed{};
    unsigned batches{};

    void flush() {
        output.flush();
        if (!output) throw std::runtime_error("Could not write pipeline diagnostics");
    }

    void batch(size_t jobs, unsigned workers, uint32_t vendor, uint32_t device, uint32_t driver,
               std::span<const uint8_t> cacheId) override {
        output << "batch\t" << ++batches << '\t' << jobs << '\t' << workers << '\t' << vendor << '\t'
               << device << '\t' << driver << '\t' << std::hex << std::setfill('0');
        for (auto byte : cacheId) output << std::setw(2) << unsigned(byte);
        output << std::dec << '\n';
        flush();
    }

    void begin(size_t id, std::string_view label, bool compute, uint64_t first, uint64_t second) override {
        std::lock_guard lock(gate);
        output << "start\t" << batches << '\t' << id << '\t' << std::this_thread::get_id()
               << '\t' << (compute ? "compute" : "graphics") << '\t' << label << '\t'
               << std::hex << first << '\t' << second << std::dec << '\n';
        flush();
    }

    void end(size_t id, bool success) noexcept override {
        try {
            std::lock_guard lock(gate);
            output << (success ? "finish" : "failed") << '\t' << batches << '\t' << id << '\t'
                   << std::this_thread::get_id() << '\n';
            flush();
        } catch (...) { failed=true; }
    }

public:
    PipelineInspection() : output("PipelineJobs.tsv",std::ios::out|std::ios::noreplace) {
        if (!output) throw std::runtime_error("Use a fresh pipeline log directory");
    }

    void verify() const {
        if (!batches || failed) throw std::runtime_error("Incomplete pipeline diagnostics");
    }
};

inline void exercisePipelines(std::string_view workload, std::string_view team, std::string_view cache,
                              void (*pressure)(unsigned,bool), void (*spots)(unsigned,bool)) {
    unsigned workers{};
    const auto parsed=std::from_chars(team.data(),team.data()+team.size(),workers);
    if (parsed.ec!=std::errc{} || parsed.ptr!=team.data()+team.size() || workers<1 || workers>16 ||
        (cache!="local" && cache!="off") || (workload!="pressure" && workload!="spotlights"))
        throw std::invalid_argument("Supply pressure|spotlights, 1..16 pipeline workers and local|off");
    PipelineInspection log;
    vk::pipeline_jobs::Observe scope(log);
    (workload=="pressure" ? pressure : spots)(workers,cache=="local");
    log.verify();
}

} // namespace cosmic::tests
