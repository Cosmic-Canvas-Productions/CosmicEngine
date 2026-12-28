#include "SurfaceCache.hpp"
#include "GeometryUpload.hpp"
#include "PipelineBatch.hpp"
#include "HeapStats.hpp"
#include <Core/Telemetry.hpp>
#include <Renderer/InstanceTransform.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <iostream>
#include <stdexcept>

namespace cosmic::vk {
namespace {
using cards::surfaceBytes;
using cards::lightingBytes;
using cards::groupSize;
constexpr uint32_t dispatchWidth = 256;
constexpr uint32_t rowsPerBatch = 2;
// SurfaceUpdate writes the terminal hit, ray, transport and random state
// as five complete BounceHistory records. Never quantize ray coordinates.
constexpr VkDeviceSize pathRowBytes = 5ull*dispatchWidth*groupSize*lightingBytes;
static_assert(groupSize == 64 && lightingBytes == 16);

void publishStorage(VkCommandBuffer cmd, VkAccessFlags2 source = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT) {
    VkMemoryBarrier2 memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    memory.srcStageMask = memory.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    memory.srcAccessMask = source;
    memory.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &memory;
    vkCmdPipelineBarrier2(cmd,&dependency);
}

constexpr size_t queueEntries(size_t packets, size_t groups, size_t texels) {
    // All offsets are measured in 16-byte map entries. Reserve a
    // counter followed by one packed group/lane code per receiver.
    return packets+groups+1+(texels+3)/4;
}

// The required prefix describes every packet and work group. The optional
// tail can reduce capture and shadow work. An existing mapping remains
// usable until its replacement succeeds, including under a hard limit.
void reserveMap(Device& device, SurfaceFrame& frame, size_t count) {
    if (count <= frame.entries) return;
    const auto limit = device.maxStorageRange / sizeof(glm::uvec4);
    if (count > limit) throw std::length_error("Surface mapping exceeds the storage buffer range");
    const auto next = std::min(limit, std::bit_ceil(count));
    Buffer replacement;
    device.buffer(replacement, next * sizeof(glm::uvec4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    device.destroy(frame.mapping);
    frame.mapping = replacement;
    frame.entries = next;
}

bool tryMapTail(Device& device, SurfaceFrame& frame, size_t count) {
    if (count <= frame.entries) return true;
    const auto limit = device.maxStorageRange / sizeof(glm::uvec4);
    if (count > limit) return false;
    // Avoid a failing allocation on every pose at the hard limit.
    if (device.allocationLimit) {
        const auto used = activeAllocationBytes(device);
        const auto bytes = std::min(limit,std::bit_ceil(count)) * sizeof(glm::uvec4);
        if (used >= device.allocationLimit || bytes > device.allocationLimit-used) return false;
    }
    try {
        reserveMap(device,frame,count);
        return true;
    } catch (const AllocationLimitExceeded&) {
        return false;
    } catch (const VulkanMemoryError&) {
        return false;
    }
}

struct Push {
    uint32_t packets, groups, iteration, points;
    uint32_t period = 1, warmup = 0, motion = 0, links = 0;
    uint32_t lampRays = 0, movingOnly = 0, sunMotion = 0, sunHistory = 0;
    uint32_t stationary = 0, firstMobile = 0, motionCells = 0, replayOffset = 0;
    uint32_t resolvePending = 0, pathOffset = 0, pathRows = 0;
    uint32_t preserveHeld = 0;
};
static_assert(offsetof(Push,resolvePending) == 64 && offsetof(Push,pathOffset) == 68 &&
              offsetof(Push,pathRows) == 72 && offsetof(Push,preserveHeld) == 76 && sizeof(Push) == 80);
} // namespace

void SurfaceCache::setQuality(RayQuality quality) {
    // Bootstrap the entire field. Once established, distribute static
    // transport over complete workgroups, maintaining both ping-pong buffers.
    period = quality == RayQuality::Balanced ? 8u : quality == RayQuality::High ? 4u : 1u;
    warmup = quality == RayQuality::Balanced ? 12u : 32u;
    invalidateCapture();
}

void SurfaceCache::init(Device& device, PipelineBatch& batch, std::span<const VkDescriptorSetLayout> sets, const Geometry& geometry,
                        const RayShaders& shaders, uint32_t volumeTile, const RendererOptions& options,
                        SurfacePlan preparation, bool softwareTracing, GeometryUpload* transfer) {
    const auto& atlas = *geometry.surfaces;
    local = preparation.coverage;
    adaptiveBounces = options.adaptiveBounces;
    const auto quality = options.quality;
    const auto* prepared=geometry.preparedSurface.get();
    if (prepared && !prepared->matches(geometry,preparation)) prepared=nullptr;
    std::shared_ptr<cards::SurfaceLookup> direct;
    if (prepared) {
        lookup=prepared->lookup();
        trace::sample(trace::Kind::ResourceBytes,prepared->bytes(),"preparedSurface");
    } else {
        direct=std::make_shared<cards::SurfaceLookup>();
        lookup=direct;
    }
    if (local && direct) {
        trace::Span stage(trace::Kind::RenderStage,0,"surfaceCoverage");
        direct->coverage.build(atlas,geometry.vertices,geometry.indices);
    }
    setQuality(quality);
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &range;
    info.setLayoutCount = uint32_t(sets.size());
    info.pSetLayouts = sets.data();
    check(vkCreatePipelineLayout(device.handle, &info, nullptr, &layout), "Create surface cache layout");
    software = softwareTracing;
    selectInvalidated = shaders.selectInvalidated;
    constexpr VkPipelineCreateFlags flags = VK_PIPELINE_CREATE_DISPATCH_BASE_BIT;
    TransportMaterials mask;
    const auto profile=mask.select(geometry,shaders,device);
    const bool splitPaths = !shaders.surfaceLookup.empty() && !shaders.surfaceTrace.empty() &&
                            !shaders.surfaceResolve.empty();
    if (profile) {
        // A later catalog or light may require the full shader. Own its
        // code, since the calling shader spans expire after setup.
        auto& programs=complete.emplace();
        programs.eligibility=std::move(mask);
        programs.specialized=*profile;
        programs.captureCode.assign(shaders.surfaceCapture.begin(),shaders.surfaceCapture.end());
        if (!shaders.surfaceLookup.empty())
            programs.lookupCode.assign(shaders.surfaceLookup.begin(),shaders.surfaceLookup.end());
        if (splitPaths) {
            programs.traceCode.assign(shaders.surfaceTrace.begin(),shaders.surfaceTrace.end());
            programs.resolveCode.assign(shaders.surfaceResolve.begin(),shaders.surfaceResolve.end());
        }
        programs.updateCode.assign(shaders.surfaceUpdate.begin(),shaders.surfaceUpdate.end());
    }
    batch.compute(pipelines.capture, layout, shaders.surfaceCapture, "surfaceCapture", flags, profile);
    if (!shaders.surfaceLookup.empty())
        batch.compute(pipelines.lookup, layout, shaders.surfaceLookup, "surfaceLookup", flags, profile);
    if (splitPaths) {
        batch.compute(pipelines.trace, layout, shaders.surfaceTrace, "surfaceTrace", flags, profile);
        // Exclude the material directory at shader build time when the
        // entire binding is resident texture arrays. Keep the general
        // variant for additional UVs or any native material, even if a
        // particular view's rays cannot currently hit that material.
        const bool resident = !shaders.surfaceResidentResolve.empty() && !profile &&
            !device.extendedMaterials && !device.nativeTextures && !device.transmissiveMaterials &&
            !device.clearcoatMaterials && !device.nativeMaps && !device.additionalMaterialFeatures &&
            (device.attributeFlags & ~(16u | 64u | 128u)) == 0;
        const auto resolve = resident ? shaders.surfaceResidentResolve : shaders.surfaceResolve;
        pipelines.residentResolve = resident;
        batch.compute(pipelines.resolve, layout, resolve, resident ? "surfaceResidentResolve" : "surfaceResolve",
                      flags, profile);
    }
    batch.compute(pipelines.update, layout, shaders.surfaceUpdate, "surfaceTransport", flags, profile);
    if (software && local && !shaders.selectReceivers.empty())
        batch.compute(selectReceivers, layout, shaders.selectReceivers, "selectReceivers", flags);
    else if (!software && local && geometry.deformation && !shaders.selectMotion.empty() &&
             device.limits.maxComputeWorkGroupInvocations >= 256 && device.limits.maxComputeWorkGroupSize[0] >= 256)
        batch.compute(selectReceivers, layout, shaders.selectMotion, "selectMotion", flags);
    if (volumeTile) {
        if (shaders.mediumUpdate.empty()) throw std::invalid_argument("Surface fog needs a medium transport shader");
        batch.compute(probeUpdate, layout, shaders.mediumUpdate, "mediumUpdate");
    } else if (options.liveEffects && !shaders.mediumUpdate.empty()) {
        mediumCode.assign(shaders.mediumUpdate.begin(),shaders.mediumUpdate.end());
    }
    setMedium(device,volumeTile);
    if (volumeTile) std::cout << "Medium: " << dimension << "^3 probes, "
                              << 16.0*dimension*dimension*dimension/1048576.0 << " MiB\n";
    ranges = atlas.ranges;
    std::vector<uint32_t> built;
    if (preparation.layers && direct) {
        trace::Span stage(trace::Kind::RenderStage,0,"layerIndex");
        built = direct->layers.build(atlas,geometry.vertices,geometry.indices,device.maxStorageRange);
    }
    const auto& layers=lookup->layers;
    const auto& indexed=prepared ? prepared->upload() : built;
    const auto& upload = indexed.empty() ? atlas.words : indexed;
    const Device::StaticUpload streams[] = {{atlasData, std::as_bytes(std::span(upload)), 0}};
    {
        trace::Span stage(trace::Kind::RenderStage,streams[0].bytes.size(),"surfaceUpload");
        if (transfer) {
            if (!prepared) throw std::logic_error("A speculative surface upload requires prepared lookup data");
            transfer->buffer(streams[0],[analysis=geometry.preparedSurface](const Geometry& input) {
                if (!input.surfaces) throw std::invalid_argument("Surface atlas changed during prefetch");
                const auto& words=analysis->upload();
                return std::as_bytes(std::span(words.empty() ? input.surfaces->words : words));
            });
        } else device.uploadStatic(streams);
    }
    traceBuffer(device,atlasData,"surfaceAtlas");
    traceBuffer(device,medium,"medium");
    // Defer allocation until the first raster submission supplies the
    // actual instance and material bindings. Path-only renders need none.
    pages = atlas.pages;
    samples = atlas.texels;
    atlasBytes = streams[0].bytes.size();
    if (layers.cells()) std::cout << "Surface layer index: " << layers.cells() << " deep cells, "
                                  << (indexed.size()-atlas.words.size())*4/1048576.0 << " MiB\n";
    budget = uint64_t(options.surfaceBudgetMiB)*1024*1024;
    // The optional tail holds masks on stationary surfaces and local
    // lighting on posed ones. Dense and local updates sample the same
    // sequence on moving receivers.
    allowShadowReplay = !software && shaders.fixedEmitterReplay;
    allowLinks = geometry.deformation && (local || quality != RayQuality::Ultra);
    allowStationary = local && shaders.stationaryIrradiance && (!geometry.deformation || shaders.stationaryWithLinks);
}

SurfaceAllocation::~SurfaceAllocation() {
    owner.destroy(surfaces);
    for (auto& b : lighting) owner.destroy(b);
}

void SurfaceCache::completeThrough(uint64_t submission) {
    if (submission <= completed) return;
    completed = submission;
    if (!retired.empty())
        std::erase_if(retired,[&](const auto& allocation) { return allocation->lastReader <= completed; });
}

void SurfaceCache::reserve(Device& device, std::span<const Draw> draws, std::span<const SceneMaterial> materials,
                           bool stationary, bool withReplay) {
    if (allowLinks && device.allocationLimit) stationary = false;
    const auto next = cards::reserve(ranges,draws,capacity,budget,device.maxStorageRange,
                                     allowLinks,stationary,materials);
    requested = next.requested;
    if (next.capacity == capacity && next.linkOffset == linkOffset && next.stationaryOffset == stationaryOffset) return;
    // Grow only with the underlying allocation. Toggling lights must
    // never double the working set or evict charts. Respect applications
    // reserving the remaining space for other work under a hard limit.
    // A mesh-only rig and a rig with mobile sources are mutually
    // exclusive. They may share the space following visibility links.
    const auto offset = (withReplay || next.stationaryOffset) && !device.allocationLimit ?
        next.replayOffset(budget,device.maxStorageRange) : 0u;
    const auto tail = next.stationaryOffset ? cards::stationaryBytes : offset ? sizeof(uint32_t) : 0u;
    const auto attributes = VkDeviceSize(next.capacity)*(surfaceBytes+(next.linkOffset ? cards::maskBytes : 0u)+tail);
    const auto history = VkDeviceSize(next.capacity)*lightingBytes;
    auto replacement = std::make_unique<SurfaceAllocation>(device);
    // Preserve all resident receivers and visibility data. A hard device
    // limit also reserves headroom for required mappings and other passes.
    if (pipelines.trace && pipelines.resolve && !device.allocationLimit) {
        const auto spare = std::min<VkDeviceSize>(device.maxStorageRange-history,
                                                  (budget-attributes-2*history)/2);
        const auto wanted = next.capacity <= dispatchWidth*groupSize ? 1u : rowsPerBatch;
        replacement->pathRows = uint32_t(std::min<VkDeviceSize>(wanted,spare/pathRowBytes));
    }
    auto fallback = [&] {
        replacement.reset();
        reserve(device,draws,materials,false,false);
    };
    try {
        device.localBuffer(replacement->surfaces,attributes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        for (;;) {
            try {
                const auto bytes = history + replacement->pathRows*pathRowBytes;
                for (auto& b : replacement->lighting) device.localBuffer(b,bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
                break;
            } catch (const AllocationLimitExceeded&) {
                if (!replacement->pathRows) throw;
            } catch (const VulkanMemoryError&) {
                if (!replacement->pathRows) throw;
            }
            // Either allocation can fail. Retry both at their required
            // size before falling back to fewer optional capture features.
            for (auto& b : replacement->lighting) device.destroy(b);
            replacement->pathRows = 0;
        }
    } catch (const AllocationLimitExceeded&) {
        if (!offset && !next.stationaryOffset) throw;
        return fallback();
    } catch (const VulkanMemoryError&) {
        if (!offset && !next.stationaryOffset) throw;
        return fallback();
    }
    // A parked camera may never reuse its slot. All readers submit on
    // one graphics queue, so any later completed fence covers them too.
    if (storage && storage->lastReader > completed) retired.push_back(std::move(storage));
    storage = std::move(replacement);
    ++generation;
    capacity = next.capacity;
    linkOffset = next.linkOffset;
    replayOffset = offset;
    stationaryOffset = next.stationaryOffset;
    recapture = true;
    const auto historyBytes = 2*(history + storage->pathRows*pathRowBytes);
    std::cout << "Surface cache: " << pages << " pages, " << samples << " mesh samples, "
              << capacity << " instance texels, "
              << (attributes+historyBytes+atlasBytes)/1048576.0 << " MiB, " << requested << " requested"
              << (stationaryOffset ? ", stationary lights" : offset ? ", mesh shadow replay" : "") << '\n';
}

void SurfaceCache::map(Device& device, SurfaceFrame& frame, const RenderScene& scene, std::span<const Draw> draws,
                       const cards::Changes& changes, const streaming::TextureQueue* textures, bool reserveQueue,
                       bool heldView, Mapping mode) {
    const bool lookupOnly = mode == Mapping::Lookup;
    // The packet table is followed by compact work records. Threads in the
    // same workgroup always touch one material on one instance.
    std::vector<glm::uvec4> table;
    if (!lookupOnly) table.reserve(draws.size()*2+capacity/groupSize);
    table.resize(draws.size(),glm::uvec4(UINT32_MAX));
    std::vector<glm::uvec4> dirty;
    std::vector<uint32_t> selected, lit;
    cards::Coverage::Scratch scratch;
    // Geometry changes can affect other receivers through shadows. A
    // change of mip detail cannot alter coverage (cutouts are pinned).
    const bool prune = local && !solarHistory && !changes.mixed &&
                       (changes.local ? !changes.shapeOnly : textures || !changes.lights.empty());
    uint32_t address = 0, texels = 0, active = 0;
    // A held pose may be excluded only for a pure animation step with
    // unchanged emitters, sky, materials, transforms and bindings.
    const bool independent = !lookupOnly && local && poseHistory && changes.shapeOnly;
    size_t kept = table.size();
    uint32_t skipped = 0;
    frame.posed = 0;
    const bool refineRigid = changes.mixed && selectInvalidated && !changes.beams.empty() &&
                             changes.beams.size() <= 32;
    for (size_t i = 0; i < draws.size(); ++i) {
        const auto& draw = draws[i];
        const bool posed = scene.deformation() && scene.deformation()->section(draw.primitiveIndex);
        // Even an emitter or a chart outside the resident set can block
        // a shadow ray. Keep the invalid lookup in x, but tell replay
        // whether this packet can move during a pure deformation update.
        table[i].y = posed ? 0x80000000u : 0u;
        const auto count = cards::surfaceCount(ranges,draw,scene.materials());
        if (!count || count > capacity-address) continue;
        // Keep later receivers at their original addresses. A collapsed
        // surface has no chart inverse. A tiny invertible placement can
        // still use its chart when its ray geometry is world-space.
        const auto& record=scene.records()[draw.instanceSlot];
        if (draw.hidden || !record.hasInverse()) {
            address+=count;
            continue;
        }
        active+=count;
        const auto& r = ranges[draw.primitiveIndex];
        const uint32_t sides = count/r.count;
        // Word addresses occupy at most 30 bits in the byte-addressable
        // buffer. Use bit 31 to select the bind-pose chart at a ray hit.
        if (posed) frame.posed += count;
        const auto projection = lookup->layers.projection(r,draw.primitiveIndex,scene.records()[draw.instanceSlot],
                                                  !posed && sides == 1);
        // Each entry occupies at least 32 bytes in a 32-bit range.
        // Bit 31 identifies receivers with no valid prior lighting.
        bool shown=false;
        if (changes.local) {
            const auto& previous=poses[draw.instanceSlot];
            shown=previous.hidden;
            if (!shown && previous.world!=record.world) {
                const glm::mat3 linear(previous.world);
                shown=instance::needsProjection(linear,glm::determinant(linear)) &&
                      instance::normalTransform(linear)[3].w<=0;
            }
        }
        table[i] = {projection,r.samples | (posed ? 0x80000000u : 0u),address | (shown ? 0x80000000u : 0u),
                    std::bit_cast<uint32_t>(sides == 2 ? -r.density : r.density)};
        address += count;
        // A shared camera reads only the packet-to-chart mapping. It
        // never dispatches capture, selection or bounce integration.
        if (lookupOnly) continue;
        const auto& transform = record.world;
        float scale = 0;
        for (int c = 0; c < 3; ++c) scale = std::max(scale, glm::length(glm::vec3(transform[c])));
        const size_t first = table.size();
        const auto layer = scene.materials()[draw.materialIndex].parameters.x;
        const bool changed = textures && textures->changedSince(uint32_t(layer),textureRevision);
        // A rigid attachment may share a slot with an animated section.
        // Its own chart moved only if the instance transform changed.
        const bool moved = changes.local && (posed || shown || poses[draw.instanceSlot].world != transform);
        const uint32_t cap = (changed || shown) ? 1u : moved ? changes.moved[draw.instanceSlot] : 0u;
        // A moving prop can cast a new shadow on an otherwise stable
        // character. Test both endpoints before blending lamp history
        // or reducing any solar samples on that character.
        uint32_t mask = 0;
        if (changes.mixed && (posed || (refineRigid && mixedReplay && !cap))) {
            const auto& now = scene.records()[draw.instanceSlot];
            const Bounds box{glm::vec3(now.lower),glm::vec3(now.upper)};
            for (size_t j=0;j<changes.beams.size();++j) {
                const auto& beam = changes.beams[j];
                if (!beam.affects(box) && !(posed && beam.affects(poses[draw.instanceSlot].box))) continue;
                if (!refineRigid) { mask = ~0u; break; }
                mask |= 1u << uint32_t(j);
            }
        }
        bool settled = false;
        if (independent && posed && !cap) {
            // The live box covers every receiver even with a deformed
            // silhouette. A new shadow can enter from either endpoint.
            auto& current = pending[draw.instanceSlot];
            settled = std::ranges::none_of(changes.animated,
                [&](const auto& beam) { return beam.affects(current.box); });
            current.settled = settled;
        }
        // Bit 18 already forces a dense resolve if no rigid projection
        // table is present. Keep it even on skipped tasks so a failed
        // optional list allocation falls back to the same exact result.
        const bool relightPose = posed && (shown || mask || settled);
        // Built-in shaders can use the scale word as a mask for the
        // small rigid table. Custom shaders retain the original value.
        const uint32_t extra = refineRigid ? mask : std::bit_cast<uint32_t>(scale/r.density);
        for (uint32_t t = 0; t < count; t += groupSize) {
            // Low byte is the lane count. Bits 8..15 limit history.
            // Bit 16 forces fresh material and visibility at this task.
            const uint32_t work = std::min(count-t,groupSize) | (cap << 8) |
                                  (uint32_t(changed) << 16) | (uint32_t(relightPose) << 18);
            table.push_back({uint32_t(i), t, work, extra});
        }
        if (settled && (!sampledLast || poses[draw.instanceSlot].settled)) {
            dirty.insert(dirty.end(),table.begin()+kept,table.begin()+first);
            kept = table.size();
            skipped += count;
        }
        // A moved rigid occluder can expose a receiver with no previous
        // link to that light. Force a new visibility proof for the moved
        // object and for groups touched by either endpoint. Other fixed
        // receivers can replay just the deforming shadow casters.
        if (mixedReplay && !posed && !changed && (cap || !refineRigid || mask)) {
            if (cap) {
                for (auto k=first;k<table.size();++k) table[k].z |= 1u << 16;
            } else {
                lookup->coverage.select(selected,draw.primitiveIndex,transform,sides==2,draw.masked,
                                        changes.beams,&scratch,refineRigid);
                for (auto index : selected) table[first+index].z |= 1u << 16;
            }
        }
        // A moved source can reveal blockers that were permanent at its
        // old position. Invalidate those visibility links before replay.
        lit.clear();
        if (!posed && !changes.lights.empty() && (prune || replay)) {
            lookup->coverage.selectLights(lit,draw.primitiveIndex,transform,sides == 2,draw.masked,changes.lights,&scratch);
            if (replay)
                for (auto index : lit) table[first+index].z |= 1u << 17;
        }
        if (prune) {
            if (posed && !cap && !sampledLast) {
                // A rigid edit can leave a character completely still.
                // Its bind-pose chart tree is unsafe, but the live world
                // bound contains every receiver. Include both light and
                // blocker endpoints and always settle a sampled pose.
                const auto& now = scene.records()[draw.instanceSlot];
                const Bounds box{glm::vec3(now.lower),glm::vec3(now.upper)};
                const auto affects = [&](const auto& region) { return region.affects(box); };
                if (std::ranges::none_of(changes.beams,affects) &&
                    std::ranges::none_of(changes.lights,affects)) continue;
            }
            if (posed || changed || (changes.local && changes.moved[draw.instanceSlot])) {
                dirty.insert(dirty.end(),table.begin()+first,table.end());
                texels += count;
            } else {
                if (changes.local) {
                    lookup->coverage.select(selected,draw.primitiveIndex,transform,sides == 2,draw.masked,changes.beams,&scratch);
                    if (!lit.empty()) {
                        const auto split = selected.size();
                        selected.insert(selected.end(),lit.begin(),lit.end());
                        std::inplace_merge(selected.begin(),selected.begin()+split,selected.end());
                        selected.erase(std::unique(selected.begin(),selected.end()),selected.end());
                    }
                }
                for (auto index : changes.local ? selected : lit) {
                    const auto task = table[first+index];
                    dirty.push_back(task);
                    texels += task.z & 255u;
                }
            }
        }
    }
    const auto limit = device.maxStorageRange / sizeof(glm::uvec4);
    const auto groups = table.size() - draws.size();
    if (groups > size_t(device.limits.maxComputeWorkGroupCount[1])*dispatchWidth)
        throw std::length_error("Surface work exceeds the device dispatch height");
    const auto required = std::max<size_t>(1, table.size());
    if (skipped) {
        // Copy only the capture tasks. Transport still visits all charts
        // in its original order, including both sides of each sheet.
        dirty.insert(dirty.end(),table.begin()+kept,table.end());
        texels = active-skipped;
    }
    if ((prune || skipped) && dirty.size() < groups && table.size()+dirty.size() <= limit) {
        selection = {uint32_t(table.size()),uint32_t(dirty.size()),texels,true};
        table.insert(table.end(),dirty.begin(),dirty.end());
    }
    // Reserve motion data ahead of the optional projection table so that
    // full and local capture always use the same bounce schedule.
    constexpr size_t gridEntries = std::tuple_size_v<cards::MotionCells>;
    const bool priority = fixedPeriod > 1 && frame.posed < active && !changes.deformation.empty() &&
                          table.size()+gridEntries <= limit;
    // Only fixed receivers replay visibility. In a character-only scene
    // the first animation step must not grow each slot's mapping for an
    // influence table that no shader invocation will read.
    if (replay && frame.posed < active && !changes.projections.empty() &&
        table.size()+changes.projections.size()+(priority ? gridEntries : 0) <= limit) {
        clipSources = true;
        table.insert(table.end(),changes.projections.begin(),changes.projections.end());
    }
    frame.rigidBeams = 0;
    const size_t planes = 4*changes.beams.size();
    if (refineRigid && table.size()+planes+(priority ? gridEntries : 0)<=limit) {
        frame.rigidBeams = uint32_t(table.size());
        for (const auto& beam : changes.beams) {
            const auto slab = beam.planes();
            table.insert(table.end(),slab.begin(),slab.end());
        }
    }
    frame.motionCells = 0;
    if (priority) {
        const auto cells = cards::motionCells(changes.deformation);
        frame.motionCells = uint32_t(table.size());
        table.insert(table.end(),cells.begin(),cells.end());
    }
    // Only the owning view has a mapping for this exact step. A skipped
    // pose, shared view, light edit or insufficient space keeps the full
    // moving-shadow response. Never displace the capture or bounce data.
    // A cut or moving camera cannot use staticSunReceiver. A held
    // view can see static pixels even with no resident fixed charts.
    if (!reserveQueue && heldView && poseHistory && revision == scene.lastWorldRevision() &&
        !changes.deformation.empty() && table.size()+std::tuple_size_v<cards::SunCells> <= limit) {
        const auto cells = cards::sunCells(changes.deformation,illumination.daylight);
        frame.sunCells = uint32_t(table.size());
        table.insert(table.end(),cells.begin(),cells.end());
    }
    const auto desired = reserveQueue ? queueEntries(draws.size(),groups,address) : table.size();
    if (desired > required && !tryMapTail(device,frame,desired)) {
        // Fall back to the full work list. No command may reference
        // a projection, selection or motion table that did not fit.
        table.resize(required);
        selection = {};
        clipSources = false;
        if (reserveQueue) compact = refineLights = false;
        frame.rigidBeams = frame.motionCells = frame.sunCells = 0;
    }
    reserveMap(device,frame,required);
    frame.sceneId = 0;
    if (!table.empty())
        check(vmaCopyMemoryToAllocation(device.allocator, table.data(), frame.mapping.allocation,
                                        0, table.size() * sizeof(glm::uvec4)), "Upload surface map");
    frame.packets = uint32_t(draws.size());
    frame.groups = uint32_t(groups);
    frame.texels = active;
    frame.sceneId = scene.id();
    frame.revision = scene.worldRevision();
    frame.lookupOnly = lookupOnly;
}

void SurfaceCache::refreshMaterials(std::span<const TexturePatch> patches) noexcept {
    if (!complete) return;
    for (const auto& patch:patches) {
        if (!patch.native || !patch.native->source) continue;
        // Materials::replace validates one shared directory per batch.
        complete->eligibility.refresh(*patch.native->source);
        return;
    }
}

void SurfaceCache::prepare(Device& device, SurfaceFrame& frame, VkDescriptorSet set, const RenderScene& scene,
                           std::span<const Draw> draws, const Lighting& lights, const Fog& layer,
                           const streaming::TextureQueue* textures, const LightState* motionHistory, bool heldView) {
    const auto priorGeneration = generation;
    frame.fullMaterials=complete && !complete->eligibility.accepts(scene,lights.points);
    const bool firstComplete = frame.fullMaterials && !complete->pipelines.update;
    if (frame.fullMaterials) {
        // Compile at most one complete set. Keep both sets alive for
        // other in-flight cameras, including when a projector changes.
        const auto ensure=[&](VkPipeline& pipeline,std::vector<uint32_t>& code) {
            if (pipeline) return;
            pipeline=device.computePipeline(layout,code,VK_PIPELINE_CREATE_DISPATCH_BASE_BIT);
            std::vector<uint32_t>().swap(code);
        };
        ensure(complete->pipelines.capture,complete->captureCode);
        if (hasLookup()) ensure(complete->pipelines.lookup,complete->lookupCode);
        if (pipelines.trace && pipelines.resolve) {
            ensure(complete->pipelines.trace,complete->traceCode);
            ensure(complete->pipelines.resolve,complete->resolveCode);
        }
        ensure(complete->pipelines.update,complete->updateCode);
    }
    // Compare against the last successful cache submission, even when the
    // application has used the path tracer or skipped a frame since then.
    const auto firstMobile = std::ranges::find(lights.points,true,&PointLight::moving);
    stationaryCount = firstMobile == lights.points.end() ? 0u : uint32_t(firstMobile-lights.points.begin());
    // Retaining the fixed prefix must leave a unique visibility bit
    // for every remaining emitter. Otherwise use the ordinary replay.
    if (allowLinks && stationaryCount && (lights.points.size() > 31 ||
        !std::ranges::all_of(firstMobile,lights.points.end(),[](const auto& p) { return p.moving && !p.mesh.count; })))
        stationaryCount = 0;
    // Every eligible mesh source owns a distinct bit. Changes to this
    // set, including sun motion and lamp type, invalidate the capture via
    // LightState::tracks. Never interpret old words using a new layout.
    const bool fixedEmitters = allowShadowReplay && selectReceivers && cards::replayLights(lights);
    const bool retain = allowStationary && stationaryCount != 0;
    if (!storage || !captured.sameBindings(scene) || (retain && !attemptedStationary)) {
        // Keep the optional tail across lamp toggles. A new topology
        // can drop it to fit more receivers, or retry a previous refusal.
        reserve(device,draws,scene.materials(),retain || stationaryOffset != 0,fixedEmitters);
        attemptedStationary = retain || stationaryOffset != 0;
    }
    selection = {};
    cards::Changes changes;
    uint64_t changedLights = 0;
    const bool reset = recapture || !captured.canTrackPoses(scene) ||
                       !illumination.tracks(lights,&changedLights) || layer != fog;
    bool sceneChanged = revision != scene.worldRevision();
    if (!reset && sceneChanged)
        changes = cards::compare(poses,scene.records(),lights,scene.meshChanges());
    // A non-caster or a decal can still need motion vectors and fresh
    // camera rays. Preserve reprojection without recapturing lighting or
    // disrupting a pending final update of the last animated pose.
    cameraOnly = changes.local && std::ranges::all_of(changes.moved,[](uint8_t cap) { return cap == 0; });
    if (cameraOnly) {
        changes = {};
        sceneChanged = false;
    }
    tracking = age > 0 && changes.local;
    movingLights = age && !reset && (!sceneChanged || changes.local) ? changedLights : 0;
    // Compare with the last successful GI dispatch, even if several
    // layers have been promoted or evicted while path tracing.
    pendingTextures = textures ? textures->stats().revision : 0;
    const bool newTextures = pendingTextures != textureRevision;
    remap = age > 0 && !reset && newTextures && (!sceneChanged || changes.local);
    const auto& sun = lights.daylight;
    const auto& last = illumination.daylight;
    const bool solarStep = !reset && sun.moving &&
        (sun.direction != last.direction || sun.angularRadius != last.angularRadius ||
         lights.sunLux != illumination.powers.x || sun.atmosphere.sourceLux != last.atmosphere.sourceLux);
    // New direct visibility is evaluated everywhere. Keep a short bounce
    // history over about one solar radius of travel. A held deformation
    // still owes one dense integration of its local emitters.
    solarHistory = 0;
    if (solarStep && age && (!sceneChanged || tracking)) {
        const float travel = illumination.solarTravel(sun);
        solarHistory = uint32_t(std::clamp(std::ceil(1.f/std::max(travel,1e-6f)),4.f,24.f));
    }
    solarOnly = local && solarStep && !changedLights && !sceneChanged && !sampledLast && !newTextures;
    // Shape edits leave the fixed chart mapping intact. Direct shadows
    // still follow the current pose every frame. Limit only the stochastic
    // secondary bounce and use the same schedule with full recapture.
    const auto& clouds = sun.atmosphere.clouds;
    const bool animatedSun = sun.moving || (clouds.moving && clouds.coverage > 0);
    poseHistory = tracking && (changes.shapeOnly || (changes.mixed && selectInvalidated)) &&
                  !newTextures && !changedLights && !animatedSun;
    fixedPeriod = adaptiveBounces && poseHistory && age >= warmup ? std::min(period,4u) : 1u;
    replay = local && linkOffset && changes.local && (changes.shapeOnly || changes.mixed) &&
             (!newTextures || remap);
    mixedReplay = replay && changes.mixed;
    // A view can skip frames, cut, or switch between raster and path
    // tracing. Only trust its old beam profiles for per-texel rejection
    // if they refer to the same previous solution as the world cache.
    refineLights = local && movingLights && (replay || (!tracking && !remap && !solarStep)) &&
                   motionHistory && motionHistory->local == illumination.local;
    // The software path compacts a pure relight before entering the
    // branch-heavy BVH traversal. Bound its scratch space before using
    // it. Mixed geometry or a very large mapping uses the CPU tree.
    if (software && refineLights) {
        const size_t groups = draws.size()+size_t(capacity)/groupSize;
        refineLights = selectReceivers && !replay && groups <= (1u<<26) &&
            queueEntries(draws.size(),groups,capacity) <= device.maxStorageRange/sizeof(glm::uvec4);
    }
    compact = software && refineLights;
    // The full pass records the FP32 prefix in source order. Any geometry,
    // sun, material or profile change must write a new checkpoint before
    // we can use this shortcut again, even if a beam is moving as well.
    reuseStationary = stationaryOffset && stationaryCount && movingLights && !sampledLast &&
                      !sceneChanged && !newTextures && !solarStep;
    // With only mobile emitters in flight, every fixed receiver can
    // test both ends of the step from its stored world position. Reuse
    // the complete task list instead of rebuilding a subset on the CPU.
    // Keep CPU selection for mixed motion and unmatched camera history.
    const bool receiverOnly = refineLights && !replay;
    if (local && movingLights && !receiverOnly) {
        changes.lights.reserve(2*std::popcount(movingLights));
        for (auto mask = movingLights; mask; mask &= mask-1) {
            const auto i = std::countr_zero(mask);
            // Capture the union. Receivers that just left a beam must
            // also lose their previous direct lighting and shadow links.
            changes.lights.emplace_back(illumination.local[i]);
            changes.lights.emplace_back(lights.points[i]);
        }
    }

    clipSources = false;
    recapture = reset || sceneChanged || solarStep || newTextures || changedLights;
    if (reset) {
        shadowReplay = fixedEmitters && replayOffset;
        fog = layer;
        illumination.assign(lights);
    } else {
        illumination.daylight = lights.daylight;
        illumination.powers.x = lights.sunLux;
        if (changedLights) illumination.local.assign(lights.points.begin(),lights.points.end());
    }
    if (recapture && !solarOnly) {
        pending.clear();
        pending.reserve(scene.records().size());
        const bool sameBindings = captured.sameBindings(scene) && poses.size() == scene.records().size();
        for (const auto& r : scene.records()) {
            const auto shape = r.identity.w && !scene.meshChanges().empty() ? scene.meshChanges()[r.identity.z] : MeshChange{};
            const bool affects = sameBindings && poses[pending.size()].affectsTransport;
            pending.push_back({r.world,{glm::vec3(r.lower),glm::vec3(r.upper)},shape,!r.visible(),affects});
        }
        // Match transportMask even for currently hidden draws. Revealing
        // a pane affects the field although it has no opaque shadow bit.
        if (!sameBindings) for (const auto& draw : draws)
            if (draw.castShadow || draw.pane || draw.transmission) pending[draw.instanceSlot].affectsTransport = true;
    }
    frame.sunCells = 0;
    if (frame.lookupOnly || frame.generation != generation || changes.local || remap || (movingLights && !receiverOnly) ||
        frame.sceneId != scene.id() || frame.revision != scene.worldRevision() ||
        (compact && frame.entries < queueEntries(frame.packets,frame.groups,frame.texels)))
        map(device,frame,scene,draws,changes,remap ? textures : nullptr,compact,heldView,Mapping::Tasks);
    if (compact && frame.groups) {
        const auto offset = sizeof(glm::uvec4)*(size_t(frame.packets)+frame.groups);
        const uint32_t clear = 0;
        check(vmaCopyMemoryToAllocation(device.allocator,&clear,frame.mapping.allocation,offset,sizeof(clear)),
              "Reset surface selection count");
    }
    frame.generation = generation;
    if (generation != priorGeneration || firstComplete) {
        const bool specialized = complete && !frame.fullMaterials;
        const auto& profile = specialized ? complete->specialized : static_cast<const RenderProfile&>(device);
        std::cout << "Surface transport: " << (hasLookup() ? "lookup and resolve" : "single pass")
                  << ", " << (specialized ? "specialized" : complete ? "expanded" : "full")
                  << " materials, maps " << profile.nativeMaps << ", attributes " << profile.attributeFlags
                  << ", additional " << profile.additionalMaterialFeatures
                  << ", path rows " << storage->pathRows
                  << (storage->pathRows && pipelines.residentResolve ? ", resident arrays" : "")
                  << ", " << frame.groups << " groups, " << frame.texels << " active, " << frame.posed << " posed\n";
    }
    const auto paths = period == 8 ? 4u : period == 4 ? 8u : 0u;
    // A rigid-only edit is not a new pose. Resolve affected characters
    // immediately, without carrying the previous blocker into the estimate.
    const bool posedMotion = tracking && (changes.shapeOnly || changes.mixed);
    lampRays = posedMotion && linkOffset && frame.posed && illumination.local.size() > paths/4 ? paths : 0;
    // A held pose would otherwise retain its last stochastic shading
    // indefinitely. Resolve those receivers once, preserving bounces.
    settle = !recapture && sampledLast;

    bind(device,frame,set,false);
}

void SurfaceCache::reuse(Device& device, SurfaceFrame& frame, VkDescriptorSet set, const RenderScene& scene,
                         std::span<const Draw> draws, const Lighting& lighting) {
    if (!storage || !captured.canTrackPoses(scene) || revision != scene.worldRevision())
        throw std::logic_error("Shared transport requires the same world snapshot");
    // Sharing a transport result does not imply sharing a camera's
    // projectors. Check this view before selecting the gather programs.
    frame.fullMaterials=complete && !complete->eligibility.accepts(scene,lighting.points);
    // This view only reads transport. It never writes a selection list.
    frame.sunCells = 0;
    if (frame.generation != generation || frame.sceneId != scene.id() || frame.revision != scene.worldRevision())
        map(device,frame,scene,draws,{},nullptr,false,false,Mapping::Lookup);
    frame.generation = generation;
    bind(device,frame,set,true);
}

void SurfaceCache::prepareMedium(PipelineBatch& batch, uint32_t volumeTile) {
    if (!volumeTile || probeUpdate) return;
    if (mediumCode.empty()) throw std::invalid_argument("Surface fog needs a medium transport shader");
    // Effects are staged with the device idle. A successful compile
    // survives a rejected allocation and subsequent weather switches.
    batch.compute(probeUpdate,layout,mediumCode,"mediumUpdate");
}

void SurfaceCache::setMedium(Device& device, uint32_t volumeTile) {
    if (probeUpdate) std::vector<uint32_t>().swap(mediumCode);
    // All variants share the descriptor interface. With no fog, the single
    // dummy record stays bound but never participates in lighting.
    const uint32_t side = volumeTile == 0 ? 1 : volumeTile <= 8 ? 128 : volumeTile <= 12 ? 96 : 64;
    if (side==dimension) return;
    // On the initial allocation the pipeline batch has not finished yet.
    if (dimension && volumeTile && !probeUpdate)
        throw std::invalid_argument("Surface fog needs a medium transport shader");
    const auto bytes=16ull*side*side*side;
    if (bytes>device.maxStorageRange) throw std::length_error("Medium probes exceed buffer range");
    Buffer next;
    device.localBuffer(next,bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    device.destroy(medium);
    medium=next;
    dimension=side;
    restart();
}

void SurfaceCache::bind(Device& device, SurfaceFrame& frame, VkDescriptorSet set, bool shared) {
    // submitted() already swapped the ping-pong roles after the first
    // camera. Its output is now previous() for the next update.
    const VkBuffer buffers[] = {atlasData.handle, frame.mapping.handle, surfaceBuffer(),
                                shared ? output() : previous(), shared ? previous() : output(), medium.handle};
    VkDescriptorBufferInfo info[std::size(buffers)]{};
    VkWriteDescriptorSet writes[std::size(buffers)]{};
    for (uint32_t i = 0; i < std::size(buffers); ++i) {
        info[i] = {buffers[i], 0, VK_WHOLE_SIZE};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = set;
        writes[i].dstBinding = i < 5 ? 3 + i : 22;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[i].pBufferInfo = &info[i];
    }
    vkUpdateDescriptorSets(device.handle, uint32_t(std::size(writes)), writes, 0, nullptr);
}

void SurfaceCache::recordMedium(VkCommandBuffer cmd, std::span<const VkDescriptorSet> sets) const {
    if (fog.extinction == 0 || !glm::any(glm::greaterThan(fog.albedo, glm::vec3(0)))) return;
    // Warm up every voxel, then distribute updates across eight sublattices.
    const uint32_t stride = iteration() < 8 || movingLights ? 1 : 2;
    const auto groups = dimension / (4 * stride);
    const Push push{dimension, stride, iteration(), uint32_t(movingLights != 0)};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, probeUpdate);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, uint32_t(sets.size()), sets.data(), 0, nullptr);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatch(cmd, groups, groups, groups);
}

void SurfaceCache::record(VkCommandBuffer cmd, const SurfaceFrame& frame, std::span<const VkDescriptorSet> sets,
                          Pass pass) const {
    const bool capturePass = pass == Pass::Capture;
    if (!frame.groups || (capturePass && !recapture && !settle)) return;
    Push push{frame.packets, frame.groups, iteration(),
              uint32_t(illumination.local.size()),period,warmup,
              uint32_t(tracking) | (uint32_t(remap) << 1) | (uint32_t(movingLights != 0) << 2)};
    push.sunHistory = solarHistory;
    // Pose-local retention is recorded at capture, then consumed by
    // transport on the same step. It needs no spatial influence grid.
    if (poseHistory && frame.posed) {
        const bool stagger = capturePass ? adaptiveLamps() : fixedPeriod > 1;
        push.motion |= stagger ? 128u : 256u;
    }
    if (!capturePass && tracking) {
        push.period = frame.motionCells ? fixedPeriod : 1u;
        push.motionCells = frame.motionCells;
    }
    if (capturePass) {
        push.sunMotion = uint32_t(illumination.daylight.moving) | (uint32_t(solarOnly) << 1);
        // Task bit 16 and motion bit 1 already force a material and
        // visibility rebuild. This invalidation belongs to capture only.
        if (mixedReplay) push.motion |= 2u;
        // The bounce grid is not read during capture. Use that push
        // word for the optional rigid projection table instead.
        if (tracking) push.motionCells = frame.rigidBeams;
        push.links = linkOffset | uint32_t(replay) | (uint32_t(clipSources)<<1);
        push.lampRays = lampRays;
        if (shadowReplay) push.replayOffset = replayOffset;
        if (adaptiveLamps()) push.motion |= 32u;
        // The visibility mask stores one bit per sample. Keep the same
        // sample count from initial capture through every partial replay.
        // An orbit can change sunLux without refreshing the local links.
        if (period > 1 && adaptiveBounces && linkOffset && !illumination.daylight.moving)
            push.motion |= 64u;
        if (refineLights) {
            push.motion |= compact ? 16u : 8u;
            // Pure lamp motion can test held rigs too. The first frame
            // after stochastic sampling still owes them a full resolve.
            if (!replay && !sampledLast) push.motion |= 1024u;
        }
        if (stationaryOffset && stationaryCount) {
            push.stationary = stationaryOffset | uint32_t(reuseStationary);
            push.firstMobile = stationaryCount;
        }
        push.movingOnly = uint32_t(settle);
    }
    if (capturePass && selection.partial) {
        if (!selection.groups) return;
        push.packets = selection.first;
        push.groups = selection.groups;
    }
    // An orbit needs a solar update on every fixed receiver. Clouds
    // are evaluated after capture and leave the visibility mask intact.
    // Older selectors cannot see a newly unblocked fixed receiver.
    // A pose-only capture subset still ends immediately before the
    // projection table, and carries the original packet and lane IDs.
    // Tiny charts can add many partial groups. Fall back to dense work
    // if the output allocation cannot cover every batch of four.
    const bool packReplay = capturePass && !software && selectReceivers && replay && clipSources &&
        tracking && !remap && !movingLights && !illumination.daylight.moving &&
        (!mixedReplay || selectInvalidated) && frame.posed &&
        (size_t(push.groups)+3)/4*65 <= capacity;
    if (packReplay) {
        push.motion |= 512u;
        push.links &= ~2u; // Projection clipping already ran during selection.
    }
    const auto& stages = frame.fullMaterials ? complete->pipelines : pipelines;
    const auto pipeline = capturePass ? stages.capture : pass == Pass::Lookup ? stages.lookup : stages.update;
    push.resolvePending = uint32_t(pass == Pass::Transport && hasLookup());
    // On the first held step a group copies its current history to the
    // other slot. Only unchanged mappings can reuse that copy next step.
    push.preserveHeld = uint32_t(pass == Pass::Lookup && previousStatic && !recapture &&
                                 !settle && !cameraOnly && push.iteration > warmup);
    if (push.resolvePending && stages.trace && stages.resolve && storage && storage->pathRows) {
        push.pathOffset = capacity;
        push.pathRows = storage->pathRows;
    }
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, uint32_t(sets.size()), sets.data(), 0, nullptr);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    const uint32_t rows = (push.groups + dispatchWidth - 1) / dispatchWidth;
    if (push.pathRows) {
        // Absolute IDs keep the sample sequence independent of batching.
        // The scratch suffix wraps once per batch. Finish every read of
        // the previous paths before the next trace can reuse those rows.
        for (uint32_t y=0;y<rows;y+=push.pathRows) {
            const auto count = std::min(rows-y,push.pathRows);
            if (y) publishStorage(cmd,VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
            auto& faults = storage->owner.faults;
            const auto mark = [&](const char* stage) {
                if (!faults.checkpoints()) return;
                char name[64];
                std::snprintf(name,sizeof(name),"cosmic.surface.%s rows %u-%u",stage,y,y+count-1);
                faults.mark(cmd,name);
            };
            mark("trace");
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,stages.trace);
            vkCmdDispatchBase(cmd,0,y,0,dispatchWidth,count,1);
            publishStorage(cmd);
            mark("resolve");
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,stages.resolve);
            vkCmdDispatchBase(cmd,0,y,0,dispatchWidth,count,1);
        }
        // The path shaders publish incident light independently. Reuse
        // the lookup program to combine the two sides and finish history
        // after every exceptional hit is complete. This branch of lookup
        // consumes the stored radiance without tracing another ray.
        publishStorage(cmd);
        auto& faults = storage->owner.faults;
        if (faults.checkpoints()) faults.mark(cmd,"cosmic.surface.combine");
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,stages.lookup);
        for (uint32_t y=0;y<rows;y+=rowsPerBatch)
            vkCmdDispatchBase(cmd,0,y,0,dispatchWidth,std::min(rows-y,rowsPerBatch),1);
        return;
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    // Even hardware ray queries can trace millions of paths on a fresh
    // scene. Bound each dispatch in both backends. The shaders index
    // disjoint groups by absolute group ID, preserving every receiver,
    // replay offset and sample seed. The selection barrier below still
    // applies to the complete set of batches before capture starts.
    const auto dispatchRows=[cmd](uint32_t count) {
        for (uint32_t y=0;y<count;y+=rowsPerBatch)
            vkCmdDispatchBase(cmd,0,y,0,dispatchWidth,std::min(count-y,rowsPerBatch),1);
    };
    if (capturePass && (compact || packReplay)) {
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,selectReceivers);
        dispatchRows(packReplay ? (rows+3)/4 : rows);
        // Selection writes to the mapping tail or the bounce output.
        // Consume each list only after selection finishes and keep
        // recapture from replacing positions before they have been read.
        publishStorage(cmd);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);
    }
    dispatchRows(rows);
}

