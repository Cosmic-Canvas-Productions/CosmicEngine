#include "GeometryUpload.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

namespace cosmic::vk {

void GeometryUpload::setup(std::function<void(VkCommandBuffer)> command) {
    initial.push_back(std::move(command));
}

void GeometryUpload::copy(uint64_t size,uint32_t alignment,uint32_t row,Source source,Record record,Limit select) {
    if (!size || !std::has_single_bit(alignment) || !row || size%row || !source || !record)
        throw std::invalid_argument("Invalid geometry transfer layout");
    copies.push_back({size,alignment,row,std::move(source),std::move(record),std::move(select)});
}

GeometryUpload::Source GeometryUpload::keep(Bytes bytes) {
    return [storage=std::vector<std::byte>(bytes.begin(),bytes.end())](const Geometry&) -> Bytes { return storage; };
}

void GeometryUpload::buffer(const Device::StaticUpload& stream,Source source) {
    const auto size=stream.bytes.size();
    const auto first=stream.tailOffset,tail=stream.tailBytes;
    const auto repeat=!tail ? 0u : stream.singleTail ? 1u : 2u;
    if (first>size || tail>size-first || (first|tail|size)%4)
        throw std::invalid_argument("Invalid static buffer copy range");
    constexpr auto usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    device.localBuffer(stream.buffer,size+repeat*tail+stream.reserve,stream.usage|usage);
    if (!source) source=keep(stream.bytes);
    copy(size,4,4,std::move(source),
         [target=stream.buffer.handle,size,first,tail,repeat](VkCommandBuffer cmd,VkBuffer staging,
                                                            uint64_t from,uint64_t start,uint64_t bytes) {
        VkBufferCopy parts[3]={{from,start,bytes}};
        uint32_t count=1;
        // A slice through the bind pose also seeds precisely the matching
        // region in each history tail, without another host transfer.
        const auto begin=std::max(start,first),end=std::min(start+bytes,first+tail);
        if (begin<end) for (uint32_t i=0;i<repeat;++i)
            parts[count++]={from+begin-start,size+i*tail+begin-first,end-begin};
        vkCmdCopyBuffer(cmd,staging,target,count,parts);
    });
}

void GeometryUpload::collect(bool wait) {
    for (auto& batch:active) if (batch) {
        const auto status=wait ? vkWaitForFences(device.handle,1,&batch->done,VK_TRUE,UINT64_MAX)
                               : vkGetFenceStatus(device.handle,batch->done);
        if (!wait && status==VK_NOT_READY) continue;
        device.faults.check(status,"Finish speculative library transfer");
        batch->submitted=false;
        batch.reset();
    }
}

void GeometryUpload::drain() {
    collect(true);
}

void GeometryUpload::complete(const Geometry& geometry) {
    while (!empty()) {
        const auto progress=step(geometry,32ull<<20,true);
        if (progress.stage==GeometryStage::Direct)
            throw std::length_error("A geometry transfer row exceeds staging capacity");
    }
    drain();
}

GeometryProgress GeometryUpload::step(const Geometry& geometry,uint64_t budget,bool wait) {
    if (empty()) return {GeometryStage::Ready,0};
    collect(wait);
    if (active[0] && active[1]) return {GeometryStage::Waiting,0};
    struct Part { uint64_t staging,start,bytes; };
    std::array<Part,32> parts;
    size_t count{};
    uint64_t bytes{},used{};
    for (const auto& entry:copies) {
        const auto start=count ? 0 : sent;
        const auto offset=(used+entry.alignment-1)&~uint64_t(entry.alignment-1);
        if (offset>=budget) break;
        const auto available=std::min(budget-offset,entry.size-start);
        const auto length=entry.select ? entry.select(start,available) : available-available%entry.row;
        if (!length) break;
        if (length>available || length%entry.row)
            throw std::logic_error("Invalid geometry copy plan");
        parts[count++]={offset,start,length};
        bytes+=length;
        used=offset+length;
        if (start+length!=entry.size || count==parts.size()) break;
    }
    if (!count && !copies.empty()) return {GeometryStage::Direct,0};
    auto pending=std::make_unique<Device::StaticTransfer>();
    const auto cmd=device.beginTransfer(*pending);
    for (const auto& command:initial) command(cmd);
    initial.clear();
    if (count) {
        device.buffer(pending->staging,used,VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        auto* mapped=static_cast<std::byte*>(pending->staging.mapped);
        for (const auto& part:std::span(parts).first(count)) {
            const auto& entry=copies.front();
            const auto input=entry.source(geometry);
            if (input.size()!=entry.size)
                throw std::invalid_argument("Incoming geometry changed during prefetch");
            std::memcpy(mapped+part.staging,input.data()+part.start,size_t(part.bytes));
            entry.record(cmd,pending->staging.handle,part.staging,part.start,part.bytes);
            sent+=part.bytes;
            if (sent==entry.size) {
                sent=0;
                copies.pop_front();
            }
        }
        check(vmaFlushAllocation(device.allocator,pending->staging.allocation,0,used),"Flush geometry staging");
        publishStatic(device,cmd);
    }
    device.submitTransfer(*pending,cmd,false);
    active[active[0] ? 1 : 0]=std::move(pending);
    return {GeometryStage::Library,bytes};
}

} // namespace cosmic::vk
