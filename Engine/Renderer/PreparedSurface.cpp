#include "PreparedSurface.hpp"
#include <Core/JobScheduler.hpp>
#include <Core/Telemetry.hpp>

namespace cosmic::cards {

uint64_t PreparedSurface::requiredBytes(const Geometry& geometry, SurfacePlan plan) {
    if (!geometry.surfaces || !geometry.library || !plan.storageRange || (!plan.layers && !plan.coverage))
        return 0;
    const auto& atlas=*geometry.surfaces;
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
    // Run the longer index first on the caller. Workers touch disjoint
    // outputs and borrow only the immutable upload through the join.
    const auto outcome=jobs.parallelFor(size_t(plan.coverage)+size_t(plan.layers),
        [&](size_t i,const JobContext&) {
            if (plan.layers && !i) {
                trace::Span index(trace::Kind::RenderStage,0,"prepareLayers");
                result->words=lookup->layers.build(*geometry.surfaces,geometry.vertices,geometry.indices,
                                                  plan.storageRange,cancel);
                index.value(result->words.size()*sizeof(uint32_t));
            } else {
                trace::Span coverage(trace::Kind::RenderStage,0,"prepareCoverage");
                lookup->coverage.build(*geometry.surfaces,geometry.vertices,geometry.indices,cancel);
                coverage.value(lookup->coverage.bytes());
            }
        },JobPriority::Background,cancel);
    if (outcome==JobResult::Busy) return {};
    if (outcome!=JobResult::Complete || cancel.stop_requested())
        throw std::runtime_error("Surface preparation cancelled");
    result->search=std::move(lookup);
    if (result->bytes()>limit) return {};
    prepare.value(result->bytes());
    return result;
}

} // namespace cosmic::cards
