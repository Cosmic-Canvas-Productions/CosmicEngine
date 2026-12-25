#include "DeformationStream.hpp"
#include "GeometryUpload.hpp"
#include "Materials.hpp"
#include "PipelineBatch.hpp"
#include "skinCS.h"
#include "skinDualCS.h"
#include <Animation/DualQuaternion.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace cosmic::vk {
namespace {
struct SkinRange {
    uint32_t bindOffset, previousOffset, firstGroup, groups, historyOnly;
    uint32_t stride, normalOffset, initialize, firstTangent;
};
constexpr uint32_t previousSlot = 24;
constexpr uint32_t vectorBytes = 3*sizeof(float);
constexpr size_t maxRuns = 32;
static_assert(sizeof(Vertex) == 40 && offsetof(Vertex,normal) == 12 && previousSlot+12 <= sizeof(Vertex));

// Preserve the CPU palette and quantized influences. Only the GPU copy
// needs dense local joint indices. A section using a contiguous prefix
// already has those indices, even if its skeleton has unused joints.
using WeightWords = std::array<uint32_t,4>;
static_assert(sizeof(WeightWords) == sizeof(SkinWeights));

void compactWeights(std::vector<WeightWords>& gpuWeights, std::span<const SkinWeights> input,
                    const SkinSection& skin, uint32_t count, uint32_t firstDual, auto&& copyDual) {
    const bool dense=skin.supports.back().joint+1==skin.supports.size();
    if (dense && skin.elements.empty()) return;
    if (gpuWeights.empty()) {
        gpuWeights.resize(input.size());
        std::memcpy(gpuWeights.data(),input.data(),input.size_bytes());
    }
    std::vector<uint32_t> remap;
    if (!dense) {
        remap.resize(skin.jointCount);
        for (uint32_t slot=0;slot<skin.supports.size();++slot) remap[skin.supports[slot].joint]=slot;
    }
    // Preserve the established descriptor and task layout. Rows with more
    // than four influences address a tail of (joint, float) pairs after
    // the compact rows, two pairs per uint4. Offsets count individual pairs.
    const auto first=uint32_t(gpuWeights.size()*2);
    gpuWeights.resize(gpuWeights.size()+(skin.elements.size()+1)/2);
    for (size_t i=0;i<skin.elements.size();++i) {
        const auto [joint,weight]=skin.elements[i];
        auto& words=gpuWeights[(first+i)/2];
        words[(i&1)*2]=dense ? joint : remap[joint];
        words[(i&1)*2+1]=std::bit_cast<uint32_t>(weight);
    }
    // For dual rows the joint word references a signed dual frame in
    // the palette tail. The mapping is static across all animated poses.
    struct Anchor { uint32_t group, start; };
    std::vector<Anchor> anchors;
    if (!skin.dual.empty()) {
        anchors.resize(skin.jointCount);
        for (uint32_t group=0;group<skin.dual.size();++group) {
            const auto& support=skin.dual[group];
            anchors[support.anchor]={group,firstDual};
            for (const auto joint:support.joints) {
                copyDual(support.anchor,joint,dense ? joint : remap[joint]);
                ++firstDual;
            }
        }
    }
    for (uint32_t k=0;k<count;++k) {
        const auto i=skin.firstWeight+k;
        auto& words=gpuWeights[i];
        const auto& w=input[i];
        if (w.extended()) {
            words[0]=first+w.firstElement();
            if (w.dualTagged()) {
                const auto [group,start]=anchors[skin.elements[w.firstElement()].joint];
                const auto& joints=skin.dual[group].joints;
                for (uint32_t j=0;j<w.elementCount();++j) {
                    const auto joint=skin.elements[w.firstElement()+j].joint;
                    const auto at=std::ranges::lower_bound(joints,joint);
                    const auto index=words[0]+j;
                    gpuWeights[index/2][(index&1)*2]=start+uint32_t(at-joints.begin());
                }
            }
        } else if (!dense) {
            words[0]=words[1]=0;
            for (unsigned j=0;j<4 && w.weight(j);++j)
                words[j/2]|=remap[w.joint(j)]<<(16*(j&1));
        }
    }
}

void appendCopy(std::vector<VkBufferCopy>& list, VkBufferCopy copy) {
    if (!list.empty()) {
        auto& last = list.back();
        if (last.srcOffset+last.size == copy.srcOffset && last.dstOffset+last.size == copy.dstOffset) {
            last.size += copy.size;
            return;
        }
    }
    list.push_back(copy);
}
} // namespace

