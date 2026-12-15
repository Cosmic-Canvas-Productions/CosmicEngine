#include "WindMotion.hpp"

#include <algorithm>
#include <stdexcept>
#include <thread>

namespace sponza {
namespace {
unsigned workerCount(unsigned requested, size_t jobs) {
    // Share one pool between solvers. Leave some logical processors for
    // asset work, the driver and other applications during a long seek.
    const auto available = std::thread::hardware_concurrency();
    const auto limit = requested ? requested : available - available/4;
    return unsigned(std::max<size_t>(1,std::min<size_t>(jobs,limit)));
}
} // namespace

WindMotion::WindMotion(const cosmic::DeformationLayout& layout, std::span<const Panel> panels,
                       std::span<const PlantRig> rigs, glm::vec2 breeze, unsigned workers)
    : textiles(layout,panels,breeze), plants(rigs,breeze),
      work(workerCount(workers,panels.size()+rigs.size())),
      clothJobs(panels.size()), totalJobs(panels.size()+rigs.size()) {
    edits.reserve(panels.size()+2*rigs.size());
}

void WindMotion::sample(cosmic::RenderScene& scene, double seconds) {
    if (!(seconds >= 0 && seconds <= 1e9)) throw std::invalid_argument("Invalid animation time");
    if (sampled == seconds && sceneId == scene.id() && revision == scene.deformationRevision()) return;
    if (sampled != seconds) {
        sampled = -1;
        work.run(totalJobs,[&](size_t i) {
            // The canopy is the last panel and typically the longest job.
            if (i < clothJobs) textiles.evaluate(clothJobs-1-i,seconds);
            else plants.evaluate(i-clothJobs,seconds);
        });
    }
    edits.clear();
    textiles.append(edits,seconds == 0);
    plants.append(edits);
    scene.setPose(edits,&work);
    sampled = seconds;
    sceneId = scene.id();
    revision = scene.deformationRevision();
}

} // namespace sponza
