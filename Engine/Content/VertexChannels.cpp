#include "ChannelIO.h"
#include "Detail.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <tuple>

namespace cosmic::content {
namespace {
using detail::require;
using Header=std::array<uint32_t,9>;

using attributes::load;
} // namespace

uint32_t VertexChannel::width() const {
    return attributes::width(scalar,rows,columns,normalized);
}

std::span<const uint8_t> VertexChannel::raw(uint32_t vertex) const {
    const auto stride=width();
    if (vertex<firstVertex || vertex-firstVertex>=count || values.size()!=size_t(stride)*count)
        throw std::out_of_range("Vertex outside this channel");
    return values.subspan(size_t(vertex-firstVertex)*stride,stride);
}

double VertexChannel::component(uint32_t vertex,uint32_t index) const {
    return attributes::component(raw(vertex),scalar,normalized,index);
}

std::optional<VertexChannel> VertexChannels::next(size_t& offset) const {
    if (offset==storage.size()) return {};
    require(offset<storage.size() && storage.size()-offset>=sizeof(Header),"Truncated vertex channel header");
    const auto h=load<Header>(storage.data()+offset);
    const auto name=offset+sizeof(h);
    require(h[7]<=1 && h[8] && h[8]<=storage.size()-name,"Invalid vertex channel header");
    VertexChannel channel{h[0],h[1],h[2],h[3],ChannelScalar(h[4]),h[5],h[6],h[7]!=0,
                          {reinterpret_cast<const char*>(storage.data()+name),h[8]},{}};
    const auto size=detail::channelStorage(channel);
    require(size<=storage.size()-offset,"Truncated vertex channel data");
    offset+=size_t(size);
    channel.values=std::span(storage).subspan(name+h[8],offset-name-h[8]);
    return channel;
}

std::optional<VertexChannel> VertexChannels::find(uint32_t section,std::string_view semantic,uint32_t target) const {
    size_t cursor{};
    while (const auto view=next(cursor))
        if (view->section==section && view->target==target && view->semantic==semantic) return view;
    return {};
}

namespace detail {
uint64_t channelStorage(const VertexChannel& channel) {
    require(!channel.semantic.empty() && channel.semantic.size()<=UINT32_MAX &&
            !channel.semantic.contains('\0') && channel.count &&
            channel.count<=UINT32_MAX-channel.firstVertex,"Invalid vertex channel domain");
    return sizeof(Header)+channel.semantic.size()+uint64_t(channel.count)*channel.width();
}

size_t writeChannel(VertexChannels& target,const VertexChannel& channel) {
    const auto offset=target.storage.size();
    const auto bytes=channelStorage(channel);
    require(offset<=maxCooked && bytes<=maxCooked-offset,"Vertex channels exceed resource capacity");
    target.storage.resize(offset+size_t(bytes));
    const Header h{channel.section,channel.firstVertex,channel.count,channel.target,uint32_t(channel.scalar),
                   channel.rows,channel.columns,uint32_t(channel.normalized),uint32_t(channel.semantic.size())};
    auto* out=target.storage.data()+offset;
    std::memcpy(out,&h,sizeof(h));
    std::memcpy(out+sizeof(h),channel.semantic.data(),channel.semantic.size());
    return offset+sizeof(h)+channel.semantic.size();
}

void validateChannels(const Geometry& mesh,std::stop_token stop) {
    // Writers order channels by section, semantic and target. This checks
    // uniqueness, base/delta pairing and coverage without another copy.
    size_t cursor{};
    std::optional<VertexChannel> previous;
    while (const auto view=mesh.channels.next(cursor)) {
        checkStop(stop);
        const auto& c=*view;
        require(c.section<mesh.sections.size() && uint64_t(c.firstVertex)+c.count<=mesh.vertices.size(),
                "Vertex channel outside mesh");
        if (previous) {
            const auto& p=*previous;
            require(std::tie(p.section,p.semantic,p.target)<std::tie(c.section,c.semantic,c.target),
                    "Duplicated or unordered vertex channels");
            require(p.target==VertexChannel::base || (p.section==c.section && p.semantic==c.semantic),
                    "Vertex channel without a base");
        }
        if (!previous || previous->section!=c.section) {
            const auto range=mesh.sections[c.section];
            const auto indices=std::span(mesh.indices).subspan(range.firstIndex,range.indexCount);
            for (size_t i=0;i<indices.size();++i) {
                if (!(i&65535)) checkStop(stop);
                require(indices[i]>=c.firstVertex && indices[i]-c.firstVertex<c.count,
                        "Vertex channel misses a primitive index");
            }
        } else require(c.count==previous->count && c.firstVertex==previous->firstVertex,
                       "Inconsistent vertex channel range");
        if (c.scalar==ChannelScalar::Float32)
            for (size_t i=0;i<c.values.size();i+=4) {
                if (!(i&65535)) checkStop(stop);
                require(std::isfinite(load<float>(c.values.data()+i)),"Non-finite vertex channel value");
            }
        previous=c;
    }
    require(!previous || previous->target==VertexChannel::base,"Missing vertex channel base");
}
} // namespace detail
} // namespace cosmic::content
