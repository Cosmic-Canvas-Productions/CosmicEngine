#pragma once
#include "VertexChannels.hpp"
#include <stop_token>

namespace cosmic::content {
struct Geometry;

namespace detail {
uint64_t channelStorage(const VertexChannel& channel);
size_t writeChannel(VertexChannels& target,const VertexChannel& channel);
void validateChannels(const Geometry& mesh,std::stop_token stop);
}
} // namespace cosmic::content
