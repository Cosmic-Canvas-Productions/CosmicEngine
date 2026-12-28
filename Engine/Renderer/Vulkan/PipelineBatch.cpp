#include "PipelineBatch.hpp"
#include "PipelineBlob.hpp"
#include "PipelineProbe.hpp"
#include "HeapStats.hpp"

#include <algorithm>
#include <Core/JobScheduler.hpp>
#include <Core/Telemetry.hpp>
#include <Renderer/Standard/Programs.hpp>
#include <chrono>
#include <exception>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <syncstream>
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
// Heap usage is a driver estimate. Sample outside the timed job, and
// only for explicit serial diagnostics so sibling jobs cannot overlap it.
struct HeapSample {
    uint64_t usage{}, budget{}, reserved{};
};
HeapSample snapshot(const Device& device) {
    HeapSample result;
    visitHeapStats(device,[&](const HeapMemory& heap) {
        if (!heap.deviceLocal) return;
        result.usage+=heap.usage;
        result.budget+=heap.budget;
        result.reserved+=heap.reserved;
    });
    return result;
}
void timedJob(const Device& device, bool measure, size_t id, std::string_view label, size_t bytes, auto compile) {
    const auto before=measure ? snapshot(device) : HeapSample{};
    {
        trace::Span job(trace::Kind::PipelineJob,bytes,label);
        compile();
    }
    if (!measure) return;
    const auto after=snapshot(device);
    std::osyncstream(std::clog) << "Pipeline heap " << label << " job " << id << " bytes " << bytes
        << " local " << before.usage << " -> " << after.usage
        << " budget " << before.budget << " -> " << after.budget
        << " reserved " << before.reserved << " -> " << after.reserved << '\n';
}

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
    // Some drivers retain successive scratch pools while loading several
    // traversal pipelines concurrently. Try the largest eligible job first
    // within this same scheduler batch. A miss restores normal parallelism.
    const auto first=count>1 ? std::find_if(jobs.begin(),jobs.end(),
        [](const Job& job) { return bool(job.cached); }) : jobs.end();
    std::once_flag attempt;
    std::exception_ptr failure;
    bool loaded=false;
    const auto result=team.parallelFor(jobs.size(),[&](size_t i,const JobContext&) {
        if (first!=jobs.end()) {
            std::call_once(attempt,[&] {
                try { loaded=first->cached(); }
                catch (...) { failure=std::current_exception(); }
            });
            if (failure) std::rethrow_exception(failure);
            if (loaded && &jobs[i]==&*first) return;
        }
        jobs[i].build();
    },JobPriority::Frame);
    if (result!=JobResult::Complete) throw std::runtime_error("Pipeline compilation stopped");
    return team.concurrency();
}

void PipelineBatch::graphics(VkPipeline& out, VkPipelineLayout layout, VkFormat format, ShaderPair shaders,
                             Raster pass, std::span<const VkFormat> targets, std::string_view label,
                             VkPrimitiveTopology topology, std::optional<RenderProfile> fragmentProfile) {
    // Use the source family's cost estimate for scheduling. A smaller
    // specialized module still compiles the same traversal loops. Charge
    // only the submitted bytes to telemetry and identify the actual binary.
    const auto stageBytes=[pass](const ShaderPair& stages) {
        return pass==Raster::Shadow ? stages.shadowVertex.size_bytes() :
                                     stages.vertex.size_bytes()+stages.fragment.size_bytes();
    };
    const auto estimate=stageBytes(shaders);
    if (pass!=Raster::Shadow) {
        const auto& effective=fragmentProfile ? *fragmentProfile : static_cast<const RenderProfile&>(device);
        shaders.fragment=standard::detail::materialProgram(shaders.fragment,effective.nativeMaps,
            effective.attributeFlags,effective.additionalMaterialFeatures);
    }
    const auto size=stageBytes(shaders);
    static constexpr std::array names{"forward","blended","shadow","cutoutShadow","visibility","cutoutVisibility",
        "gBuffer","resolve","lighting","overlay","display","scatter","pick","decalHistory","canvas"};
    static_assert(names.size()==size_t(Raster::Canvas)+1);
    const auto fallback = size_t(pass)<names.size() ? names[size_t(pass)] : "graphics";
    if (label.empty()) label=fallback;
    const auto create=[this,layout,format,shaders,pass,label,topology,fragmentProfile,
                       outputs=std::vector<VkFormat>(targets.begin(),targets.end())](bool cachedOnly) {
        return device.pipeline(layout,format,shaders,pass,outputs,topology,
                               fragmentProfile ? &*fragmentProfile : nullptr,label,cachedOnly);
    };
    jobs.push_back({estimate,[this,&out,shaders,pass,size,label,create,id=jobs.size()] {
        timedJob(device,sampleHeaps,id,label,size,[&] {
            const bool depthOnly=pass==Raster::Shadow;
            out=build(observer,id,label,false,depthOnly ? shaders.shadowVertex : shaders.vertex,
                      depthOnly ? std::span<const uint32_t>{} : shaders.fragment,
                      [&] { return create(false); });
        });
    }});
    // The ray overlay combines raster materials, receiver evaluation and
    // reflection queries even when the current library has no transmission.
    if (pass==Raster::Overlay && topology==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST &&
        device.rays && device.pipelineCacheControl && device.pipelines.hasArchive()) {
        jobs.back().cached=[this,&out,size,label,create] {
            if (observer) return false;
            const auto context=trace::current();
            const auto start=context.recorder ? context.recorder->start() : trace::Recorder::Start{};
            // A successful load replaces the normal job and emits its
            // single timing. A miss is a separate stage, never a cache hit.
            try { out=create(true); }
            catch (...) {
                if (context.recorder) context.recorder->finish(start,context.ids,trace::Kind::PipelineJob,size,true,label);
                throw;
            }
            if (context.recorder) context.recorder->finish(start,context.ids,
                out ? trace::Kind::PipelineJob : trace::Kind::RenderStage,size,false,
                out ? label : "pipelineCacheMiss");
            return out!=VK_NULL_HANDLE;
        };
    }
}

void PipelineBatch::compute(VkPipeline& out, VkPipelineLayout layout, std::span<const uint32_t> shader,
                            std::string_view label, VkPipelineCreateFlags flags, std::optional<RenderProfile> profile) {
    // Keep an override private to this job. Other pipelines compile
    // concurrently using the complete library profile.
    const auto estimate=shader.size_bytes();
    const auto& effective=profile ? *profile : static_cast<const RenderProfile&>(device);
    shader=standard::detail::materialProgram(shader,effective.nativeMaps,
        effective.attributeFlags,effective.additionalMaterialFeatures);
    jobs.push_back({estimate,[this,&out,layout,shader,label,flags,profile,id=jobs.size()] {
        timedJob(device,sampleHeaps,id,label,shader.size_bytes(),[&] {
            out=build(observer,id,label,true,shader,{},[&] {
                return device.computePipeline(layout,shader,flags,profile ? &*profile : nullptr,label);
            });
        });
    }});
}

void PipelineBatch::finish(unsigned workers, bool profile, bool statistics) {
    observer=pipeline_jobs::Observe::active();
    sampleHeaps=statistics && workers==1 && device.reportsBudget();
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
