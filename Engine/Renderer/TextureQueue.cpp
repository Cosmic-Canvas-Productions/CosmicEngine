#include "TextureQueue.hpp"
#include <Assets/TextureMips.hpp>
#include <Assets/BlockLayout.hpp>
#include <Renderer/Visibility.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>
#include <limits>
#include <stdexcept>

namespace cosmic::streaming {
namespace {
constexpr auto none = UINT32_MAX;
// Positive integers below this threshold are full slot addresses. The
// extra bit remains exact in the per-material 32-bit floating-point word.
constexpr uint32_t halfAddress = 1u << 23;
using Detail = TextureDetail;

bool compatible(uint32_t side, uint32_t tail) {
    return mips::contains(side,tail);
}

// Size of the visible footprint in output pixels. Clip the projected
// bounds to the viewport. A near-plane crossing errs towards residency.
float coverage(const glm::mat4& m, Bounds box, uint32_t width, uint32_t height) {
    glm::vec2 lo(1), hi(-1);
    for (unsigned i = 0; i < 8; ++i) {
        const glm::vec4 p = m*glm::vec4(i&1 ? box.upper.x : box.lower.x,
                                        i&2 ? box.upper.y : box.lower.y,
                                        i&4 ? box.upper.z : box.lower.z,1);
        if (p.w < 1e-5f) return float(width)*height;
        auto q = glm::clamp(glm::vec2(p)/p.w,-1.f,1.f);
        lo = glm::min(lo,q);
        hi = glm::max(hi,q);
    }
    const auto dims = .5f*glm::vec2(width,height)*(hi-lo);
    return std::max(0.f,dims.x*dims.y);
}
} // namespace

TextureQueue::TextureQueue(const TextureSource& source, uint32_t layers, uint32_t baseSide, uint32_t mapSide,
                           std::span<const uint32_t> working,uint32_t arrayLimit)
    : input(source) {
    if (!layers || layers >= (1u<<24) || !input.read || !compatible(input.colorSide,baseSide) ||
        !compatible(input.surfaceSide,mapSide) || input.bytesPerFrame < 4*std::max(input.colorSide,input.surfaceSide))
        throw std::invalid_argument("Invalid streaming texture sizes, source or upload row budget");
    if (input.pinned.size() > layers || (!compressed() && input.encoding != TextureEncoding::RGBA8))
        throw std::invalid_argument("Invalid pinned layer count or material texture encoding");
    if (!working.empty() && working.size()!=layers)
        throw std::invalid_argument("Invalid working layer map");
    // Omit already-resident native mip chains from the detail auction.
    // Keep logical IDs for hints, priority queries, coverage and feedback.
    state.resize(layers);
    rank.reserve(layers);
    for (uint32_t i=0;i<layers;++i) {
        if (working.empty() || working[i]!=none) rank.push_back(i);
        else {
            state[i].pinned=true;
            state[i].held=Detail::Full;
        }
    }
    if (!working.empty()) {
        std::vector<bool> seen(layers);
        std::erase_if(input.pinned,[&](uint32_t index) {
            if (index>=layers || seen[index]) throw std::invalid_argument("Invalid or duplicate pinned texture");
            seen[index]=true;
            return working[index]==none;
        });
    }
    const auto raw=std::max(1u,uint32_t(rank.size()));
    if (raw>arrayLimit) throw std::invalid_argument("Too many working texture layers");
    uint64_t pair{};
    info.encoding = input.encoding;
    if (compressed()) {
        const auto row = 16*bc7::blocks(std::max(input.colorSide,input.surfaceSide));
        if (input.bytesPerFrame < row || (!input.pinned.empty() && !input.readCoverage))
            throw std::invalid_argument("BC7 needs a full block row per transfer and exact pinned coverage");
        info.coverageBytes = uint64_t(input.colorSide)*input.colorSide*input.pinned.size();
        if (input.budgetBytes < info.coverageBytes)
            throw std::invalid_argument("Pinned opacity data exceeds texture detail budget");
        pair = bc7::chainBytes(input.colorSide)+bc7::chainBytes(input.surfaceSide);
    } else {
        pair = mips::chainBytes(input.colorSide)+mips::chainBytes(input.surfaceSide);
    }
    info.streaming = true;
    info.layers = layers;
    info.pinned = uint32_t(input.pinned.size());
    const uint64_t available = input.budgetBytes-info.coverageBytes;
    if (input.halfBudgetBytes) {
        if (layers > halfAddress || input.colorSide/baseSide < 4 || input.surfaceSide/mapSide < 4 ||
            input.halfBudgetBytes > available)
            throw std::invalid_argument("Intermediate texture detail needs a spare mip and a valid share of the budget");
        const auto halfPair = compressed() ? bc7::chainBytes(input.colorSide/2)+bc7::chainBytes(input.surfaceSide/2)
                                           : mips::chainBytes(input.colorSide/2)+mips::chainBytes(input.surfaceSide/2);
        // Keep the entire set at full detail when it fits. Half slots
        // never contain a pin or an extra copy of a published full pair.
        if (available/pair < raw) {
            const auto eligible = raw-info.pinned;
            info.halfSlots = uint32_t(std::min<uint64_t>(eligible,input.halfBudgetBytes/halfPair));
            if (!info.halfSlots || (info.halfSlots < eligible && info.halfSlots < 2))
                throw std::invalid_argument("Intermediate texture budget needs a visible slot and a replacement");
            info.halfBytes = info.halfSlots*halfPair;
        }
    }
    info.slots = uint32_t(std::min<uint64_t>(raw,(available-info.halfBytes)/pair));
    if (!info.slots || (info.slots < raw && info.slots < 2))
        throw std::invalid_argument("Texture detail budget needs one visible slot and a spare for replacements");
    info.capacity = info.slots-uint32_t(info.slots < raw);
    if (info.pinned > info.capacity)
        throw std::invalid_argument("Pinned texture set exceeds the streaming pool");
    if (info.halfSlots) {
        const auto halfPair = info.halfBytes/info.halfSlots;
        info.halfSlots = std::min(info.halfSlots,raw-info.capacity+1);
        info.halfCapacity = std::min(raw-info.capacity,info.halfSlots-uint32_t(info.halfSlots < raw-info.pinned));
        info.halfBytes = halfPair*info.halfSlots;
        halfOwners.resize(info.halfSlots,none);
    }
    info.resident = info.pinned;
    info.detailBytes = pair*info.slots+info.coverageBytes+info.halfBytes;
    info.fallbackBytes = (mips::chainBytes(baseSide)+mips::chainBytes(mapSide))*raw;
    info.revision = 1;
    gpu.resize(layers);
    owners.resize(info.slots,none);
    // Negative indices select the permanent low-resolution array.
    for (unsigned i = 0; i < layers; ++i) gpu[i] = -float(i+1u);
    for (unsigned slot = 0; slot < info.pinned; ++slot) {
        const auto layer = input.pinned[slot];
        if (layer >= layers || state[layer].pinned) throw std::invalid_argument("Invalid or duplicate pinned texture");
        state[layer].pinned = true;
        state[layer].held = state[layer].wanted = Detail::Full;
        state[layer].slot = slot;
        owners[slot] = layer;
        gpu[layer] = float(slot);
    }
    info.wanted = info.pinned;
    if (!rank.empty() && (info.capacity > info.pinned || info.halfCapacity)) {
        pixels.resize(size_t(imageBytes(input.colorSide)+imageBytes(input.surfaceSide)));
        thread = std::jthread([this](std::stop_token stop) { worker(stop); });
    }
}

void TextureQueue::readPinned(uint32_t slot, std::span<uint8_t> color, std::span<uint8_t> surface) const {
    if (slot >= info.pinned) throw std::out_of_range("Invalid pinned texture slot");
    if (color.size() != imageBytes(input.colorSide) || surface.size() != imageBytes(input.surfaceSide))
        throw std::invalid_argument("Invalid destination for pinned maps");
    input.read(owners[slot],color,surface);
}

uint64_t TextureQueue::imageBytes(uint32_t side) const {
    return compressed() ? bc7::chainBytes(side) : mips::rgbaBytes(side);
}

void TextureQueue::readCoverage(uint32_t slot, std::span<uint8_t> alpha) const {
    if (!compressed() || slot >= info.pinned || alpha.size() != uint64_t(input.colorSide)*input.colorSide)
        throw std::invalid_argument("Invalid pinned opacity request");
    input.readCoverage(owners[slot],alpha);
}

TextureDetail TextureQueue::detail(uint32_t layer) const {
    if (layer >= state.size()) throw std::out_of_range("Invalid texture layer");
    return state[layer].held;
}

bool TextureQueue::changedSince(uint32_t layer, uint64_t revision) const {
    if (layer >= state.size()) throw std::out_of_range("Invalid texture layer");
    return state[layer].changed > revision;
}

void TextureQueue::validate(std::span<const SceneMaterial> materials, std::span<const TextureHint> hints) const {
    for (const auto& m : materials) {
        const float x = m.parameters.x;
        if (!(x >= 0 && x < float(state.size()) && x == std::floor(x)))
            throw std::invalid_argument("Invalid logical texture layer");
        if ((m.animatedCutoff || m.alphaCutoff>0) && !state[uint32_t(x)].pinned)
            throw std::invalid_argument("Cutout coverage requires a pinned full-resolution texture");
    }
    for (const auto& h : hints)
        if (h.layer >= state.size() || !(h.priority > 0 && std::isfinite(h.priority)))
            throw std::invalid_argument("Invalid texture hint");
}

bool Feedback::applies(const RenderScene& world, const View& view) const {
    if (!scene || scene != world.id() || topology != world.topologyRevision() ||
        visibility != world.visibilityRevision() || view.cut ||
        viewport!=view.viewport || camera.projection!=view.camera().projection ||
        !samples || pixels <= 0 || !camera.valid()) return false;
    const auto a = glm::normalize(view.target-view.eye);
    const auto b = glm::normalize(camera.target-camera.eye);
    return glm::dot(a,b) > .94f && glm::distance(camera.eye,view.eye) < 2.f &&
           glm::dot(glm::normalize(camera.up),glm::normalize(view.up)) > .94f &&
           std::abs(view.verticalFovRadians-camera.verticalFovRadians) < .2f;
}

void Feedback::integrate(const CameraPose& pose, bool reset) {
    if (finest.size() != weights.size()) throw std::invalid_argument("Inconsistent texture footprint count");
    const bool start = reset || !camera.valid() || camera.projection!=pose.projection || estimate.size() != weights.size();
    if (start) {
        estimate.assign(weights.size(),glm::vec2(0));
        observations = 0;
    }
    // A stationary camera accumulates up to 16 independent tile samples
    // per tile. Increase responsiveness as the next pose approaches the
    // bounds beyond which an observation is no longer applicable.
    observations = std::min(observations+1,16u);
    float alpha = 1.f/observations;
    if (!start) {
        const auto heading = glm::normalize(pose.target-pose.eye);
        const auto prior = glm::normalize(camera.target-camera.eye);
        const float turn = std::max(glm::distance(heading,prior),
                                    glm::distance(glm::normalize(pose.up),glm::normalize(camera.up)));
        const float motion = std::max({.5f*glm::distance(pose.eye,camera.eye),turn/std::sqrt(.12f),
                                       std::abs(pose.verticalFovRadians-camera.verticalFovRadians)/.2f});
        alpha = std::clamp(4.f*motion,alpha,1.f);
    }
    for (size_t i = 0; i < estimate.size(); ++i)
        estimate[i] += alpha*(glm::vec2(weights[i],finest[i])-estimate[i]);
}

void TextureQueue::resetPriorities(bool interactive) {
    progressive = interactive && info.halfSlots;
    info.visibleWeight = info.residentWeight = info.halfWeight = 0;
    if (rank.empty()) return;
    for (auto& item : state) {
        item.score = item.fineScore = 0;
        item.prefetch = false;
    }
}

void TextureQueue::request(uint32_t layer, float score) {
    if (layer >= state.size() || !(std::isfinite(score) && score >= 0))
        throw std::invalid_argument("Invalid texture priority");
    auto& s = state[layer];
    s.score = std::max(s.score,std::min(score,1e30f));
    s.fineScore = std::max(s.fineScore,std::min(score,1e30f));
}

void TextureQueue::observe(RenderScene& scene, const View& view, uint32_t width, uint32_t height,
                           const Feedback* feedback) {
    // An all-native layout has no working mip candidates. Hints still
    // follow the public validation path even for permanently held IDs.
    if (!width || !height || (rank.empty() && view.textures.empty())) return;
    const auto camera = visibility::camera(view,float(width)/height);
    const auto volume = visibility::extract(camera);
    const bool measured = feedback && feedback->weights.size() == state.size() && feedback->applies(scene,view);
    if (measured) {
        ++info.feedbackViews;
        info.feedbackSamples += feedback->samples;
        const double scale = double(width)*height/feedback->pixels;
        for (uint32_t i = 0; i < state.size(); ++i) {
            const auto weight = feedback->weights[i]*scale;
            info.visibleWeight += weight;
            if (resident(i)) info.residentWeight += weight;
            else if (detail(i) == Detail::Half) info.halfWeight += weight;
            if (info.halfSlots && feedback->estimate.size() == state.size()) {
                const auto demand = feedback->estimate[i]*float(scale);
                state[i].score = std::max(state[i].score,demand.x);
                state[i].fineScore = std::max(state[i].fineScore,demand.y);
            } else if (weight > 0) request(i,float(weight));
        }
    }
    const auto viewportPixels = float(width)*height;
    for (const auto& draw : scene.draws()) {
        const auto layer = uint32_t(scene.materials()[draw.materialIndex].parameters.x);
        const auto& item = state[layer];
        if (draw.hidden || item.pinned || draw.pane) continue;
        // A projection cannot exceed the viewport, even at the near plane.
        // Another instance or view may already dominate both mip scores.
        const float factor = measured ? (draw.alphaBlend ? .015625f : .0001f) : 1.f;
        const float limit = .01f + (1.f + viewportPixels*factor);
        if (item.score >= limit && item.fineScore >= limit) continue;
        const auto bounds = scene.primitive(draw.primitiveIndex).bounds;
        const auto& world = scene.records()[draw.instanceSlot].world;
        // A secondary ray or shadow can see an offscreen surface. Leave
        // these in the candidate set at a low priority when space permits.
        float area = .01f;
        if (visibility::visible(volume,world,bounds)) {
            const float size = coverage(camera*world,bounds,width,height);
            // After a few frames, actual visible detail dominates box
            // size. Blended surfaces do not contribute visibility IDs.
            area += 1.f + size*factor;
        }
        request(layer,area);
    }
    for (const auto& hint : view.textures) {
        request(hint.layer,1e10f*(1.f+std::min(hint.priority,1e20f)));
        state[hint.layer].prefetch = true;
    }
}

size_t TextureQueue::imageSize(uint32_t side, Portion part) const {
    if (part == Portion::Base) return size_t(bc7::levelBytes(side));
    return size_t(imageBytes(part == Portion::Half ? side/2 : side));
}

size_t TextureQueue::transferSize() const {
    return imageSize(input.colorSide,portion)+imageSize(input.surfaceSide,portion);
}

void TextureQueue::fetch(uint32_t layer, Portion part) {
    auto data = std::span(pixels);
    const auto paint = imageSize(input.colorSide,part);
    const auto maps = imageSize(input.surfaceSide,part);
    if (part == Portion::Base) {
        input.readBase(layer,data.first(paint),data.subspan(paint,maps));
        return;
    }
    if (part == Portion::Half && input.readHalf) {
        input.readHalf(layer,data.first(paint),data.subspan(paint,maps));
        return;
    }
    const auto split = size_t(imageBytes(input.colorSide));
    auto color = data.first(split), surface = data.subspan(split);
    input.read(layer,color,surface);
    if (part != Portion::Half) return;
    // Legacy callbacks use a single full-size scratch pair. Reducing
    // top to bottom never writes ahead of an unread source texel.
    if (compressed()) {
        std::memmove(data.data(),color.last(paint).data(),paint);
        std::memmove(data.data()+paint,surface.last(maps).data(),maps);
    } else {
        mips::reduce(color,input.colorSide,data.first(paint),input.colorSide/2,true);
        mips::reduce(surface,input.surfaceSide,data.subspan(paint,maps),input.surfaceSide/2,false);
    }
}

void TextureQueue::worker(std::stop_token stop) {
    std::unique_lock lock(guard);
    while (event.wait(lock,stop,[&] { return job != none; })) {
        if (stop.stop_requested()) return;
        const auto layer = job;
        const auto part = portion;
        job = none;
        lock.unlock();
        std::exception_ptr error;
        try {
            fetch(layer,part);
        } catch (...) {
            error = std::current_exception();
        }
        lock.lock();
        failure = error;
        complete = true;
        event.notify_all();
    }
}

void TextureQueue::waitForRead() {
    if (transfer == none || ready) return;
    {
        std::unique_lock lock(guard);
        event.wait(lock,[&] { return complete; });
    }
    // Discard a stale request or replace a failed one if necessary.
    select();
}

TextureQueue::Portion TextureQueue::nextPortion(uint32_t layer) const {
    const auto& item = state[layer];
    if (item.wanted == Detail::Half) return Portion::Half;
    if (compressed() && input.readBase) {
        if (item.held == Detail::Half) return Portion::Base;
        // A spare intermediate slot can give an empty layer an early
        // improvement. The upgrade reuses every byte, including mip 1.
        if (progressive && !item.prefetch && input.readHalf && info.halfResident < info.halfCapacity &&
            pixels.size() > input.bytesPerFrame) return Portion::Half;
    }
    return Portion::Full;
}

uint32_t TextureQueue::nextLayer() const {
    const bool space = info.halfResident < info.halfCapacity || victim(Detail::Half) != none;
    uint32_t best = none;
    float gain = -1;
    for (auto layer : std::span(rank).first(info.wanted)) {
        const auto& item = state[layer];
        if (item.held >= item.wanted) continue;
        const auto part = nextPortion(layer);
        if (part == Portion::Half && !space) continue;
        const auto bytes = imageSize(input.colorSide,part)+imageSize(input.surfaceSide,part);
        const auto frames = 1+(bytes-1)/input.bytesPerFrame;
        // Rank visible improvement per expected upload frame. A pair
        // already at mip 1 benefits only from the finest footprint.
        const auto demand = item.held == Detail::Half ? item.fineScore+item.score/32.f : item.score;
        const auto value = demand/float(frames);
        if (value > gain) {
            best = layer;
            gain = value;
        }
    }
    if (best == none) throw std::logic_error("No eligible material for a pending mip request");
    return best;
}

void TextureQueue::read(uint32_t layer) {
    portion = nextPortion(layer);
    const auto& pool = portion == Portion::Half ? halfOwners : owners;
    const auto empty = std::ranges::find(pool,none);
    if (empty == pool.end()) throw std::logic_error("No spare slot for a streamed texture");
    destination = uint32_t(empty-pool.begin());
    transfer = layer;
    ++ticket;
    {
        std::lock_guard lock(guard);
        job = layer;
    }
    event.notify_one();
}

void TextureQueue::discard() {
    destination = transfer = none;
    cursor = 0;
    ready = false;
}

void TextureQueue::finishRead() {
    if (transfer == none || ready) return;
    std::lock_guard lock(guard);
    if (!complete) return;
    complete = false;
    if (!failure) {
        ready = true;
        return;
    }
    state[transfer].failed = true;
    ++info.failed;
    try {
        std::rethrow_exception(failure);
    } catch (const std::exception& e) {
        info.lastError = "Layer "+std::to_string(transfer)+": "+e.what();
    } catch (...) {
        info.lastError = "Unknown error reading layer "+std::to_string(transfer);
    }
    failure = nullptr;
    discard();
}

void TextureQueue::retryFailed() {
    for (auto& s : state) s.failed = false;
    info.failed = 0;
    info.lastError.clear();
}

void TextureQueue::select() {
    if (rank.empty()) return;
    finishRead();
    // Select the working set first, favoring a committed pair when
    // noisy tile samples make two materials trade places.
    auto weight = [&](uint32_t i) {
        const auto& s = state[i];
        if (s.pinned) return std::numeric_limits<float>::max();
        if (s.failed) return -1.f;
        const auto bonus = s.held != Detail::Coarse ? 1.25f : transfer == i ? 1.1f : 1.f;
        return s.score*bonus;
    };
    std::ranges::sort(rank,[&](uint32_t a, uint32_t b) {
        const auto x = weight(a), y = weight(b);
        return x == y ? a < b : x > y;
    });
    if (info.halfSlots) {
        // Within that set spend the expensive slots where mip 0 is
        // sampled. Keep a small allowance for unobserved secondary rays.
        auto finest = [&](uint32_t i) {
            const auto& s = state[i];
            if (s.pinned) return std::numeric_limits<float>::max();
            const auto bonus = s.held == Detail::Full ? 1.25f :
                               transfer == i && portion != Portion::Half ? 1.1f : 1.f;
            return (s.fineScore+s.score/32.f)*bonus;
        };
        auto end = rank.begin()+info.capacity+info.halfCapacity;
        while (end != rank.begin() && weight(*(end-1)) <= 0) --end;
        std::sort(rank.begin(),end,[&](uint32_t a, uint32_t b) {
            const auto x = finest(a), y = finest(b);
            return x == y ? a < b : x > y;
        });
    }
    for (auto& s : state) s.wanted = Detail::Coarse;
    info.wanted = info.halfWanted = info.missing = 0;
    uint32_t first = none;
    for (auto layer : rank) {
        if (info.wanted == info.capacity+info.halfCapacity || weight(layer) <= 0) break;
        auto& s = state[layer];
        s.wanted = info.wanted < info.capacity ? Detail::Full : Detail::Half;
        ++info.wanted;
        info.halfWanted += uint32_t(s.wanted == Detail::Half);
        if (s.held < s.wanted) {
            if (first == none) first = layer;
            ++info.missing;
        }
    }
    if (ready) {
        // A camera cut can move a half request into the full set, or
        // require a resident half layer to stay until its upgrade arrives.
        const bool half = portion == Portion::Half;
        if (state[transfer].wanted == Detail::Coarse || nextPortion(transfer) != portion ||
            (half && info.halfResident == info.halfCapacity && victim(Detail::Half) == none)) {
            ++info.cancelled;
            discard();
        }
    }
    if (transfer == none && first != none) read(progressive ? nextLayer() : first);
    updateStats();
}

void TextureQueue::updateStats() {
    info.loading = transfer != none;
    info.bytesInFlight = info.loading ? transferSize()-cursor : 0;
}

uint32_t TextureQueue::victim(TextureDetail pool) const {
    for (auto it = rank.rbegin(); it != rank.rend(); ++it) {
        const auto& item = state[*it];
        if (item.held == pool && item.wanted < pool) return *it;
    }
    return none;
}

TextureQueue::Relocation TextureQueue::plan() const {
    Relocation moves;
    const auto& incoming = state[transfer];
    const bool half = portion == Portion::Half;
    if (portion == Portion::Base) moves.restoreFrom = incoming.slot;
    if (!half && info.resident == info.capacity) {
        moves.dropFull = victim(Detail::Full);
        if (moves.dropFull == none) throw std::logic_error("No full texture available for replacement");
        const auto& old = state[moves.dropFull];
        if (old.wanted == Detail::Half) {
            // The mapping cannot change until the very end. Copy into a
            // spare even when the incoming half slot is about to retire.
            const auto free = std::ranges::find(halfOwners,none);
            if (free == halfOwners.end()) throw std::logic_error("No spare for a texture downgrade");
            moves.saveFrom = old.slot;
            moves.saveTo = uint32_t(free-halfOwners.begin());
        }
    }
    if ((half || moves.saveTo != none) && incoming.held != Detail::Half && info.halfResident == info.halfCapacity) {
        moves.dropHalf = victim(Detail::Half);
        if (moves.dropHalf == none) throw std::logic_error("No intermediate texture available for replacement");
    }
    return moves;
}

TextureQueue::Chunk TextureQueue::stage() const {
    if (!ready) return {};
    const auto split = imageSize(input.colorSide,portion);
    const bool color = cursor < split;
    const auto start = color ? cursor : cursor-split;
    const bool half = portion == Portion::Half;
    const auto side = (color ? input.colorSide : input.surfaceSide) >> unsigned(half);
    const auto left = (color ? split : transferSize())-cursor;
    Chunk chunk{transfer,destination,0,0,color,{},0,half,ticket,{}};
    size_t bytes{};
    if (compressed()) {
        // A base-only read must stop at mip zero even when the upload
        // limit could fit the entire remaining chain.
        bytes = size_t(bc7::plan(side,start,std::min<size_t>(left,input.bytesPerFrame)).bytes);
        chunk.offset = start;
    } else {
        const auto stride = 4*side;
        chunk.row = uint32_t(start/stride);
        chunk.rows = std::min(side-chunk.row,input.bytesPerFrame/stride);
        bytes = size_t(stride)*chunk.rows;
    }
    // Both maps are contiguous in scratch. Use the remaining staging
    // budget for complete surface rows when the color upload ends.
    if (color && bytes == left && info.halfSlots && bytes < input.bytesPerFrame) {
        const auto limit = std::min<size_t>(input.bytesPerFrame-bytes,transferSize()-split);
        const auto mapSide = input.surfaceSide >> unsigned(half);
        if (compressed()) {
            if (limit >= 16*bc7::blocks(mapSide)) chunk.mapBytes = size_t(bc7::plan(mapSide,0,limit).bytes);
        } else {
            const auto stride = 4*mapSide;
            chunk.mapBytes = limit/stride*stride;
        }
        bytes += chunk.mapBytes;
    }
    chunk.bytes = std::span(pixels).subspan(cursor,bytes);
    if (cursor+bytes == transferSize()) chunk.moves = plan();
    return chunk;
}

void TextureQueue::promote(const Relocation& moves) {
    // All copies and both final rows are now ordered on the graphics
    // queue. Every changed logical layer shares one publication revision.
    ++info.revision;
    auto publish = [&](uint32_t layer, Detail level, uint32_t slot) {
        auto& old = state[layer];
        if (old.held == Detail::Full) {
            owners[old.slot] = none;
            --info.resident;
        } else if (old.held == Detail::Half) {
            halfOwners[old.slot] = none;
            --info.halfResident;
        }
        old.slot = slot;
        old.held = level;
        old.changed = info.revision;
        if (level == Detail::Full) {
            owners[slot] = layer;
            ++info.resident;
            gpu[layer] = float(slot);
        } else if (level == Detail::Half) {
            halfOwners[slot] = layer;
            ++info.halfResident;
            gpu[layer] = float(halfAddress+slot);
        } else {
            gpu[layer] = -float(layer+1u);
            ++info.evictions;
        }
    };
    if (moves.dropHalf != none) publish(moves.dropHalf,Detail::Coarse,none);
    if (state[transfer].held == Detail::Half) ++info.upgrades;
    publish(transfer,portion == Portion::Half ? Detail::Half : Detail::Full,destination);
    if (moves.saveTo != none) {
        publish(moves.dropFull,Detail::Half,moves.saveTo);
        ++info.downgrades;
    } else if (moves.dropFull != none) {
        publish(moves.dropFull,Detail::Coarse,none);
    }
    if (info.halfSlots) info.bytesCopied += (info.halfBytes/info.halfSlots)*
        (unsigned(moves.saveTo != none)+unsigned(moves.restoreFrom != none));
    ++info.promotions;
    if (state[transfer].held == state[transfer].wanted) --info.missing;
    else ++info.previews;
    discard();
}

bool TextureQueue::submitted(const Chunk& chunk) {
    if (!chunk) return false;
    const auto expected = stage();
    if (chunk.ticket != expected.ticket || chunk.moves != expected.moves || chunk.half != expected.half ||
        chunk.mapBytes != expected.mapBytes ||
        chunk.layer != expected.layer || chunk.slot != expected.slot || chunk.color != expected.color ||
        chunk.row != expected.row || chunk.rows != expected.rows || chunk.offset != expected.offset ||
        chunk.bytes.data() != expected.bytes.data() || chunk.bytes.size() != expected.bytes.size())
        throw std::logic_error("Out-of-order texture chunk");
    cursor += chunk.bytes.size();
    info.bytesUploaded += chunk.bytes.size();
    const bool done = cursor == transferSize();
    if (done) promote(chunk.moves);
    updateStats();
    return done;
}

std::span<const uint8_t> TextureHistory::prepare(const TextureQueue* stream, uint64_t previous, bool history) {
    pending.clear();
    if (!history || !stream || (committed.empty() && previous == stream->stats().revision)) return {};
    pending.resize(stream->stats().layers);
    bool active = false;
    for (uint32_t i = 0; i < pending.size(); ++i) {
        const auto age = committed.empty() ? stable : committed[i];
        pending[i] = stream->changedSince(i,previous) ? 0 : uint8_t(std::min<int>(age+1,stable));
        active |= pending[i] < stable;
    }
    if (!active) pending.clear();
    return pending;
}

} // namespace cosmic::streaming