void DeformationStream::init(const Geometry& geometry) {
    layout = geometry.deformation;
    if (!layout) return;
    layout->validate(geometry.vertices,geometry.indices);
    bindTangents=!geometry.vertexTangents.empty();
    first = VkDeviceSize(layout->firstVertex()) * sizeof(Vertex);
    rest = geometry.vertices.size_bytes();
    bytes = layout->rest().size_bytes();
}

void DeformationStream::selectSkin(const Device& device, bool allowGpu, const ShaderPair& shaders) {
    if (!layout) return;
    // Choose the physical layout before allocating the shared vertex
    // buffer. Only the GPU kernel writes the compact previous positions.
    jointCount = 0;
    uint64_t dualCount{};
    uint64_t weightBytes=layout->skinWeights().size_bytes();
    if (bindTangents) weightBytes+=layout->skinWeights().size()*sizeof(glm::vec4);
    for (const auto& part:layout->sections()) {
        jointCount+=uint32_t(part.skin.supports.size());
        weightBytes+=((part.skin.elements.size()+1)/2)*sizeof(WeightWords);
        for (const auto& group:part.skin.dual) dualCount+=group.joints.size();
    }
    const bool packedHistory = shaders.packedPoseHistory;
    const auto tail = !packedHistory ? 2*bytes :
                      shaders.planarPoseHistory ? 3*vectorBytes*layout->rest().size() : bytes;
    gpu = jointCount && allowGpu && device.indirect.compute &&
          rest+tail <= device.maxStorageRange &&
          weightBytes <= device.maxStorageRange &&
          sizeof(SkinTransform)*(jointCount+dualCount) <= device.maxStorageRange;
    packed = gpu && packedHistory;
    planar = packed && shaders.planarPoseHistory;
    if (rest + (gpu ? tail : 2*bytes) > UINT32_MAX)
        throw std::length_error("Deformation history exceeds shader byte addressing");
}

void DeformationStream::initMorphs(const Geometry& geometry,const Materials& materials) {
    const auto parts=layout->sections();
    if (std::ranges::none_of(parts,[](const auto& part) { return part.morph.has_value(); })) return;
    morphRows.resize(parts.size());
    attributes=materials.attributeBuffer();
    // Resolve sparse directory addresses once. Require the exact authored
    // bind data, including all UV channels, across the entire section.
    // Adjacent source ranges can share pages or split a section.
    const auto bind=[&](auto ranges,auto payload,auto starts,auto input,auto destination) {
        if (ranges.size()!=starts.size() || (!ranges.empty() && !attributes))
            throw std::logic_error("Missing morph attribute directory");
        const auto stride=[](const auto& range) {
            if constexpr (requires { range.stride; }) return range.stride;
            else return 1u;
        };
        std::vector<size_t> offsetsIn;
        offsetsIn.reserve(ranges.size());
        size_t used{};
        for (const auto& range:ranges) {
            offsetsIn.push_back(used);
            used+=size_t(range.count)*stride(range);
        }
        for (size_t i=0;i<parts.size();++i) {
            const auto& part=parts[i];
            if (!part.morph) continue;
            const auto restData=part.morph->read(layout->restAttributes(),part.vertexCount).*input;
            const auto width=uint32_t(restData.size()/part.vertexCount);
            const auto rows=(width+1)/2;
            const auto end=part.firstVertex+part.vertexCount;
            auto next=std::lower_bound(ranges.begin(),ranges.end(),part.firstVertex,[](const auto& r,uint32_t v) {
                return r.firstVertex+r.count<=v;
            });
            if (restData.empty()) {
                if (next!=ranges.end() && next->firstVertex<end)
                    throw std::invalid_argument("Incomplete morph bind attributes");
                continue;
            }
            auto& firstRow=morphRows[i].*destination;
            for (auto vertex=part.firstVertex;vertex<end;++next) {
                if (next==ranges.end() || next->firstVertex>vertex || stride(*next)!=width)
                    throw std::invalid_argument("Morph attribute range mismatch");
                const auto index=size_t(next-ranges.begin());
                const auto from=vertex-next->firstVertex;
                const auto to=vertex-part.firstVertex;
                const auto count=std::min(end-vertex,next->count-from);
                const auto row=starts[index]+rows*from;
                if (!to) firstRow=row;
                if (row!=firstRow+rows*to || !std::ranges::equal(
                        payload.subspan(offsetsIn[index]+size_t(from)*width,size_t(count)*width),
                        restData.subspan(size_t(to)*width,size_t(count)*width)))
                    throw std::invalid_argument("Different morph bind attributes");
                vertex+=count;
            }
            directCapacity+=sizeof(glm::vec4)*rows*part.vertexCount;
        }
    };
    bind(geometry.tangentRanges,geometry.vertexTangents,materials.tangentRows(),
         &MorphAttributes::tangents,&MorphRows::tangents);
    bind(geometry.vertexColorRanges,geometry.vertexColors,materials.colorRows(),
         &MorphAttributes::colors,&MorphRows::colors);
    bind(geometry.uvRanges,geometry.additionalUV,materials.uvRows(),
         &MorphAttributes::additionalUV,&MorphRows::uv);
}

