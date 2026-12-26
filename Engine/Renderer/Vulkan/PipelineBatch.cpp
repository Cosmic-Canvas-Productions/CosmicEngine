#include "PipelineBatch.hpp"
#include "PipelineBlob.hpp"
#include "PipelineProbe.hpp"

#include <algorithm>
#include <Core/JobScheduler.hpp>
#include <Core/Telemetry.hpp>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace cosmic::vk {
namespace pipeline_jobs {
namespace {
thread_local Probe* sink{};
}

Observe::Observe(Probe& next) noexcept : previous(sink) { sink=&next; }
Observe::~Observe() { sink=previous; }
Probe* Observe::active() noexcept { return sink; }
} // namespace pipeline_jobs

namespace {
// Capture the inputs before calling into the driver. A completed span
// alone cannot identify an in-flight job after a driver process fault.
template<class Create>
VkPipeline build(pipeline_jobs::Probe* probe, size_t id, std::string_view label, bool compute,
                 std::span<const uint32_t> first, std::span<const uint32_t> second, Create create) {
    if (!probe) return create();
    probe->begin(id,label,compute,pipeline_files::checksum(std::as_bytes(first)),
                 second.empty() ? 0 : pipeline_files::checksum(std::as_bytes(second)));
    try {
        auto result=create();
        probe->end(id,true);
        return result;
    } catch (...) {
        probe->end(id,false);
        throw;
    }
}
} // namespace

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
                             Raster pass, std::span<const VkFormat> targets, std::string_view label,
                             VkPrimitiveTopology topology, std::optional<RenderProfile> fragmentProfile) {
    const auto size = shaders.vertex.size_bytes()+shaders.fragment.size_bytes()+shaders.shadowVertex.size_bytes();
    jobs.push_back({size,[this,&out,layout,format,shaders,pass,size,label,topology,fragmentProfile,id=jobs.size(),
                          outputs = std::vector<VkFormat>(targets.begin(),targets.end())] {
        static constexpr std::array names{"forward","blended","shadow","cutoutShadow","visibility","cutoutVisibility",
            "gBuffer","resolve","lighting","overlay","display","scatter","pick","decalHistory","canvas"};
        static_assert(names.size()==size_t(Raster::Canvas)+1);
        const auto fallback = size_t(pass)<names.size() ? names[size_t(pass)] : "graphics";
        const auto name=label.empty() ? fallback : label;
        trace::Span job(trace::Kind::PipelineJob,size,name);
        const bool depthOnly=pass==Raster::Shadow;
        out=build(observer,id,name,false,depthOnly ? shaders.shadowVertex : shaders.vertex,
                  depthOnly ? std::span<const uint32_t>{} : shaders.fragment,
                  [&] { return device.pipeline(layout,format,shaders,pass,outputs,topology,
                                               fragmentProfile ? &*fragmentProfile : nullptr); });
    }});
}

void PipelineBatch::compute(VkPipeline& out, VkPipelineLayout layout, std::span<const uint32_t> shader,
                            std::string_view label, VkPipelineCreateFlags flags, std::optional<RenderProfile> profile) {
    // Keep an override private to this job. Other pipelines compile
    // concurrently using the complete library profile.
    jobs.push_back({shader.size_bytes(),[this,&out,layout,shader,label,flags,profile,id=jobs.size()] {
        trace::Span job(trace::Kind::PipelineJob,shader.size_bytes(),label);
        out=build(observer,id,label,true,shader,{},[&] {
            return device.computePipeline(layout,shader,flags,profile ? &*profile : nullptr);
        });
    }});
}

void PipelineBatch::finish(unsigned workers, bool profile) {
    observer=pipeline_jobs::Observe::active();
    if (observer) {
        VkPhysicalDeviceProperties gpu{};
        vkGetPhysicalDeviceProperties(device.gpu,&gpu);
        observer->batch(jobs.size(),workers,gpu.vendorID,gpu.deviceID,gpu.driverVersion,gpu.pipelineCacheUUID);
    }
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
