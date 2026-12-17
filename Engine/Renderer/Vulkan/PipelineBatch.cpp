#include "PipelineBatch.hpp"

#include <algorithm>
#include <Core/JobScheduler.hpp>
#include <Core/Telemetry.hpp>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace cosmic::vk {
unsigned pipeline_jobs::execute(std::span<Job> jobs, unsigned workers) {
    if (workers > 16) throw std::invalid_argument("At most 16 pipeline workers are supported");
    if (jobs.empty()) return 0;
    if (!workers) workers = std::clamp(std::thread::hardware_concurrency()/2,1u,6u);
    const auto count = unsigned(std::min<size_t>(workers,jobs.size()));
    // Start larger shaders first so expensive traversal variants overlap.
    // The calling thread is a worker too, including on a serial build.
    std::stable_sort(jobs.begin(),jobs.end(),[](const Job& a, const Job& b) { return a.bytes > b.bytes; });
    JobScheduler team(count);
    const auto result=team.parallelFor(jobs.size(),[&](size_t i,const JobContext&) {
        jobs[i].build();
    },JobPriority::Frame);
    if (result!=JobResult::Complete) throw std::runtime_error("Pipeline compilation stopped");
    return team.concurrency();
}

void PipelineBatch::graphics(VkPipeline& out, VkPipelineLayout layout, VkFormat format, ShaderPair shaders,
                             Raster pass, std::span<const VkFormat> targets, std::string_view label) {
    const auto size = shaders.vertex.size_bytes()+shaders.fragment.size_bytes()+shaders.shadowVertex.size_bytes();
    jobs.push_back({size,[this,&out,layout,format,shaders,pass,size,label,
                          outputs = std::vector<VkFormat>(targets.begin(),targets.end())] {
        static constexpr std::array names{"forward","blended","shadow","cutoutShadow","visibility","cutoutVisibility",
            "gBuffer","resolve","lighting","overlay","display","scatter","pick","decalHistory","canvas"};
        static_assert(names.size()==size_t(Raster::Canvas)+1);
        const auto fallback = size_t(pass)<names.size() ? names[size_t(pass)] : "graphics";
        trace::Span job(trace::Kind::PipelineJob,size,label.empty() ? fallback : label);
        out = device.pipeline(layout,format,shaders,pass,outputs);
    }});
}

void PipelineBatch::compute(VkPipeline& out, VkPipelineLayout layout, std::span<const uint32_t> shader,
                            std::string_view label, VkPipelineCreateFlags flags) {
    jobs.push_back({shader.size_bytes(),[this,&out,layout,shader,label,flags] {
        trace::Span job(trace::Kind::PipelineJob,shader.size_bytes(),label);
        out = device.computePipeline(layout,shader,flags);
    }});
}

void PipelineBatch::finish(unsigned workers, bool profile) {
    const auto start = std::chrono::steady_clock::now();
    const auto count = pipeline_jobs::execute(jobs,workers);
    if (profile) {
        const auto elapsed = std::chrono::steady_clock::now()-start;
        std::cout << "Startup pipelines " << jobs.size() << " jobs, " << count << " workers, "
                  << std::chrono::duration<double,std::milli>(elapsed).count() << " ms elapsed\n";
    }
    jobs.clear();
}
} // namespace cosmic::vk