void SurfaceCache::submitted(const RenderScene& scene, const SurfaceFrame& frame, SceneStats& stats) {
    captured = cards::CaptureKey(scene);
    revision = scene.worldRevision();
    textureRevision = pendingTextures;
    write = 1 - write;
    stats.surfaceTexels = frame.texels;
    stats.surfaceDemand = requested;
    stats.surfaceCapacity = capacity;
    sampledLast = lampRays != 0;
    stats.lampRays = lampRays;
    stats.adaptiveLamps = adaptiveLamps();
    stats.relitLights = std::popcount(movingLights);
    stats.receiverLightCulling = refineLights;
    stats.reusedLightCount = reuseStationary ? stationaryCount : 0;
    stats.movingReceivers = frame.posed;
    stats.fixedBouncePeriod = frame.motionCells ? fixedPeriod : 1u;
    stats.settledLighting = settle;
    stats.capturedSurfaces = recapture || settle;
    stats.partialCapture = selection.partial || settle;
    stats.reusedOccluders = replay;
    stats.solarVisibilityOnly = solarOnly;
    stats.capturedTexels = settle ? frame.posed : selection.partial ? selection.texels : recapture ? frame.texels : 0;
    if (recapture && !solarOnly) poses.swap(pending);
    // Track successful submissions only. A capture may have borrowed
    // the output as scratch, and a moving sun bypasses the static cadence.
    const auto& sun = illumination.daylight;
    const auto& clouds = sun.atmosphere.clouds;
    previousStatic = frame.groups && !recapture && !settle && !cameraOnly && !tracking && !remap &&
                     !movingLights && !sun.moving && !(clouds.moving && clouds.coverage > 0);
    stats.surfaceIteration = age = iteration() + 1;
    recapture = false;
}

void SurfaceCache::destroy(Device& device) {
    retired.clear();
    storage.reset();
    device.destroy(atlasData);
    device.destroy(medium);
    vkDestroyPipeline(device.handle, selectReceivers, nullptr);
    vkDestroyPipeline(device.handle, probeUpdate, nullptr);
    const auto release = [&](const Pipelines& stages) {
        vkDestroyPipeline(device.handle, stages.capture, nullptr);
        vkDestroyPipeline(device.handle, stages.lookup, nullptr);
        vkDestroyPipeline(device.handle, stages.trace, nullptr);
        vkDestroyPipeline(device.handle, stages.resolve, nullptr);
        vkDestroyPipeline(device.handle, stages.update, nullptr);
    };
    release(pipelines);
    if (complete) {
        release(complete->pipelines);
        complete.reset();
    }
    vkDestroyPipelineLayout(device.handle, layout, nullptr);
}
} // namespace cosmic::vk
