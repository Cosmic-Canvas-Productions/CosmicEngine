#include "PreparedSurface.hpp"
#include <Core/JobScheduler.hpp>
#include <Core/Telemetry.hpp>
#include <optional>

namespace cosmic::cards {

uint64_t PreparedSurface::requiredBytes(const Geometry& geometry, SurfacePlan plan) {
    if (!geometry.surfaces || !geometry.library || !plan.storageRange || (!plan.layers && !plan.coverage))
        return 0;
    const auto& atlas=*geometry.surfaces;
    // An automatic renderer may fall back on lighting without a cache.
    // Avoid work on a library whose original atlas cannot be bound.
    if (atlas.words.empty() || atlas.words.size()>plan.storageRange/sizeof(uint32_t)) return 0;
    uint64_t estimate=plan.coverage ? Coverage::requiredBytes(atlas) : 0;
    if (plan.layers) {
        const auto capacity=LayerIndex::wordCapacity(atlas.words.size(),plan.storageRange);
        if (capacity) estimate+=capacity*sizeof(uint32_t)+atlas.ranges.size()*sizeof(float);
    }
    return estimate;
}

uint64_t PreparedSurface::bytes() const noexcept {
    return words.capacity()*sizeof(uint32_t)+search->coverage.bytes()+search->layers.bytes();
}

bool PreparedSurface::matches(const Geometry& geometry, SurfacePlan plan) const noexcept {
    return settings==plan && identity==geometry.library && atlas==geometry.surfaces &&
           vertices==geometry.vertices.data() && indices==geometry.indices.data() &&
           vertexCount==geometry.vertices.size() && indexCount==geometry.indices.size();
}

std::shared_ptr<const PreparedSurface> PreparedSurface::build(const Geometry& geometry, SurfacePlan plan,
    JobScheduler& jobs, uint64_t limit, std::stop_token cancel) {
    if (cancel.stop_requested()) throw std::runtime_error("Surface preparation cancelled");
    const auto estimate=requiredBytes(geometry,plan);
    if (!estimate || estimate>limit) return {};
    auto result=std::shared_ptr<PreparedSurface>(new PreparedSurface);
    result->settings=plan;
    result->identity=geometry.library;
    result->atlas=geometry.surfaces;
    result->vertices=geometry.vertices.data();
    result->indices=geometry.indices.data();
    result->vertexCount=geometry.vertices.size();
    result->indexCount=geometry.indices.size();
    auto lookup=std::make_shared<SurfaceLookup>();
    trace::Span prepare(trace::Kind::RenderStage,estimate,"prepareSurface");
    std::optional<LayerIndex::Batch> pages;
    std::optional<trace::Span> split;
    if (plan.layers && jobs.concurrency()>1 && limit>estimate) {
        split.emplace(trace::Kind::RenderStage,0,"layerPages");
        if (!pages.emplace().begin(*geometry.surfaces,geometry.vertices,geometry.indices,
                                   plan.storageRange,limit-estimate,cancel)) {
            pages.reset();
            split.reset();
        } else {
            split->value(pages->tasks());
            trace::sample(trace::Kind::ResourceBytes,pages->scratchBytes(),"layerScratch");
        }
    }
    const auto scalar=[&] {
        trace::Span index(trace::Kind::RenderStage,0,"prepareLayers");
        result->words=lookup->layers.build(*geometry.surfaces,geometry.vertices,geometry.indices,
                                           plan.storageRange,cancel);
        index.value(result->words.size()*sizeof(uint32_t));
    };
    // Coverage and page jobs share one admission. Borrow immutable source
    // spans only until the join and never recursively enter the scheduler.
    const auto tasks=pages ? pages->tasks() : size_t(plan.layers);
    const auto outcome=jobs.parallelFor(size_t(plan.coverage)+tasks,
        [&](size_t i,const JobContext&) {
            if (plan.coverage && i==0) {
                trace::Span coverage(trace::Kind::RenderStage,0,"prepareCoverage");
                lookup->coverage.build(*geometry.surfaces,geometry.vertices,geometry.indices,cancel);
                coverage.value(lookup->coverage.bytes());
            } else if (pages) pages->run(i-size_t(plan.coverage),cancel);
            else scalar();
        },JobPriority::Background,cancel);
    if (outcome==JobResult::Busy) return {};
    if (outcome!=JobResult::Complete || cancel.stop_requested())
        throw std::runtime_error("Surface preparation cancelled");
    if (pages) {
        const bool fit=pages->finish(lookup->layers,result->words,cancel);
        pages.reset();
        split.reset();
        if (!fit) scalar();
    }
    result->search=std::move(lookup);
    if (result->bytes()>limit) return {};
    prepare.value(result->bytes());
    return result;
}

} // namespace cosmic::cards
