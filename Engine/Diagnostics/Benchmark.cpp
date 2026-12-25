#include "Benchmark.hpp"
#include <Core/Paths.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <thread>
#include <fstream>
#include <iomanip>
#include <locale>
#include <iostream>
#include <stdexcept>

namespace cosmic::diagnostics {

Benchmark::Benchmark(size_t expectedFrames) : expected(expectedFrames) {
    if (expected > 65536) throw std::invalid_argument("Benchmark history exceeds 65536 frames");
    frames.reserve(expected);
}

void Benchmark::record(std::span<const cosmic::PassTiming> passes, Histogram& stream, std::string_view prefix) {
    // Growing every pass vector together can stall a fence callback for
    // an entire frame. Allocate once when a stream or pass first appears.
    // The renderer lends its names only for the duration of this call.
    if (stream.empty()) stream.reserve(expected);
    const auto index = stream.size();
    double ms = 0;
    for (const auto& pass : passes) {
        passName.assign(prefix).append(pass.name);
        auto [it, added] = byPass.try_emplace(passName);
        auto& samples = it->second;
        if (added && index < expected) samples.reserve(expected-index);
        samples.emplace_back(index,pass.milliseconds);
        ms += pass.milliseconds;
    }
    stream.push_back(ms);
}

void Benchmark::gpu(std::span<const cosmic::PassTiming> passes) {
    record(passes,gpuTime,"");
}

// Each viewport reports in its own submission order. Match streams
// after draining the queue, independently of fence resolution order.
void Benchmark::inset(std::span<const cosmic::PassTiming> passes) {
    record(passes,insetTime,"inset.");
}

void Benchmark::submitted(double ms, double preparation, bool cut, bool capture, const cosmic::Renderer& renderer,
                          cosmic::ViewportHandle insetView) {
    const auto now = std::chrono::steady_clock::now();
    const auto interval = std::chrono::duration<double,std::milli>(now-previous).count();
    const auto stats = renderer.sceneStats();
    const auto transport = insetView && stats.sharedTransport ? renderer.sceneStats(insetView) : stats;
    const auto info = renderer.info();
    if (frames.empty()) {
        deviceIdentity = info.driver + " | vendor " + std::to_string(info.vendorId) + " device " +
                         std::to_string(info.deviceId) + " version " + std::to_string(info.driverVersion);
    }
    requestPresentation(stats.presentationTimed);
    frames.push_back({ms, preparation, interval, cut, capture, stats.host, info.geometryRevision,
                      transport.surfaceIteration,transport.capturedTexels,renderer.textureStats(),
                      stats.submissionId,info.surfaceRevision,stats.presentationTimed});
    previous = now;
}

void Benchmark::collectPresentation(cosmic::Renderer& renderer, bool finish) {
    // Limit the final readback grace period. A hidden or occluded
    // window may never yield physical output times. Keep gaps explicit.
    using namespace std::chrono;
    measurePresentation = true;
    const auto end = steady_clock::now()+milliseconds(250);
    std::array<cosmic::PresentTiming,16> samples{};
    do {
        const auto n = renderer.readPresentationTimings(samples);
        for (size_t i = 0; i < n; ++i) {
            const auto& sample = samples[i];
            ++summary.reported;
            if (!summary.firstReported.submissionId || sample.submissionId<summary.firstReported.submissionId)
                summary.firstReported=sample;
            if (sample.firstPixelVisibleNs) {
                ++summary.visible;
                if (!summary.firstVisible.submissionId || sample.submissionId<summary.firstVisible.submissionId)
                    summary.firstVisible=sample;
            }
            if (!expected) continue;
            auto frame = std::ranges::lower_bound(frames,sample.submissionId,{},&Frame::submissionId);
            if (frame == frames.end() || frame->submissionId != sample.submissionId ||
                frame->surfaceRevision != sample.surfaceRevision || !frame->requested || frame->present.submissionId)
                throw std::runtime_error("Unexpected or duplicate presentation timing result");
            frame->present = sample;
        }
        if (!finish) return;
        summary.final = feedback = renderer.info().presentation;
        if (!feedback.pending) return;
        if (!n) std::this_thread::sleep_for(milliseconds(1));
    } while (steady_clock::now() < end);
}

void Benchmark::report(const std::filesystem::path& file, bool offscreen) const {
    if (!deviceIdentity.empty()) std::cout << "Benchmark driver: " << deviceIdentity << '\n';
    auto combined = gpuTime;
    if (!insetTime.empty()) {
        if (insetTime.size() != combined.size()) throw std::runtime_error("Mismatched inset benchmark timings");
        for (size_t i = 0; i < combined.size(); ++i) combined[i] += insetTime[i];
    }
    if (!combined.empty() && combined.size() != frames.size())
        throw std::runtime_error("Benchmark interrupted by a swapchain rebuild");
    const auto warmup = std::min<size_t>(8, frames.size() / 4);
    auto steady = [&](size_t i) { return i && i >= warmup && !frames[i].cut && !frames[i].capture; };
    auto stats = [](const std::string& label, Histogram times) {
        if (times.empty()) return;
        std::ranges::sort(times);
        auto p = [&](double q) { return times[size_t(std::ceil(q * double(times.size()))) - 1]; };
        std::cout << label << " n=" << times.size() << " median=" << p(0.5) << " p95=" << p(0.95)
                  << " p99=" << p(0.99) << " max=" << times.back() << '\n';
    };
    Histogram cpu, preparation, frame, interval, gpu, cuts, cutFrames, cutPeaks;
    const auto phase = [&](size_t i) {
        if (frames[i].capture) return "capture";
        if (!i) return "first";
        if (frames[i].cut) return "cut";
        return i < warmup ? "warmup" : "steady";
    };
    for (size_t i = 0; i < frames.size(); ++i) {
        const auto elapsed = frames[i].preparation+frames[i].ms;
        if (steady(i)) {
            cpu.push_back(frames[i].ms);
            preparation.push_back(frames[i].preparation);
            frame.push_back(elapsed);
            if (i && !frames[i-1].capture) interval.push_back(frames[i].interval);
            if (!combined.empty()) gpu.push_back(combined[i]);
        } else if (i && frames[i].cut && !frames[i].capture) {
            cutFrames.push_back(elapsed);
            if (!combined.empty()) cuts.push_back(combined[i]);
            // A pipelined renderer can wait for the GPU cost of this shot
            // when reusing its frame slot two submissions later. Include
            // those calls without excluding them from steady percentiles.
            double peak = elapsed;
            for (size_t j = i+1; j < frames.size() && j <= i+2; ++j) {
                if (frames[j].capture || frames[j].cut) break;
                peak = std::max(peak,frames[j].preparation+frames[j].ms);
            }
            cutPeaks.push_back(peak);
        }
    }
    std::cout << "\nFrame benchmark in milliseconds, " << warmup << " warm-up frames, separate cuts, captures excluded\n";
    std::cout << std::fixed << std::setprecision(3);
    if (!frames.empty() && !frames.front().capture) {
        std::cout << (offscreen ? "First frame prepare through submission=" : "First frame prepare through present=") << frames.front().preparation+frames.front().ms;
        if (!combined.empty()) std::cout << " gpu=" << combined.front();
        std::cout << '\n';
    }
    stats("Prepare scene and animation",preparation);
    stats(offscreen ? "Render call through submission" : "Render call including present",cpu);
    stats(offscreen ? "Prepare through submission" : "Prepare through present",frame);
    stats(offscreen ? "Submission interval" : "Present call interval",interval);
    stats("Steady GPU",gpu);
    stats("Camera cuts frame",cutFrames);
    stats("Camera cuts three-frame peak",cutPeaks);
    stats("Camera cuts GPU",cuts);
    if (!frame.empty()) {
        auto missed = [&](double hz) {
            return std::ranges::count_if(frame,[&](double ms) { return ms > 1000.0/hz; });
        };
        std::cout << "Steady overruns 60Hz=" << missed(60) << " 30Hz=" << missed(30) << " n=" << frame.size() << '\n';
    }
    // Only consecutive reports in the same clock domain and swapchain
    // can define an interval. Keep zero/dropped results out of percentiles.
    using Stage = uint64_t cosmic::PresentTiming::*;
    auto spacing = [&](size_t i, Stage stage) -> std::optional<double> {
        if (!i) return {};
        const auto& a = frames[i-1].present;
        const auto& b = frames[i].present;
        if (!(a.*stage) || !(b.*stage) || b.*stage < a.*stage ||
            a.surfaceRevision != b.surfaceRevision || a.timeDomainId != b.timeDomainId) return {};
        return double(b.*stage - a.*stage) * 1e-6;
    };
    constexpr Stage stages[] = {&cosmic::PresentTiming::queueEndNs,&cosmic::PresentTiming::dequeuedNs,
                                &cosmic::PresentTiming::firstPixelOutNs,&cosmic::PresentTiming::firstPixelVisibleNs};
    if (measurePresentation) {
        const auto submitted = std::ranges::count_if(frames,[](const auto& f) { return f.requested; });
        const auto reports = std::ranges::count_if(frames,[](const auto& f) { return f.present.submissionId != 0; });
        std::cout << "Presentation feedback " << (feedback.active ? "active" : "unavailable")
                  << " requested=" << submitted << " reports=" << reports << " pending=" << feedback.pending
                  << " refreshDurationNs=" << feedback.refreshDurationNs
                  << " refreshIntervalNs=" << feedback.refreshIntervalNs << '\n';
        const char* labels[] = {"Queue end","Request dequeued","First pixel out","First pixel visible"};
        const bool available[] = {feedback.queueEnd,feedback.dequeued,feedback.firstPixelOut,feedback.firstPixelVisible};
        for (size_t j = 0; j < std::size(stages); ++j) {
            Histogram times,changes;
            size_t valid = 0;
            for (size_t i = 0; i < frames.size(); ++i) {
                if (frames[i].present.*stages[j]) ++valid;
                auto dt = spacing(i,stages[j]);
                if (!dt || frames[i-1].capture || frames[i].capture) continue;
                if (steady(i)) times.push_back(*dt);
                if (frames[i].cut) changes.push_back(*dt);
            }
            if (!valid && !available[j]) continue;
            const std::string name(labels[j]);
            std::cout << name << " timestamps=" << valid << " of " << frames.size() << '\n';
            stats(name+" interval",times);
            stats(name+" cuts",changes);
        }
    }
    if (!file.empty()) {
        // Write the timeline after all GPU callbacks complete. Missing
        // passes and unavailable GPU counters stay empty in the CSV.
        std::ofstream out(file);
        if (!out) throw std::runtime_error("Unable to create benchmark timeline " + cosmic::pathToUtf8(file));
        out.imbue(std::locale::classic());
        out << "Frame,Phase,SceneMs,RenderMs,FrameMs,IntervalMs,GpuMs"
            << ",CpuSetup,CpuWait,CpuResults,CpuPose,CpuScene,CpuSurfaces,CpuRays,CpuIndirect"
            << ",CpuAcquire,CpuRecord,CpuSubmit,CpuCommit,CpuPresent,CpuCapture"
            << ",SurfaceIteration,CapturedTexels,TextureBytes,Promotions,Evictions,MissingLayers,ResidentWeight,VisibleWeight"
            << ",HalfWeight,HalfLayers,TextureCopies,TextureUpgrades,TextureDowngrades,TexturePreviews";
        if (measurePresentation)
            out << ",SubmissionId,SurfaceRevision,TimingRequested,TimingReported,TimeDomainId"
                << ",QueueEndNs,DequeuedNs,FirstPixelOutNs,FirstPixelVisibleNs"
                << ",QueueEndMs,DequeuedMs,FirstPixelOutMs,FirstPixelVisibleMs";
        for (const auto& pair : byPass) out << ',' << pair.first;
        out << '\n' << std::fixed << std::setprecision(6);
        std::vector<size_t> cursor(byPass.size());
        for (size_t i = 0; i < frames.size(); ++i) {
            const auto& f = frames[i];
            out << i+1 << ',' << phase(i) << ',' << f.preparation << ',' << f.ms << ',' << f.preparation+f.ms << ',';
            if (i) out << f.interval;
            out << ',';
            if (!combined.empty()) out << combined[i];
            const auto& t = f.host;
            for (double ms : {t.setup,t.wait,t.results,t.pose,t.scene,t.surfaces,t.rays,t.indirect,
                              t.acquire,t.record,t.submit,t.commit,t.present,t.capture})
                out << ',' << ms;
            const auto& s = f.textures;
            const auto delta = [&](uint64_t cosmic::TextureStats::*value) {
                return s.*value - (i && f.library == frames[i-1].library ? frames[i-1].textures.*value : 0);
            };
            out << ',' << f.iteration << ',' << f.captured << ',' << delta(&cosmic::TextureStats::bytesUploaded)
                << ',' << delta(&cosmic::TextureStats::promotions) << ',' << delta(&cosmic::TextureStats::evictions)
                << ',' << s.missing << ',' << s.residentWeight << ',' << s.visibleWeight
                << ',' << s.halfWeight << ',' << s.halfResident << ',' << delta(&cosmic::TextureStats::bytesCopied)
                << ',' << delta(&cosmic::TextureStats::upgrades) << ',' << delta(&cosmic::TextureStats::downgrades)
                << ',' << delta(&cosmic::TextureStats::previews);
            if (measurePresentation) {
                out << ',' << f.submissionId << ',' << f.surfaceRevision << ',' << int(f.requested)
                    << ',' << int(f.present.submissionId != 0) << ',';
                if (f.present.submissionId) out << f.present.timeDomainId;
                for (auto stage : stages) {
                    out << ',';
                    if (const auto timestamp = f.present.*stage) out << timestamp;
                }
                for (auto stage : stages) {
                    out << ',';
                    if (auto deltaMs = spacing(i,stage)) out << *deltaMs;
                }
            }
            size_t column = 0;
            for (const auto& pair : byPass) {
                const auto& samples = pair.second;
                auto& at = cursor[column++];
                out << ',';
                if (at == samples.size() || samples[at].first != i) continue;
                double total = 0;
                while (at < samples.size() && samples[at].first == i) total += samples[at++].second;
                out << total;
            }
            out << '\n';
        }
        out.close();
        if (!out) throw std::runtime_error("Incomplete benchmark timeline " + cosmic::pathToUtf8(file));
    }
    for (const auto& [name, samples] : byPass) {
        Histogram pass;
        for (auto [i, ms] : samples) if (steady(i)) pass.push_back(ms);
        stats("  " + name, pass);
    }
    std::cout << std::defaultfloat << std::setprecision(6);
}

void Benchmark::reportMemory(const cosmic::MemoryStats& stats, bool detailed) {
    constexpr double mib = 1024.0 * 1024.0;
    std::cout << std::fixed << std::setprecision(3);
    std::cout << "Memory in MiB, raster " << stats.rasterWidth << 'x' << stats.rasterHeight
              << ", display " << stats.width << 'x' << stats.height << '\n';
    uint64_t allocated = 0, reserved = 0;
    for (size_t i = 0; i < stats.heaps.size(); ++i) {
        const auto& heap = stats.heaps[i];
        std::cout << "  Heap " << i << (heap.deviceLocal ? " device local" : " host")
                  << " capacity=" << double(heap.capacity) / mib << " allocated=" << double(heap.allocated) / mib
                  << " reserved=" << double(heap.reserved) / mib << " allocations=" << heap.allocations
                  << " blocks=" << heap.blocks;
        if (stats.driverBudget)
            std::cout << " process=" << double(heap.usage) / mib << " budget=" << double(heap.budget) / mib;
        std::cout << '\n';
        allocated += heap.allocated;
        reserved += heap.reserved;
    }
    uint64_t history = 0, transient = 0;
    for (const auto& target : stats.attachments) {
        (target.history ? history : transient) += target.bytes;
        if (detailed)
            std::cout << "  " << (target.history ? "History" : "Transient") << " x" << target.images
                      << " " << target.name << " MiB=" << double(target.bytes) / mib
                      << (target.shared ? " shared" : "") << '\n';
    }
    std::cout << "  Renderer allocated=" << double(allocated) / mib << " reserved=" << double(reserved) / mib
              << " targets=" << double(history + stats.transientBytes) / mib << " history=" << double(history) / mib
              << " transient=" << double(stats.transientBytes) / mib
              << " reused=" << (double(transient) - double(stats.transientBytes)) / mib << '\n';
    if (stats.rayQueueBytes)
        std::cout << "  Ray queues MiB=" << double(stats.rayQueueBytes)/mib << '\n';
    std::cout << std::defaultfloat << std::setprecision(6);
}

} // namespace cosmic::diagnostics