void DeformationStream::initSkin(Device& device,PipelineBatch& batch,uint32_t frames,const Geometry& geometry,
                                 const Materials& materials,GeometryUpload* pending) {
    if (!layout) return;
    sections.resize(layout->sections().size());
    initMorphs(geometry,materials);
    std::vector<WeightWords> gpuWeights;
    auto initTangents=[&] {
        const auto starts=materials.tangentRows();
        if (starts.empty()) return;
        attributes=materials.attributeBuffer();
        const auto ranges=geometry.tangentRanges;
        if (!attributes || ranges.size()!=starts.size()) throw std::logic_error("Missing vertex tangent storage");
        std::vector<size_t> inputs;
        size_t used{};
        for (const auto& range:ranges) {
            inputs.push_back(used);
            used+=range.count;
        }
        const auto parts=layout->sections();
        for (size_t i=0;i<parts.size();++i) {
            const auto& part=parts[i];
            if (part.morph) continue; // Already includes its exact, posed tangent frame.
            const auto stop=part.firstVertex+part.vertexCount;
            auto next=std::lower_bound(ranges.begin(),ranges.end(),part.firstVertex,[](const auto& r,uint32_t v) {
                return r.firstVertex+r.count<=v;
            });
            for (;next!=ranges.end() && next->firstVertex<stop;++next) {
                const auto index=size_t(next-ranges.begin());
                const auto low=std::max(part.firstVertex,next->firstVertex);
                const auto count=std::min(stop,next->firstVertex+next->count)-low;
                const auto src=low-next->firstVertex,dst=low-part.firstVertex;
                const auto data=geometry.vertexTangents.subspan(inputs[index]+src,count);
                if (gpu && part.skin) {
                    // Reuse the static influence descriptor. Bind tangents
                    // remain immutable even when the posed frame is mirrored.
                    if (!firstTangent) {
                        auto weightsIn=layout->skinWeights();
                        if (gpuWeights.empty()) {
                            gpuWeights.resize(weightsIn.size());
                            std::memcpy(gpuWeights.data(),weightsIn.data(),weightsIn.size_bytes());
                        }
                        firstTangent=uint32_t(gpuWeights.size());
                        gpuWeights.resize(gpuWeights.size()+weightsIn.size());
                    }
                    std::memcpy(gpuWeights.data()+firstTangent+part.skin.firstWeight+dst,data.data(),data.size_bytes());
                } else {
                    if (tangentParts.empty()) tangentParts.resize(parts.size());
                    auto& target=tangentParts[i];
                    if (target.rest.empty()) target.rest.resize(part.vertexCount);
                    std::ranges::copy(data,target.rest.begin()+dst);
                    target.ranges.push_back({dst,count,starts[index]+src});
                    directCapacity+=data.size_bytes();
                    if (part.vertexCount>tangentScratch.size()) tangentScratch.resize(part.vertexCount);
                }
            }
        }
    };
    if (!gpu) {
        for (const auto& part : layout->sections()) directCapacity += sizeof(Vertex)*part.vertexCount;
        initTangents();
        return;
    }
    uint32_t nextJoint = 0;
    std::vector<glm::uvec4> tasks;
    std::vector<std::pair<uint32_t,uint32_t>> spans;
    const auto save = [&](uint32_t start, uint32_t end) {
        for (uint32_t i = start; i < end; i += 64)
            tasks.emplace_back(i,UINT32_MAX,0u,std::min(64u,end-i));
    };
    for (const auto& part : layout->sections()) {
        offsets.push_back({uint32_t(tasks.size()),uint32_t(copies.size()),uint32_t(dualCopies.size())});
        if (packed) spans.emplace_back(part.firstVertex,part.firstVertex+part.vertexCount);
        if (part.skin) {
            const auto& binding = part.skin;
            const auto begin = jointCount == layout->jointCount() ? binding.firstJoint : nextJoint;
            nextJoint += uint32_t(binding.supports.size());
            // Record one transfer per consecutive range. A dense layout
            // keeps original binding order and allows a full-pose memcpy.
            for (uint32_t k = 0; k < binding.supports.size(); ++k) {
                const auto source = binding.firstJoint+binding.supports[k].joint;
                if (k && source == copies.back().first+copies.back().count) ++copies.back().count;
                else copies.push_back({source,begin+k,1});
            }
            compactWeights(gpuWeights,layout->skinWeights(),binding,part.vertexCount,
                           jointCount+uint32_t(dualCopies.size()),[&](uint32_t anchor,uint32_t joint,uint32_t slot) {
                dualCopies.push_back({binding.firstJoint+anchor,binding.firstJoint+joint,begin+slot});
            });
            for (uint32_t j = 0; j < part.vertexCount; j += 64)
                tasks.emplace_back(part.firstVertex+j,binding.firstWeight+j,begin,
                                   std::min(64u,part.vertexCount-j));
        } else {
            if (packed) save(part.firstVertex,part.firstVertex+part.vertexCount);
            directCapacity += sizeof(Vertex)*part.vertexCount;
        }
    }
    groups = uint32_t(tasks.size());
    offsets.push_back({groups,uint32_t(copies.size()),uint32_t(dualCopies.size())});
    if (packed) {
        // The shader tests an envelope. Initialize the gaps once, on
        // the first pose submission. Rigid vertices never change after
        // that, even if a different scene uses the same geometry.
        uint32_t cursor = layout->firstVertex();
        std::ranges::sort(spans);
        for (auto [start,end] : spans) {
            save(cursor,start);
            cursor = end;
        }
        save(cursor,layout->firstVertex()+uint32_t(layout->rest().size()));
    }
    initialGroups = uint32_t(tasks.size());
    initTangents();
    const Device::StaticUpload streams[] = {
        {weights,gpuWeights.empty() ? std::as_bytes(layout->skinWeights()) : std::as_bytes(std::span(gpuWeights)),0},
        {work,std::as_bytes(std::span(tasks)),0}
    };
    if (pending) {
        if (gpuWeights.empty())
            pending->buffer(streams[0],[this](const Geometry&) { return std::as_bytes(layout->skinWeights()); });
        else
            pending->buffer(streams[0],[packedWeights=std::move(gpuWeights)](const Geometry&) {
                return std::as_bytes(std::span(packedWeights));
            });
        pending->buffer(streams[1]);
    } else device.uploadStatic(streams);
    // Each section can contribute at most one run, plus rigid gaps
    // on the first frame. Smaller layouts never need CPU task data.
    if (sections.size() >= maxRuns) taskList = std::move(tasks);
    constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
    const VkDescriptorSetLayoutBinding inputs[] = {
        {0,storage,1,compute,nullptr}, {1,storage,1,compute,nullptr},
        {2,storage,1,compute,nullptr}, {3,storage,1,compute,nullptr}, {4,storage,1,compute,nullptr}
    };
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(std::size(inputs));
    info.pBindings = inputs;
    check(vkCreateDescriptorSetLayout(device.handle,&info,nullptr,&bindings),"Create skin bindings");
    const VkDescriptorPoolSize descriptors{storage,info.bindingCount*frames};
    VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    create.poolSizeCount = 1;
    create.pPoolSizes = &descriptors;
    create.maxSets = frames;
    check(vkCreateDescriptorPool(device.handle,&create,nullptr,&pool),"Create skin descriptor pool");
    VkPushConstantRange range{compute,0,sizeof(SkinRange)};
    VkPipelineLayoutCreateInfo pipeline{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline.pushConstantRangeCount = 1;
    pipeline.pPushConstantRanges = &range;
    pipeline.setLayoutCount = 1;
    pipeline.pSetLayouts = &bindings;
    check(vkCreatePipelineLayout(device.handle,&pipeline,nullptr,&skinLayout),"Create skin pipeline layout");
    if (!dualCopies.empty()) batch.compute(skin,skinLayout,skinDualCS,"skinDual");
    else batch.compute(skin,skinLayout,skinCS,"skin");
}

void DeformationStream::initFrame(Device& device, PoseFrame& frame, VkBuffer vertices) const {
    if (!skin) return;
    device.buffer(frame.joints,sizeof(SkinTransform)*(jointCount+dualCopies.size()),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &bindings;
    check(vkAllocateDescriptorSets(device.handle,&alloc,&frame.set),"Allocate skin descriptors");
    const VkDescriptorBufferInfo buffers[] = {{vertices,0,VK_WHOLE_SIZE},{weights.handle,0,VK_WHOLE_SIZE},
        {frame.joints.handle,0,VK_WHOLE_SIZE},{work.handle,0,VK_WHOLE_SIZE},
        {attributes ? attributes : vertices,0,VK_WHOLE_SIZE}};
    VkWriteDescriptorSet writes[std::size(buffers)]{};
    for (uint32_t i = 0; i < std::size(writes); ++i) {
        auto& w = writes[i];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = frame.set;
        w.dstBinding = i;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &buffers[i];
    }
    vkUpdateDescriptorSets(device.handle,uint32_t(std::size(writes)),writes,0,nullptr);
    frame.taskBinding = work.handle;
}

void DeformationStream::destroy(Device& device) {
    vkDestroyPipeline(device.handle,skin,nullptr);
    vkDestroyPipelineLayout(device.handle,skinLayout,nullptr);
    vkDestroyDescriptorPool(device.handle,pool,nullptr);
    vkDestroyDescriptorSetLayout(device.handle,bindings,nullptr);
    device.destroy(weights);
    device.destroy(work);
}

Device::StaticUpload DeformationStream::stream(Buffer& buffer, std::span<const Vertex> vertices,
                                                VkBufferUsageFlags usage) const {
    if (planar)
        return {buffer,std::as_bytes(vertices),usage,0,0,false,3*vectorBytes*layout->rest().size()};
    if (layout && !packed) usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    return {buffer,std::as_bytes(vertices),usage,first,bytes,packed};
}

glm::uvec4 DeformationStream::parameters(const PoseFrame& frame, bool sharedMotion) const {
    if (!layout) return {};
    // Until the first pose dispatch the live array is the bind pose.
    if (planar && !historyInitialized && !frame.changed)
        return {layout->firstVertex(),uint32_t(layout->rest().size()),layout->firstVertex(),0};
    const bool moved = frame.changed || sharedMotion;
    const uint32_t history = planar ? (moved ? 4u : 3u) : moved ? (packed ? 2u : 1u) : 0u;
    return {layout->firstVertex(),uint32_t(layout->rest().size()),uint32_t(rest / sizeof(Vertex)),history};
}

void DeformationStream::selectSections(const RenderScene& scene, std::span<const Draw> draws) {
    // All copies of one primitive share a vertex stream. One shown copy
    // is enough, even outside the camera or without a shadow material.
    // These keys cache only the CPU selection, never an upload receipt.
    if (selectionScene == scene.id() && selectionVisibility == scene.visibilityRevision() &&
        selectionTopology == scene.topologyRevision()) return;
    for (auto& section : sections) section.visible = false;
    const auto parts = layout->sections();
    for (const auto& draw : draws) {
        if (draw.hidden) continue;
        if (const auto* part = layout->section(draw.primitiveIndex))
            sections[size_t(part-parts.data())].visible = true;
    }
    selectionScene = scene.id();
    selectionVisibility = scene.visibilityRevision();
    selectionTopology = scene.topologyRevision();
}

void DeformationStream::schedule(Device& device, PoseFrame& frame) {
    // Limit command recording when moving and held actors alternate.
    // The slot fence has retired, so its work binding can safely change.
    const bool full = skinned == layout->skinWeights().size();
    const bool fragmented = runs.size() > maxRuns;
    const bool compact = fragmented && !full && (frame.tasks.handle || !device.allocationLimit);
    if (compact) {
        if (!frame.tasks.handle)
            device.buffer(frame.tasks,taskList.size()*sizeof(glm::uvec4),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        auto* out = static_cast<glm::uvec4*>(frame.tasks.mapped);
        uint32_t next = 0;
        for (const auto& run : runs) {
            for (auto task : std::span(taskList).subspan(run.first,run.count)) {
                if (run.historyOnly) task.y = UINT32_MAX;
                out[next++] = task;
            }
        }
        taskBytes = next*sizeof(glm::uvec4);
        check(vmaFlushAllocation(device.allocator,frame.tasks.allocation,0,taskBytes),"Flush skin work");
        runs.assign(1,Run{0,next,false});
    } else if (full || fragmented) {
        // Keep the original single dispatch under an allocation limit.
        runs.assign(1,Run{0,historyInitialized ? groups : initialGroups,false});
        skinned = uint32_t(layout->skinWeights().size());
    }

    const auto binding = compact ? frame.tasks.handle : work.handle;
    if (binding == frame.taskBinding) return;
    const VkDescriptorBufferInfo tasks{binding,0,VK_WHOLE_SIZE};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = frame.set;
    write.dstBinding = 3;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &tasks;
    vkUpdateDescriptorSets(device.handle,1,&write,0,nullptr);
    frame.taskBinding = binding;
}

void DeformationStream::prepareTangents(const RenderScene& scene,size_t section,
                                        std::span<const Vertex> posed,std::byte* out) {
    if (tangentParts.empty() || tangentParts[section].rest.empty()) return;
    const auto& stream=tangentParts[section];
    const auto& part=layout->sections()[section];
    auto result=std::span(tangentScratch).first(part.vertexCount);
    if (const auto& binding=part.skin) {
        const auto transforms=scene.jointTransforms().subspan(binding.firstJoint,binding.jointCount);
        const auto bases=binding.dual.empty() ? std::span<const glm::dmat3>{} :
                         scene.jointBases().subspan(binding.firstJoint,binding.jointCount);
        const auto rows=layout->skinWeights().subspan(binding.firstWeight,part.vertexCount);
        for (size_t i=0;i<result.size();++i) {
            const auto m=rows[i].evaluate(transforms,binding.elements,bases);
            result[i]=m.tangent(stream.rest[i],posed[i].normal);
        }
    } else {
        deformTangents(layout->rest(part.primitive),posed,part.indices,part.firstVertex,stream.rest,result);
    }
    for (const auto& range:stream.ranges) {
        const auto data=result.subspan(range.first,range.count);
        std::memcpy(out+directBytes,data.data(),data.size_bytes());
        appendCopy(attributeUpdates,{directBytes,sizeof(glm::vec4)*range.destination,data.size_bytes()});
        directBytes+=data.size_bytes();
    }
}

void DeformationStream::prepareMorph(const RenderScene& scene,size_t section,std::byte* out) {
    const auto& part=layout->sections()[section];
    const auto rows=morphRows[section];
    const auto data=scene.morphAttributes(part.primitive);
    const auto upload=[&](auto values,uint32_t firstRow) {
        if (values.empty()) return;
        std::memcpy(out+directBytes,values.data(),values.size_bytes());
        appendCopy(attributeUpdates,{directBytes,sizeof(glm::vec4)*firstRow,values.size_bytes()});
        directBytes+=values.size_bytes();
    };
    upload(data.tangents,rows.tangents);
    upload(data.colors,rows.colors);
    const auto stride=part.morph->stride;
    if (!(stride&1)) {
        upload(data.additionalUV,rows.uv);
        return;
    }
    // A final unpaired float2 has its own padded row for every vertex.
    const auto start=directBytes;
    const auto size=sizeof(glm::vec2)*stride;
    for (size_t i=0;i<part.vertexCount;++i) {
        std::memcpy(out+directBytes,data.additionalUV.data()+i*stride,size);
        std::memset(out+directBytes+size,0,sizeof(glm::vec2));
        directBytes+=size+sizeof(glm::vec2);
    }
    appendCopy(attributeUpdates,{start,sizeof(glm::vec4)*rows.uv,directBytes-start});
}

void DeformationStream::prepareSections(Device& device, PoseFrame& frame, const RenderScene& scene) {
    // All cameras share the live and previous positions. Retire motion
    // from the last changed submission once, even after any idle frames.
    // A scene switch replaces all live vertices and leaves the previous
    // stream in the other scene until the next changed submission.
    const bool replace = sceneId && scene.id() != sceneId;
    const auto parts = layout->sections();
    runs.clear();
    remember.clear();
    updates.clear();
    attributeUpdates.clear();
    skinned = streamed = 0;
    taskBytes = jointBytes = directBytes = 0;
    auto append = [&](uint32_t begin, uint32_t end, bool historyOnly) {
        if (begin == end) return;
        if (!runs.empty() && runs.back().first+runs.back().count == begin &&
            runs.back().historyOnly == historyOnly) runs.back().count += end-begin;
        else runs.push_back({begin,end-begin,historyOnly});
    };
    for (size_t i = 0; i < parts.size(); ++i) {
        const auto& part = parts[i];
        const auto stamp = scene.poseRevision(part.primitive);
        auto& state = sections[i];
        const bool changed = replace || stamp != state.uploaded;
        state.write = changed && (replace || state.visible);
        if (!state.write && (!state.visible || !state.retire)) {
            // Parked sections can be shown later, after the live array
            // has changed. Save their bind data before the first write.
            if (planar && !historyInitialized) append(offsets[i].group,offsets[i+1].group,true);
            continue;
        }
        if (skin) append(offsets[i].group,offsets[i+1].group,!changed);
        if (skin && part.skin) {
            if (changed) skinned += part.vertexCount;
        } else {
            const auto offset = sizeof(Vertex)*part.firstVertex, size = sizeof(Vertex)*part.vertexCount;
            if (!packed) appendCopy(remember,{offset,rest+bytes+offset-first,size});
            if (changed) {
                const auto vertices = scene.posedSection(part.primitive);
                auto* out = static_cast<std::byte*>(frame.upload.mapped);
                std::memcpy(out+directBytes,vertices.data(),size);
                appendCopy(updates,{directBytes,offset,size});
                directBytes += size;
                streamed+=part.vertexCount;
                if (part.morph) prepareMorph(scene,i,out);
                else prepareTangents(scene,i,vertices,out);
            }
        }
    }
    if (!skin) return;
    if (!historyInitialized) append(groups,initialGroups,true);
    schedule(device,frame);
    if (!skinned) return;
    const auto joints = scene.jointTransforms();
    const bool full = skinned == layout->skinWeights().size();
    if (full && jointCount == joints.size()) {
        std::memcpy(frame.joints.mapped,joints.data(),joints.size_bytes());
        jointBytes = joints.size_bytes();
    } else {
        auto* out = static_cast<std::byte*>(frame.joints.mapped);
        for (size_t i = 0; i < parts.size(); ++i) {
            if (!full && !sections[i].write) continue;
            for (uint32_t j = offsets[i].copy; j < offsets[i+1].copy; ++j) {
                const auto& copy = copies[j];
                const auto span = joints.subspan(copy.first,copy.count);
                std::memcpy(out+sizeof(SkinTransform)*copy.slot,span.data(),span.size_bytes());
                jointBytes += span.size_bytes();
            }
        }
    }
    if (!dualCopies.empty()) {
        // Decompose once per oriented joint instead of once per vertex.
        // Match the CPU's double-precision sign test before narrowing the
        // quaternion. A single rounded half-turn can flip an entire limb.
        const auto decompose=[&](uint32_t index) {
            const auto& m=joints[index];
            const auto affine=glm::transpose(glm::mat4(m.x,m.y,m.z,glm::vec4(0,0,0,1)));
            return animation::DualJoint(affine,scene.jointBases()[index]);
        };
        struct DualFrame { glm::vec4 real,dual; glm::vec3 scale; uint32_t matrix; };
        static_assert(sizeof(DualFrame)==sizeof(SkinTransform));
        auto* out=static_cast<std::byte*>(frame.joints.mapped)+sizeof(SkinTransform)*jointCount;
        uint32_t previous=UINT32_MAX;
        glm::dquat anchor{};
        for (size_t i=0;i<parts.size();++i) {
            if (!full && !sections[i].write) continue;
            for (uint32_t j=offsets[i].dual;j<offsets[i+1].dual;++j) {
                const auto& copy=dualCopies[j];
                const auto q=decompose(copy.joint);
                if (previous!=copy.anchor) {
                    anchor=copy.anchor==copy.joint ? q.real : decompose(copy.anchor).real;
                    previous=copy.anchor;
                }
                const double sign=animation::rotationDot(anchor,q.real)<0 ? -1. : 1.;
                const auto signedPart=[&](const glm::dquat& x) {
                    return glm::vec4(glm::dvec4(x.x,x.y,x.z,x.w)*sign);
                };
                const DualFrame value{signedPart(q.real),signedPart(q.dual),glm::vec3(q.scale),copy.matrix};
                std::memcpy(out+sizeof(DualFrame)*j,&value,sizeof(DualFrame));
                jointBytes+=sizeof(DualFrame);
            }
        }
    }
    const auto size=sizeof(SkinTransform)*(jointCount+dualCopies.size());
    check(vmaFlushAllocation(device.allocator,frame.joints.allocation,0,size),
          "Flush joint matrices");
}

void DeformationStream::prepare(Device& device, PoseFrame& frame, const RenderScene& scene,
                                std::span<const Draw> draws, const SoftwareWorld& cpu) {
    if (layout.get() != scene.deformation())
        throw std::invalid_argument("Scene and renderer must share the same deformation layout");
    if (!layout) return;
    const bool population = scene.visibilityRevision()!=visibilityRevision ||
                            scene.topologyRevision()!=topologyRevision;
    const bool replace = sceneId && scene.id()!=sceneId;
    // A visible update can advance the overall revision past a parked
    // section. Recheck that section on reveal even without another edit.
    frame.changed = replace || (population && deferred) ||
                    (revision != scene.deformationRevision() &&
                     (sceneId != scene.id() || population || visibleRevision != scene.visibleDeformationRevision()));
    if (!frame.changed) return;
    const auto total = directCapacity + sizeof(HierarchyNode) * cpu.refit.size();
    if (total && !frame.upload.handle) device.buffer(frame.upload,total,VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    selectSections(scene,draws);
    prepareSections(device,frame,scene);
    auto written = directBytes;
    regions.clear();
    if (cpu) {
        // Refit in cached RAM. Parent visits repeatedly read both children,
        // which would be expensive on a write-combined staging allocation.
        nodes.resize(cpu.refit.size());
        auto* out = static_cast<std::byte*>(frame.upload.mapped);
        const auto parts = layout->sections();
        for (size_t i = 0; i < parts.size(); ++i) {
            if (!sections[i].write) continue;
            const auto posed = scene.posedSection(parts[i].primitive);
            for (const auto& range : cpu.refit.evaluateSection(i,posed,nodes)) {
                const auto changed = std::span(nodes).subspan(range.first,range.count);
                std::memcpy(out+written,changed.data(),changed.size_bytes());
                appendCopy(regions,{written,range.destination*sizeof(HierarchyNode),changed.size_bytes()});
                written += changed.size_bytes();
            }
        }
    }
    if (written) check(vmaFlushAllocation(device.allocator,frame.upload.allocation,0,written),"Flush deformation staging");
}

void DeformationStream::record(VkCommandBuffer cmd, const PoseFrame& frame, VkBuffer vertices, const SoftwareWorld& cpu) const {
    if (!frame.changed) return;
    auto barrier = [&](VkPipelineStageFlags2 from, VkAccessFlags2 source, VkPipelineStageFlags2 to, VkAccessFlags2 destination) {
        VkMemoryBarrier2 memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        memory.srcStageMask = from;
        memory.srcAccessMask = source;
        memory.dstStageMask = to;
        memory.dstAccessMask = destination;
        VkDependencyInfo info{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        info.memoryBarrierCount = 1;
        info.pMemoryBarriers = &memory;
        vkCmdPipelineBarrier2(cmd,&info);
    };
    constexpr auto all = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, copy = VK_PIPELINE_STAGE_2_COPY_BIT;
    constexpr auto read = VK_ACCESS_2_TRANSFER_READ_BIT, write = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    // Drain every reader of the shared geometry, including the last
    // frame's ray queries. Never use a hardware-only stage on software.
    constexpr auto compute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    constexpr auto access = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    auto stages = skin ? copy | compute : copy;
    barrier(all,VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,stages,read | write | (skin ? access : 0));
    if (skin && !runs.empty()) {
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,skin);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,skinLayout,0,1,&frame.set,0,nullptr);
        const auto stride = planar ? vectorBytes : uint32_t(sizeof(Vertex));
        const auto base = uint32_t(rest) - stride*layout->firstVertex();
        const auto normal = planar ? vectorBytes*uint32_t(layout->rest().size()) : vectorBytes;
        const auto previous = planar ? 2*normal : packed ? previousSlot : uint32_t(bytes);
        for (const auto& run : runs) {
            const SkinRange push{base,base+previous,run.first,run.count,uint32_t(run.historyOnly),
                                 stride,normal,uint32_t(planar && !historyInitialized),firstTangent};
            vkCmdPushConstants(cmd,skinLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(push),&push);
            vkCmdDispatch(cmd,std::min(run.count,1024u),(run.count+1023u)/1024u,1);
        }
        if (!updates.empty()) barrier(compute,access,copy,read | write);
    }
    if (!regions.empty())
        vkCmdCopyBuffer(cmd,frame.upload.handle,cpu.geometry.handle,uint32_t(regions.size()),regions.data());
    if (!remember.empty()) {
        vkCmdCopyBuffer(cmd,vertices,vertices,uint32_t(remember.size()),remember.data());
        barrier(copy,read,copy,write);
    }
    if (!updates.empty())
        vkCmdCopyBuffer(cmd,frame.upload.handle,vertices,uint32_t(updates.size()),updates.data());
    if (!attributeUpdates.empty())
        vkCmdCopyBuffer(cmd,frame.upload.handle,attributes,uint32_t(attributeUpdates.size()),attributeUpdates.data());
    barrier(stages,write | (skin ? VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT : 0),all,VK_ACCESS_2_MEMORY_READ_BIT);
}

void DeformationStream::submitted(const PoseFrame& frame, const RenderScene& scene, SceneStats& stats) {
    if (!layout) return;
    if (frame.changed) {
        historyInitialized = true;
        const auto parts = layout->sections();
        deferred = false;
        for (size_t i = 0; i < sections.size(); ++i) {
            auto& state = sections[i];
            const auto stamp = scene.poseRevision(parts[i].primitive);
            if (state.write) state.uploaded = stamp;
            if (state.write || state.visible) state.retire = state.write;
            deferred |= state.uploaded != stamp;
        }
        revision = scene.deformationRevision();
        stats.skinnedVertices = skinned;
        stats.poseVertices = streamed+skinned;
        stats.poseUploadBytes = directBytes+jointBytes+taskBytes;
    }
    sceneId = scene.id();
    visibleRevision = scene.visibleDeformationRevision();
    visibilityRevision = scene.visibilityRevision();
    topologyRevision = scene.topologyRevision();
}

} // namespace cosmic::vk
