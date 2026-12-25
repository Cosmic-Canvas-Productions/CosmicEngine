#include "SceneBuffers.hpp"
#include "WorkingLayers.hpp"
#include <Renderer/TextureQueue.hpp>
#include <Renderer/Emitters.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace cosmic::vk {
namespace {
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;

// Called after this slot's fence. Other slots never reference these buffers.
bool reserve(Device& device, VkDescriptorSet set, uint32_t binding, Buffer& buffer,
             size_t& capacity, size_t count, size_t stride) {
    const auto needed = std::max<size_t>(1, count);
    if (capacity >= needed) return false;
    const auto limit = device.maxStorageRange / stride;
    if (needed > limit) throw std::length_error("Scene exceeds the device storage buffer range");
    const auto next = std::min(limit, std::bit_ceil(needed));
    Buffer candidate;
    device.buffer(candidate, next * stride, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkDescriptorBufferInfo info{candidate.handle, 0, next * stride};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.dstBinding = binding;
    write.descriptorCount = 1;
    write.descriptorType = storage;
    write.pBufferInfo = &info;
    vkUpdateDescriptorSets(device.handle, 1, &write, 0, nullptr);
    device.destroy(buffer);
    buffer = candidate;
    capacity = next;
    return true;
}
} // namespace

VkDescriptorSetLayout SceneBuffers::createLayout(Device& device) {
    VkDescriptorSetLayoutBinding bindings[] = {
        {0, storage, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, storage, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {2, storage, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {3, storage, 1, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {4, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {5, storage, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {6, storage, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr}
    };
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(std::size(bindings))-(device.pullRasterUVs ? 0u : 2u);
    info.pBindings = bindings;
    VkDescriptorSetLayout layout{};
    check(vkCreateDescriptorSetLayout(device.handle, &info, nullptr, &layout), "Create GPU scene layout");
    return layout;
}

void SceneBuffers::bindBackdrop(Device& device,VkImageView view) const {
    VkDescriptorImageInfo image{VK_NULL_HANDLE,view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet=set;
    write.dstBinding=4;
    write.descriptorCount=1;
    write.descriptorType=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo=&image;
    vkUpdateDescriptorSets(device.handle,1,&write,0,nullptr);
}

void SceneBuffers::update(Device& device, const RenderScene& scene, SceneStats& stats,
                          const streaming::TextureQueue* textures, std::span<const uint8_t> ages,
                          const WorkingLayers& working) {
    const auto records = scene.records();
    const auto table = scene.materials();
    if (reserve(device, set, 0, instances, instanceCapacity, records.size(), sizeof(InstanceData)))
        revision = 0;
    // Keep the first parameter vector per material at its original index.
    // The final vector is a directory. Two optional arrays hold lighting
    // and sampler state. Texture ages run backwards before the directory.
    const size_t ageRecords = textures ? (table.size()+3)/4 : 0;
    if (sceneId != scene.id()) {
        const bool extended = device.nativeTextures || std::ranges::any_of(table, &SceneMaterial::extended);
        if (extended && !device.extendedMaterials)
            throw std::invalid_argument("Extended materials were disabled at renderer creation");
        extendedMaterials = extended;
    }
    const auto poses=scene.materialPoses();
    if (!poses.empty() && (!device.nativeTextures || !extendedMaterials))
        throw std::invalid_argument("Animated materials require the authored material directory");
    const auto stride=scene.materialPoseStride();
    const size_t fixedEntries=table.size()*(extendedMaterials ? 3 : 1);
    const size_t entries=fixedEntries+poses.size()*stride;
    if (reserve(device, set, 1, materials, materialCapacity, entries+ageRecords+1, sizeof(glm::vec4)))
        sceneId = 0;
    const auto version = textures ? textures->stats().revision : working.revision();
    const bool full=sceneId!=scene.id() || textureRevision!=version;
    if (full || materialRevision!=scene.materialRevision()) {
        if (sceneId != scene.id()) revision = 0;
        sceneId = 0;
        auto* dst = static_cast<glm::vec4*>(materials.mapped);
        const size_t first=full ? 0 : table.size()-poses.size();
        for (size_t i = first; i < table.size(); ++i) {
            dst[i] = table[i].parameters;
            const auto logical=uint32_t(dst[i].x);
            if (textures) dst[i].x=textures->mapping()[logical];
            if (!working.mapping().empty() && (!textures || dst[i].x<0)) {
                // A zero placeholder is never sampled for a native channel.
                // Negative values select the permanent low mip array.
                const auto slice=working.slot(logical);
                dst[i].x=slice==WorkingLayers::absent ? 0.f :
                         textures ? -float(slice+1u) : float(slice);
            }
            if (extendedMaterials) {
                const auto& s = table[i].sampling;
                dst[table.size()+i] = glm::vec4(table[i].emission, float(table[i].lightingLayer));
                // Every component fits exactly in the 24-bit integer precision of a float.
                // The reflectance layer occupies the upper 15 bits of Y.
                // Store each sampler's upper three UV bits beside the
                // normal sampler. Z uses bits 0..11 for normal, 12..14 for
                // surface, 15 for sidedness, 16..18 for color, 19..21
                // for the occlusion selector and 22..23 for the source.
                const auto surface=(s.surface.bits&511u)|(table[i].reflectanceLayer<<9);
                const auto normal=s.normal.bits|((s.surface.bits>>9)<<12)|(uint32_t(table[i].frontOnly)<<15)|
                                  ((s.color.bits>>9)<<16)|(s.occlusion.channel()<<19);
                // Streaming can swap the working image slot independently
                // of the immutable source directory.
                const auto source=device.nativeTextures ? uint32_t(table[i].parameters.x)+1u : 0u;
                static_assert(maxMaterialSources==(1u<<17)-1);
                dst[2*table.size()+i] = glm::vec4(float((s.color.bits&511u)|((source&32767u)<<9)), float(surface),
                    float(normal|((source>>15)<<22)), float(s.emission.bits|((s.occlusion.bits&4095u)<<12)));
            }
        }
        // Draw and ray shaders use the same per-frame directory. Texture
        // addresses remain immutable. Only numeric rows and transform
        // coefficients are repeated for independent motion controllers.
        static_assert(MaterialPose::medium==10 && MaterialPose::rows==11);
        for (size_t i=0;i<poses.size();++i) {
            const auto& pose=poses[i];
            auto* next=std::ranges::copy(pose.factors,dst+fixedEntries+i*stride).out;
            for (const auto& t:pose.transforms) {
                *next++=glm::vec4(float(t.source),t.offset[0],t.offset[1],t.basis ? 1.f : 0.f);
                *next++=t.basis ? *t.basis : glm::vec4(std::cos(t.rotation),std::sin(t.rotation),t.scale[0],t.scale[1]);
            }
        }
        auto flush=[&](size_t base,size_t count) {
            if (count) check(vmaFlushAllocation(device.allocator,materials.allocation,
                                               base*sizeof(glm::vec4),count*sizeof(glm::vec4)),
                             "Flush scene material table");
        };
        if (full) {
            const uint32_t directory=extendedMaterials ? uint32_t(table.size()) : 0u;
            dst[materialCapacity-1]=glm::vec4(float(directory&65535u),float(directory>>16),
                                              float(poses.size()),float(stride));
            flush(materialCapacity-1,1);
            flush(0,entries);
        } else {
            // Sampler encodings are constant. The first array can change
            // coverage, and the second can change emissive radiance.
            flush(first,poses.size());
            flush(table.size()+first,poses.size());
            flush(fixedEntries,entries-fixedEntries);
        }
        stats.materialUploads=uint32_t(table.size()-first);
        materialRevision=scene.materialRevision();
        textureRevision = version;
        sceneId = scene.id();
    }
    if (!ages.empty() && ageRecords) {
        auto* dst = static_cast<glm::vec4*>(materials.mapped);
        for (size_t i = 0; i < table.size(); ++i)
            dst[materialCapacity-2-i/4][int(i%4)] = float(ages[uint32_t(table[i].parameters.x)]);
        check(vmaFlushAllocation(device.allocator,materials.allocation,(materialCapacity-ageRecords-1)*sizeof(glm::vec4),
                                 ageRecords*sizeof(glm::vec4)),"Flush texture age table");
    }
    if (revision == scene.revision()) return;

    // Coalesce consecutive changes. Each frame slot can have missed a different
    // set of edits, including a deletion and reuse of the very same index.
    for (size_t i = 0; i < records.size();) {
        if (scene.recordRevision(i) <= revision) {
            ++i;
            continue;
        }
        const auto first = i++;
        while (i < records.size() && scene.recordRevision(i) > revision) ++i;
        const auto range = records.subspan(first, i - first);
        check(vmaCopyMemoryToAllocation(device.allocator, range.data(), instances.allocation,
                                      first * sizeof(InstanceData), range.size_bytes()), "Update scene instances");
        stats.instanceUploads += static_cast<uint32_t>(range.size());
    }
    revision = scene.revision();
}

void SceneBuffers::updateLighting(Device& device, const Lighting& lighting, const glm::mat4& camera,
                                  const Environment::Header& sky, const glm::mat4& shadow, const Fog& fog,
                                  bool projectLights, const LightState& previous, uint64_t moved, const CameraPose& pose) {
    buildLightPages(lightPages,device.maxStorageRange,lighting,camera,sky,&filmCache,&pose);
    auto& grid=lightPages.front();
    if (moved) grid.movement(previous,moved);
    grid.shadow = shadow;
    grid.fog = fog;
    const auto& triangles = lighting.triangles;
    const auto samples=lighting.emitterPaint;
    const auto maxRecords=device.maxStorageRange/sizeof(LightTriangle);
    if (triangles.size()>maxRecords || samples.size()>maxRecords-triangles.size())
        throw std::length_error("Emissive triangles exceed the device storage buffer range");
    // Validate public triangle data before growing any GPU buffer. Keep
    // the per-slot result across intensity, range and camera changes.
    const bool upload = !std::ranges::equal(uploaded,triangles) || !std::ranges::equal(samples,paint);
    if (upload)
        for (const auto& triangle:triangles)
            if (triangle.paint>samples.size()) throw std::invalid_argument("Invalid emitting triangle texture index");
    const auto points = lighting.points;
    bool refresh = upload || projected.size() != points.size();
    for (size_t i = 0; !refresh && i < points.size(); ++i) {
        const auto& light = points[i];
        if (!light.mesh.count) continue;
        const auto& cache = projected[i];
        refresh = cache.mesh != light.mesh || cache.center != light.position ||
                  cache.radius != light.sourceRadius || (projectLights && !cache.fitted);
    }
    std::vector<CachedProjection> next;
    std::vector<EmitterNode> nodes;
    if (refresh) {
        next.resize(points.size());
        for (size_t i = 0; i < points.size(); ++i) {
            const auto& light = points[i];
            if (!light.mesh.count) continue;
            validateEmitter(light,triangles);
            auto& cache = next[i];
            cache = {light.mesh,light.position,light.sourceRadius};
            if (projectLights) {
                cache.projection = EmitterProjection::fit(light,triangles);
                cache.fitted = true;
                // Two independently powered sources can share one range.
                // Its bounds and traversal order are geometric properties.
                size_t j = 0;
                while (j < i && (next[j].mesh.first != light.mesh.first ||
                                 next[j].mesh.count != light.mesh.count)) ++j;
                if (j == i) cache.projection.accelerate(light.mesh,triangles,nodes);
                else {
                    cache.projection.firstNode = next[j].projection.firstNode;
                    cache.projection.endNode = next[j].projection.endNode;
                }
            }
        }
    }
    if (upload) {
        uploaded.reserve(triangles.size());
        paint.reserve(samples.size());
    }
    const size_t paintStart=refresh ? triangles.size()+nodes.size() : firstPaint;
    if (paintStart>maxRecords-samples.size()) throw std::length_error("Emissive records exceed the storage range");
    const bool replaced = reserve(device, set, 3, emitters, emitterCapacity,
                                  paintStart+samples.size(),sizeof(LightTriangle));
    if (upload || replaced || !nodes.empty() || firstPaint!=paintStart) {
        // A failed copy leaves no CPU stamp claiming the old contents.
        // Growing the node tail can also replace a previously valid prefix.
        uploaded.clear();
        paint.clear();
        projected.clear();
        if ((upload || replaced) && !triangles.empty())
            check(vmaCopyMemoryToAllocation(device.allocator,triangles.data(),emitters.allocation,0,triangles.size_bytes()),
                  "Upload emissive triangles");
        if (!nodes.empty())
            check(vmaCopyMemoryToAllocation(device.allocator,nodes.data(),emitters.allocation,triangles.size_bytes(),
                                             nodes.size()*sizeof(EmitterNode)), "Upload emissive hierarchy");
        if (!samples.empty())
            check(vmaCopyMemoryToAllocation(device.allocator,samples.data(),emitters.allocation,
                                             paintStart*sizeof(LightTriangle),samples.size_bytes()),"Upload emitter UVs");
        firstPaint=uint32_t(paintStart);
        paint.assign(samples.begin(),samples.end());
        uploaded.assign(triangles.begin(),triangles.end());
    }
    if (refresh) projected.swap(next);
    for (size_t i=0;i<points.size();++i) {
        auto& page=lightPages[i/LightGrid::capacity];
        const size_t slot=i%LightGrid::capacity;
        page.points[slot].firstPaint=firstPaint;
        if (projectLights && points[i].mesh.count) page.projections[slot]=projected[i].projection;
    }
    reserve(device,set,2,lights,lightingCapacity,lightPages.size(),sizeof(LightGrid));
    const auto bytes=(lightPages.size()-1)*sizeof(LightGrid)+
        (projectLights ? sizeof(LightGrid) : offsetof(LightGrid,projections));
    check(vmaCopyMemoryToAllocation(device.allocator,lightPages.data(),lights.allocation,0,bytes),
          "Update light grid pages");
}

void SceneBuffers::destroy(Device& device) {
    device.destroy(lights);
    device.destroy(emitters);
    device.destroy(instances);
    device.destroy(materials);
}

} // namespace cosmic::vk
