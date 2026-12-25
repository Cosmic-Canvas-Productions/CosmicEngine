#include <Assets/TextureMips.hpp>
#include <Assets/BlockLayout.hpp>
#ifdef COSMIC_TEST_BC7
#include <BlockEncoder.hpp>
#endif
#include <Renderer/StandardModel.hpp>
#include <Renderer/TextureQueue.hpp>
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace cosmic;
using namespace cosmic::standard;
using streaming::TextureQueue;
namespace fs = std::filesystem;
constexpr uint32_t colorSide = 64, mapSide = 32, count = 4;
constexpr size_t colorBytes = colorSide*colorSide*4, surfaceBytes = mapSide*mapSide*4;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class T = std::invalid_argument> void reject(auto test) {
    try { test(); }
    catch (const T&) { return; }
    throw std::runtime_error("Invalid streaming texture request accepted");
}

void fill(uint32_t layer, std::span<uint8_t> color, std::span<uint8_t> maps) {
    require(layer < count && color.size() == colorBytes && maps.size() == surfaceBytes,"Bad material read request");
    for (size_t i = 0; i < color.size(); i += 4) {
        const auto x = (i/4)%colorSide, y = (i/4)/colorSide;
        const auto v = ((x>>1)^(y>>1)) & 1;
        color[i] = uint8_t(36+layer*40+v*90);
        color[i+1] = uint8_t(200-layer*30-v*55);
        color[i+2] = uint8_t(40+v*180);
        color[i+3] = layer || (x%13)>3 ? 255 : 0;
    }
    for (size_t i = 0; i < maps.size(); i += 4) {
        maps[i] = uint8_t(110+36*((i/4)&1));
        // Keep a second frequency at mip 1's Nyquist limit so that
        // normal views can distinguish the preview from the coarse tail.
        maps[i+1] = uint8_t(107+42*(((i/4)/mapSide >> 1)&1));
        maps[i+2] = uint8_t(80+layer*31);
        maps[i+3] = 0;
    }
}

void fillDecal(uint32_t layer, std::span<uint8_t> color, std::span<uint8_t> maps) {
    fill(layer,color,maps);
    // Unlike cutouts, the standard decal stores transmittance in alpha.
    if (layer == 1) {
        for (size_t i = 3; i < color.size(); i += 4) color[i] = 24;
    }
}

TextureSource source() {
    TextureSource result;
    result.colorSide = colorSide;
    result.surfaceSide = mapSide;
    result.budgetBytes = 3*(mips::chainBytes(colorSide)+mips::chainBytes(mapSide));
    result.bytesPerFrame = 4096;
    result.read = fill;
    result.pinned = {0};
    return result;
}

// There are up to 17 levels including sub-block tails. Exercise odd
// extents even though our offline sample producer uses powers of two.
void blockTransfers() {
    for (uint32_t side : {1u,2u,3u,4u,5u,6u,11u,32u,65u,2048u,65536u}) {
        for (auto limit : {uint64_t(16)*bc7::blocks(side),uint64_t(4096)+16*bc7::blocks(side)+7,
                           uint64_t(1)<<35}) {
            uint32_t level = 0, row = 0;
            uint64_t offset = 0;
            const auto bytes = bc7::chainBytes(side);
            while (offset < bytes) {
                const auto plan = bc7::plan(side,offset,limit);
                require(plan.bytes && plan.bytes <= limit && plan.count && plan.count <= plan.regions.size(),
                        "BC7 transfer exceeded budget");
                uint64_t expected = 0;
                for (uint32_t i = 0; i < plan.count; ++i) {
                    const auto& r = plan.regions[i];
                    const auto extent = side>>level;
                    require(extent && r.level == level && r.y == row && r.y%4 == 0 && r.width == extent &&
                            r.height && r.height <= extent-row && (r.height%4 == 0 || r.height+row == extent) &&
                            r.offset == expected && r.offset%16 == 0,"Invalid compressed copy region");
                    expected += uint64_t((r.width+3)/4)*((r.height+3)/4)*16;
                    row += r.height;
                    if (row == extent) { row = 0; ++level; }
                }
                require(expected == plan.bytes,"Compressed row accounting failed");
                offset += plan.bytes;
            }
            require(offset == bytes && !(side>>level) && !row,"Missing final BC7 block");
        }
    }
    reject([] { bc7::plan(67,1,1u<<20); });
    reject([] { bc7::plan(8,0,31); });
    reject([] { bc7::plan(1,16,16); });
    reject([] { bc7::chainBytes(65537); });
    auto config = source();
    config.encoding = TextureEncoding::BC7;
    const auto pair = bc7::chainBytes(colorSide)+bc7::chainBytes(mapSide);
    config.budgetBytes = 3*pair+colorSide*colorSide;
    config.bytesPerFrame = 339;
    reject([&] { TextureQueue queue(config,count,8,4); }); // Missing exact opacity
    config.readCoverage = [](uint32_t layer, std::span<uint8_t> alpha) {
        require(layer == 0 && alpha.size() == colorSide*colorSide,"Bad compressed cutout request");
        std::ranges::fill(alpha,171);
    };
    config.read = [](uint32_t layer, std::span<uint8_t> paint, std::span<uint8_t> maps) {
        require(paint.size() == bc7::chainBytes(colorSide) && maps.size() == bc7::chainBytes(mapSide),
                "Incorrect size of compressed source span");
        std::ranges::fill(paint,uint8_t(layer+1));
        std::ranges::fill(maps,uint8_t(layer+13));
    };
    auto bad = config;
    bad.budgetBytes = colorSide*colorSide-1;
    reject([&] { TextureQueue queue(bad,count,8,4); });
    TextureQueue queue(config,count,8,4);
    require(queue.stats().coverageBytes == colorSide*colorSide && queue.stats().detailBytes == config.budgetBytes &&
            queue.stats().slots == 3 && queue.stats().capacity == 2,"BC7 pool ignored opacity or mip padding");
    std::array<uint8_t,colorSide*colorSide> alpha{};
    queue.readCoverage(0,alpha);
    require(alpha.front() == 171 && alpha.back() == 171,"Lost exact cutout plane");
    for (auto layer : {1u,3u,2u}) {
        queue.resetPriorities();
        queue.request(layer,1);
        queue.select();
        queue.waitForRead();
        uint64_t cursor = 0;
        for (auto part = queue.stage(); part; part = queue.stage()) {
            require(!queue.resident(layer) && part.bytes.size() <= config.bytesPerFrame &&
                    part.color == (cursor < bc7::chainBytes(colorSide)) &&
                    part.offset == (part.color ? cursor : cursor-bc7::chainBytes(colorSide)) &&
                    part.bytes.front() == layer+(part.color ? 1u : 13u),"BC7 pair published incomplete data");
            auto wrong = part;
            ++wrong.offset;
            reject<std::logic_error>([&] { queue.submitted(wrong); });
            cursor += part.bytes.size();
            require(queue.submitted(part) == (cursor == pair),"Wrong compressed publication point");
        }
        require(cursor == pair && queue.resident(0) && queue.resident(layer),"Incomplete compressed layer");
    }
    require(queue.stats().evictions == 2 && queue.stats().bytesUploaded == 3*pair,
            "Incorrect compressed transfer counters");
    std::cout << "BC7 block rows and complete mip chains validated through 65536 square\n";
}

TextureSource tierSource(bool bc) {
    auto result = source();
    result.encoding = bc ? TextureEncoding::BC7 : TextureEncoding::RGBA8;
    const auto bytes = bc ? bc7::chainBytes : mips::chainBytes;
    result.halfBudgetBytes = 2*(bytes(colorSide/2)+bytes(mapSide/2));
    result.budgetBytes = 3*(bytes(colorSide)+bytes(mapSide))+result.halfBudgetBytes;
    if (bc) {
        result.budgetBytes += colorSide*colorSide;
        result.readCoverage = [](uint32_t i, auto alpha) {
            require(i == 0 && alpha.size() == colorSide*colorSide,"Bad pin read");
            std::array<uint8_t,colorBytes> paint{};
            std::array<uint8_t,surfaceBytes> maps{};
            fill(i,paint,maps);
            for (size_t j = 0; j < alpha.size(); ++j) alpha[j] = paint[j*4+3];
        };
    }
    return result;
}

void tierQueueTest() {
    using T = TextureDetail;
    auto config = tierSource(false);
    reject([&] { TextureQueue queue(config,count,32,8); });
    auto bad = config;
    bad.halfBudgetBytes = 1;
    reject([&] { TextureQueue queue(bad,count,8,4); });
    bad.halfBudgetBytes = bad.budgetBytes+1;
    reject([&] { TextureQueue queue(bad,count,8,4); });
    bad = config;
    bad.budgetBytes = count*(mips::chainBytes(colorSide)+mips::chainBytes(mapSide));
    TextureQueue unlimited(bad,count,8,4);
    require(!unlimited.stats().halfSlots && unlimited.stats().capacity == count,"Unneeded mip array consumed budget");

    for (unsigned mode : {0u,1u,2u}) {
        const bool bc = mode != 0, indexed = mode == 2;
        config = tierSource(bc);
        config.bytesPerFrame = 339;
        const auto half = config.halfBudgetBytes/2;
        const auto base = bc ? bc7::levelBytes(colorSide)+bc7::levelBytes(mapSide) : colorBytes+surfaceBytes;
        const auto full = bc ? base+half : base;
        std::atomic_uint fullReads{}, halfReads{}, baseReads{};
        std::atomic_bool fail{};
        config.read = [&](uint32_t i, auto paint, auto maps) {
            ++fullReads;
            if (!bc) return fill(i,paint,maps);
            require(paint.size() == bc7::chainBytes(colorSide) && maps.size() == bc7::chainBytes(mapSide),
                    "Expected complete block chains");
            std::ranges::fill(paint,uint8_t(i));
            std::ranges::fill(maps,uint8_t(i+4));
            std::ranges::fill(paint.subspan(size_t(bc7::levelBytes(colorSide))),uint8_t(i+8));
            std::ranges::fill(maps.subspan(size_t(bc7::levelBytes(mapSide))),uint8_t(i+12));
        };
        if (indexed) {
            config.readHalf = [&](uint32_t i, auto paint, auto maps) {
                ++halfReads;
                require(paint.size() == bc7::chainBytes(colorSide/2) && maps.size() == bc7::chainBytes(mapSide/2),
                        "Bad partial mip range");
                std::ranges::fill(paint,uint8_t(i+8));
                std::ranges::fill(maps,uint8_t(i+12));
            };
            config.readBase = [&](uint32_t i, auto paint, auto maps) {
                ++baseReads;
                if (fail.exchange(false)) throw std::runtime_error("Missing top level");
                require(paint.size() == bc7::levelBytes(colorSide) && maps.size() == bc7::levelBytes(mapSide),
                        "Bad base level range");
                std::ranges::fill(paint,uint8_t(i));
                std::ranges::fill(maps,uint8_t(i+4));
            };
        }
        TextureQueue queue(config,count,8,4);
        const auto& stats = queue.stats();
        require(stats.halfCapacity == 1 && stats.capacity == 2 && stats.halfSlots == 2 &&
                stats.detailBytes == config.budgetBytes && stats.halfBytes == 2*half,"Wrong tier partition");
        auto choose = [&](uint32_t high, uint32_t mid) {
            queue.resetPriorities();
            queue.request(high,8);
            queue.request(mid,2);
            queue.select();
        };
        auto finish = [&](uint32_t layer, T level, uint64_t bytes, bool keep) {
            queue.waitForRead();
            const auto prior = queue.detail(layer);
            const auto revision = stats.revision;
            uint64_t seen = 0;
            require(stats.bytesInFlight == bytes,"Wrong portion size");
            for (auto chunk = queue.stage(); chunk; chunk = queue.stage()) {
                require(chunk.layer == layer && chunk.half == (level == T::Half) && queue.detail(layer) == prior &&
                        stats.revision == revision && chunk.bytes.size() <= config.bytesPerFrame,"Tier visible too early");
                if (bc && level == T::Half) {
                    const auto first = chunk.bytes.first(chunk.bytes.size()-chunk.mapBytes);
                    require(std::ranges::all_of(first,[&](auto v) { return v == layer+(chunk.color ? 8u : 12u); }) &&
                            std::ranges::all_of(chunk.bytes.last(chunk.mapBytes),[&](auto v) { return v == layer+12; }),
                            "Mip read used a base-level offset");
                }
                auto corrupt = chunk;
                ++corrupt.moves.saveTo;
                reject<std::logic_error>([&] { queue.submitted(corrupt); });
                seen += chunk.bytes.size();
                if (seen == bytes) {
                    require((chunk.moves.restoreFrom != UINT32_MAX) == (indexed && prior == T::Half) &&
                            (chunk.moves.saveTo != UINT32_MAX) == keep,"Incorrect GPU relocation plan");
                } else require(chunk.moves == TextureQueue::Relocation{},"Moving mips before final upload");
                require(queue.submitted(chunk) == (seen == bytes),"Partial tier publication");
            }
            require(seen == bytes && queue.detail(layer) == level && stats.revision == revision+1 &&
                    !stats.loading && !stats.bytesInFlight,"Missing tier completion");
        };
        choose(1,2);
        finish(1,T::Full,full,false);
        choose(1,2);
        finish(2,T::Half,bc ? half : base/4,false);
        require(!queue.resident(2) && queue.mapping()[2] >= float(1u<<23),"Half layer advertised as full");
        const auto prior = stats.revision;
        if (indexed) {
            fail = true;
            choose(2,1);
            queue.waitForRead();
            require(stats.failed == 1 && stats.lastError.find("Missing top") != std::string::npos &&
                    queue.detail(2) == T::Half && queue.detail(1) == T::Full && stats.revision == prior,
                    "Unsuccessful upgrade disturbed a resident tier");
            queue.retryFailed();
        }
        choose(2,1);
        finish(2,T::Full,indexed ? base : full,true);
        require(queue.detail(1) == T::Half && stats.bytesCopied == half*(indexed ? 2 : 1) &&
                stats.upgrades == 1 && stats.downgrades == 1 && !stats.evictions &&
                queue.changedSince(1,prior) && queue.changedSince(2,prior) && !queue.changedSince(0,prior),
                "Atomic exchange damaged a resident layer");
        if (indexed) require(fullReads == 1 && halfReads == 1 && baseReads == 2,"Did not use split callbacks");
        const auto swapped = stats.revision;
        choose(3,2);
        finish(3,T::Full,full,true);
        require(queue.detail(2) == T::Half && queue.detail(1) == T::Coarse && stats.evictions == 1 &&
                queue.changedSince(1,swapped) && queue.changedSince(2,swapped) && queue.changedSince(3,swapped),
                "Three-layer exchange missed an affected material");
        choose(3,1);
        queue.waitForRead();
        const auto old = queue.stage();
        require(old.half && !queue.submitted(old),"Bad cancelled half read");
        choose(1,3);
        require(stats.cancelled == 1,"Half-to-full request didn't restart");
        reject<std::logic_error>([&] { queue.submitted(old); });
        finish(1,T::Full,full,true);
    }
    std::cout << "Coarse, mip 1 and full pairs, sparse reads, retries and reciprocal GPU copies passed\n";
}

void previewTest() {
    auto desc = tierSource(true);
    desc.bytesPerFrame = 2048;
    desc.read = [](uint32_t,auto,auto) { throw std::runtime_error("Unexpected complete chain request"); };
    unsigned calls = 0;
    desc.readHalf = desc.readBase = [&](uint32_t i,auto color, auto maps) {
        ++calls;
        std::ranges::fill(color,uint8_t(i));
        std::ranges::fill(maps,uint8_t(i+count));
    };
    TextureQueue queue(desc,count,8,4);
    const auto& stats = queue.stats();
    auto begin = [&] {
        queue.resetPriorities(true);
        queue.request(1,10);
        queue.select();
        queue.waitForRead();
    };
    begin();
    const auto half = queue.stage();
    const auto tail = bc7::chainBytes(colorSide/2)+bc7::chainBytes(mapSide/2);
    require(half && half.half && half.color && half.bytes.size() == tail && half.mapBytes == bc7::chainBytes(mapSide/2) &&
            half.bytes.front() == 1 && half.bytes.back() == 1+count,"Did not pack two maps in one staging allocation");
    auto bad = half;
    --bad.mapBytes;
    reject<std::logic_error>([&] { queue.submitted(bad); });
    require(queue.submitted(half) && stats.missing == 1 && stats.previews == 1 && stats.halfResident == 1 &&
            queue.detail(1) == TextureDetail::Half,"Early mip marked the full pair ready");
    begin();
    unsigned stages = 0;
    while (const auto part = queue.stage()) {
        require(part.bytes.size() <= desc.bytesPerFrame && !part.half &&
                queue.detail(1) == TextureDetail::Half,"Partial upgrade lost the preview");
        queue.submitted(part);
        ++stages;
    }
    require(stages == 3 && calls == 2 && queue.resident(1) && !stats.missing && !stats.halfResident &&
            stats.upgrades == 1 && stats.bytesCopied == tail &&
            stats.bytesUploaded == bc7::chainBytes(colorSide)+bc7::chainBytes(mapSide),
            "Reused preview reread or re-uploaded some mip data");
    std::cout << "Packed mip previews, bounded staging and top-only upgrades passed\n";
}

// Exercise a camera changing its mind between every submitted chunk.
// Periodically hold its demand stable until every selected tier is ready.
void churnTest() {
    using T = TextureDetail;
    constexpr uint32_t layers = 13;
    uint32_t seed = 0x17a3b910u;
    auto random = [&] {
        seed = seed*1664525u+1013904223u;
        return seed;
    };
    unsigned total{}, cancelled{};
    for (unsigned slots : {2u,4u,7u}) for (unsigned mids : {2u,4u,8u,12u}) {
        TextureSource desc;
        desc.colorSide = 16;
        desc.surfaceSide = 8;
        desc.bytesPerFrame = 341;
        desc.pinned = {0};
        desc.halfBudgetBytes = mids*(mips::chainBytes(8)+mips::chainBytes(4));
        desc.budgetBytes = slots*(mips::chainBytes(16)+mips::chainBytes(8))+desc.halfBudgetBytes;
        desc.read = [](uint32_t layer, auto paint, auto maps) {
            std::ranges::fill(paint,uint8_t(layer));
            std::ranges::fill(maps,uint8_t(100+layer));
        };
        TextureQueue queue(desc,layers,4,2);
        const auto& stats = queue.stats();
        auto check = [&] {
            std::array<float,layers> encoded{};
            uint32_t full = 0, half = 0;
            for (unsigned i = 0; i < layers; ++i) {
                const auto tier = queue.detail(i);
                const auto slot = encoded[i] = queue.mapping()[i];
                if (tier == T::Coarse) require(slot == -float(i+1),"Incorrect tail address");
                if (tier == T::Full) {
                    require(slot >= 0 && slot < float(stats.slots),"Full address outside array");
                    ++full;
                }
                if (tier == T::Half) {
                    require(slot >= 8388608 && slot < 8388608+float(stats.halfSlots),"Half address outside array");
                    ++half;
                }
                for (unsigned j = 0; j < i; ++j) require(encoded[j] != slot,"Aliased material slots");
            }
            require(queue.mapping()[0] == 0 && full == stats.resident && half == stats.halfResident &&
                    full <= stats.capacity && half <= stats.halfCapacity && stats.detailBytes <= desc.budgetBytes,
                    "Tier pressure exceeded memory limit or retired a pin");
        };
        for (unsigned i = 0; i < 250; ++i) {
            queue.resetPriorities(i%2 != 0);
            std::array<uint32_t,layers> order{};
            for (unsigned k = 0; k < layers; ++k) order[k] = k;
            for (unsigned k = layers-1; k > 1; --k) std::swap(order[k],order[1+random()%k]);
            const auto used = 1+random()%(layers-1);
            for (unsigned k = 1; k <= used; ++k) queue.request(order[k],float(1u<<(layers-k)));
            const bool settle = i%17 == 0;
            auto remaining = settle ? 128u : 1+random()%6;
            for (;;) {
                queue.select();
                if (!stats.loading) break;
                if (!remaining--) {
                    require(!settle,"Stable mip request failed to terminate");
                    break;
                }
                queue.waitForRead();
                const auto part = queue.stage();
                if (!part) continue;
                require(part.bytes.size() <= desc.bytesPerFrame && part.bytes.front() == part.layer+(part.color ? 0u : 100u),
                        "Half pair overlaps another staging span");
                queue.submitted(part);
                check();
            }
            if (settle) {
                require(!stats.missing && stats.wanted == std::min(used+1,stats.capacity+stats.halfCapacity),
                        "Settled tier demand has missing pairs");
                for (unsigned k = 0; k < stats.wanted; ++k)
                    require(queue.detail(order[k]) >= (k < stats.capacity ? T::Full : T::Half),
                            "Selection lost a more important material");
            }
        }
        total += unsigned(stats.promotions);
        cancelled += unsigned(stats.cancelled);
    }
    require(total >= 1000 && cancelled >= 100,"Insufficient churn coverage");
    std::cout << "Tier pressure across 12 pool partitions, " << total << " publications, "
              << cancelled << " cancellations\n";
}

void queueTest() {
    using namespace std::chrono;
    std::array<uint8_t,16> gradient{0,0,0,0,0,0,0,0,255,255,255,255,255,255,255,255};
    std::array<uint8_t,4> sample{};
    mips::reduce(gradient,2,sample,1,true);
    require(sample == std::array<uint8_t,4>{188,188,188,128},"sRGB mip did not average in linear light");
    mips::reduce(gradient,2,sample,1,false);
    require(sample == std::array<uint8_t,4>{128,128,128,128},"Linear map was gamma encoded");
    reject([&] { mips::reduce(gradient,2,sample,0,true); });
    std::array<uint8_t,5*5*4> odd{};
    for (unsigned y=0;y<5;++y) odd[4*(y*5+4)]=255;
    mips::reduce(odd,5,gradient,2,false);
    require(!gradient[0] && gradient[4]==102 && !gradient[8] && gradient[12]==102,
            "Odd-sized mip reduction lost the final column");
    reject([&] { mips::reduce(odd,5,gradient,3,false); });
    auto bad = source();
    bad.bytesPerFrame = 4;
    reject([&] { TextureQueue queue(bad,count,8,4); });
    bad = source();
    bad.pinned = {1,1};
    reject([&] { TextureQueue queue(bad,count,8,4); });
    bad = source();
    bad.budgetBytes /= 3;
    reject([&] { TextureQueue queue(bad,count,8,4); });
    auto config = source();
    std::atomic_uint failures{};
    config.read = [&](uint32_t layer, auto paint, auto maps) {
        if (layer == 3 && !failures++) throw std::runtime_error("Unavailable texture");
        fill(layer,paint,maps);
    };
    TextureQueue queue(config,count,8,4);
    require(queue.stats().capacity == 2 && queue.resident(0) && queue.mapping()[3] == -4.f,
            "Incorrect initial residency");
    const std::array valid{opaque(0,{0,.5f})}, invalid{opaque(1,{0,.5f})};
    queue.validate(valid,{});
    reject([&] { queue.validate(invalid,{}); });
    reject([&] { queue.validate({},std::array<TextureHint,1>{{{count,1}}}); });
    reject<std::out_of_range>([&] { (void)queue.resident(count); });
    auto choose = [&](uint32_t layer) {
        queue.resetPriorities();
        queue.request(layer,1);
        queue.select();
    };
    auto next = [&](uint32_t layer) {
        const auto deadline = steady_clock::now()+seconds(5);
        for (;;) {
            choose(layer);
            auto packet = queue.stage();
            if (packet || queue.stats().failed) return packet;
            if (steady_clock::now() >= deadline) throw std::runtime_error("Stalled texture worker");
            std::this_thread::yield();
        }
    };
    auto stage = [&](uint32_t layer) {
        size_t bytes = 0;
        for (auto part = next(layer); part; part = queue.stage()) {
            require(!queue.resident(layer) && queue.mapping()[layer] < 0 && part.layer == layer &&
                    part.bytes.size() <= config.bytesPerFrame && part.bytes.data() == queue.stage().bytes.data(),
                    "Partial texture visible before submission");
            bytes += part.bytes.size();
            require(queue.submitted(part) == (bytes == colorBytes+surfaceBytes),"Incorrect publication point");
        }
        require(bytes == colorBytes+surfaceBytes && queue.resident(layer),"Incomplete layer promoted");
    };
    stage(1);
    streaming::TextureHistory history;
    const auto first = queue.stats().revision;
    require(history.prepare(&queue,first,false).empty(),"New camera inherited material ages");
    history.submitted();
    auto stale = next(2);
    require(!queue.submitted(stale),"Published one material map before the other");
    choose(1);
    require(!queue.stats().loading && queue.stats().cancelled == 1 && queue.resident(1),"Abandoned upload leaked");
    reject<std::logic_error>([&] { queue.submitted(stale); });
    require(!next(3) && queue.stats().failed == 1 && queue.resident(1) && !queue.resident(3),
            "Failed read disturbed an existing layer");
    queue.retryFailed();
    const auto revision = queue.stats().revision;
    stage(3);
    require(!queue.changedSince(0,revision) && queue.changedSince(1,revision) &&
            !queue.changedSince(2,revision) && queue.changedSince(3,revision),
            "Promotion did not invalidate exactly both affected layers");
    auto ages = history.prepare(&queue,first,true);
    require(ages.size() == count && ages[0] == 64 && ages[1] == 0 && ages[3] == 0,"Bad initial material ages");
    // Discard a prepared frame without submitting it.
    ages = history.prepare(&queue,first,true);
    require(ages.size() == count && ages[1] == 0,"Rejected frame advanced material age");
    history.submitted();
    const auto prior = queue.stats().revision;
    stage(2);
    ages = history.prepare(&queue,prior,true);
    require(ages.size() == count && ages[1] == 1 && ages[2] == 0 && ages[3] == 0,"Incorrect per-material history invalidation");
    history.submitted();
    for (int i = 1; i <= 64; ++i) {
        const auto elapsed = history.prepare(&queue,queue.stats().revision,true);
        require(i < 64 ? !elapsed.empty() && elapsed[2] == i : elapsed.empty(),"Stationary material age did not retire");
        history.submitted();
    }
    require(queue.changedSince(1,revision) && queue.changedSince(2,revision) &&
            queue.changedSince(3,revision) && !queue.changedSince(3,queue.stats().revision),
            "Skipped transport update lost a material change");
    stage(1);
    require(queue.stats().evictions == 3 && queue.stats().promotions == 4 &&
            queue.stats().bytesUploaded == 4*(colorBytes+surfaceBytes)+config.bytesPerFrame &&
            queue.resident(0) && !queue.resident(2) && !queue.resident(3),"Replacement accounting failed");
    std::cout << "Texture mip filtering, pinning, partial uploads, cancellation, retry and eviction passed\n";
}

struct Capture {
    static inline uint32_t sequence{};
    std::string name = (fs::temp_directory_path() / ("cosmic-texture-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(++sequence) + ".png")).string();
    ~Capture() { std::error_code ec; fs::remove(name,ec); }
    std::vector<char> read() const {
        std::ifstream input(name,std::ios::binary);
        std::vector<char> bytes(std::istreambuf_iterator<char>{input},{});
        require(bytes.size() > 200,"Missing camera output");
        return bytes;
    }
};

Model chart(bool overlays = false) {
    const std::array<Vertex,4> vertices{{
        {{-1,-1,0},{0,0,1},{0,0}},{{1,-1,0},{0,0,1},{1,0}},
        {{1,1,0},{0,0,1},{1,1}},{{-1,1,0},{0,0,1},{0,1}}}};
    const std::array<uint32_t,6> indices{0,1,2,0,2,3};
    const std::array sources{MeshSource{vertices,indices}};

    std::array<std::array<uint8_t,colorBytes>,count> paint;
    std::array<std::array<uint8_t,surfaceBytes>,count> maps;
    std::array<TextureLayer,count> layers;
    for (uint32_t i = 0; i < count; ++i) {
        (overlays ? fillDecal : fill)(i,paint[i],maps[i]);
        layers[i] = {{colorSide,paint[i]},{mapSide,maps[i]}};
    }
    const std::array table{overlays ? opaque(0) : opaque(0,{0,.5f}),
                           overlays ? decal(1,.95f) : opaque(1),opaque(2),opaque(3)};
    return {sources,layers,table,8};
}

void priorityTest() {
    auto model = chart();
    auto world = model.createScene();
    View view{{0,0,3},{0,0,0},glm::radians(59.f),0};
    streaming::Feedback input{};
    input.scene = world->id();
    input.topology = world->topologyRevision();
    input.samples = 1024;
    input.pixels = 256*256;
    input.camera = view.camera();
    input.visibility=world->visibilityRevision();
    require(input.applies(*world,view),"A stationary camera rejected its visibility feedback");
    auto shifted=view;
    shifted.orthographicHeight=4;
    require(!input.applies(*world,shifted),"Parallel camera reused perspective visibility feedback");
    shifted=view;
    shifted.viewport.z=.5f;
    require(!input.applies(*world,shifted),"A new presentation gate reused stale visibility feedback");
    TextureQueue queue(tierSource(false),count,8,4);
    auto render = [&](bool reset) {
        input.integrate(view.camera(),reset);
        input.camera = view.camera();
        queue.resetPriorities();
        queue.observe(*world,view,256,256,&input);
        queue.select();
        for (int i = 0; queue.stats().loading && i < 10; ++i) {
            queue.waitForRead();
            while (const auto part = queue.stage()) queue.submitted(part);
            queue.select();
        }
        require(!queue.stats().loading && !queue.stats().missing,"Footprint selection did not settle");
    };
    // A broad wall is already minified at the half-size mip. The smaller
    // object still magnifies the most detailed level, so give it mip 0.
    input.weights = {0,5000,1800,90};
    input.finest = {0,0,600,30};
    render(true);
    require(queue.resident(2) && queue.detail(1) == TextureDetail::Half &&
            queue.detail(3) == TextureDetail::Coarse,"Ignoring the finest visible mip");
    const auto revision = queue.stats().revision;
    for (unsigned i = 0; i < 32; ++i) {
        input.weights[3] = i%2 ? 200.f : 2300.f;
        input.finest[3] = i%2 ? 10.f : 701.f;
        render(false);
        require(queue.stats().revision == revision &&
                queue.stats().visibleWeight == 6800+input.weights[3] && queue.stats().halfWeight == 5000,
                "Noisy tile moved a stable pair or changed the raw counters");
    }
    input.weights = {0,200,4500,2800};
    input.finest = {0,0,0,700};
    render(true);
    require(queue.resident(3) && queue.detail(2) == TextureDetail::Half && input.observations == 1,
            "Cut preserved the previous footprint estimate");
    const std::array<TextureHint,1> hint{{{1,2}}};
    view.textures = hint;
    render(false);
    require(queue.resident(1),"Feedback displaced an explicit full-detail hint");
    // The total weight exceeds any opaque projection, but the finest
    // level still needs the screen-space fallback for secondary views.
    view.textures = {};
    input.weights = {0,80,60,0};
    input.finest = {0,0,4,0};
    render(true);
    require(queue.resident(2),"Coarse observations displaced the finest mip");
    auto close = glm::mat4(1);
    close[3].z = 2.8f;
    for (int i = 0; i < 4; ++i) world->add(0,close,std::array{1u});
    input.topology = world->topologyRevision();
    render(true);
    require(queue.resident(1) && queue.detail(2) == TextureDetail::Half,
            "Repeated projections skipped an unsaturated fine mip");
    std::cout << "Per-mip visibility, noisy tiles, cuts and game priority passed\n";
}

// A detail change on the right must not reset a stationary cutout
// on the left. Compare against identical jitter phases on both sides.
void stationaryTest(RenderPath path, float scale, bool overlays = false) {
    auto model = chart(overlays);
    auto detail = model.geometry();
    const auto programs = shaders(detail);
    auto world = model.createScene();
    glm::mat4 left(1), right(1);
    left[3].x = -1.08f;
    right[3].x = 1.08f;
    world->add(0,left,std::array{0u});
    world->add(0,right,std::array{1u});
    if (overlays) {
        // Put a second copy of the changing decal entirely behind the
        // opaque left chart. Its projected bounds overlap the control.
        auto hidden = left;
        hidden[0].x = hidden[1].y = .75f;
        hidden[3].z = -.04f;
        world->add(0,hidden,std::array{1u});
        auto backing = right;
        backing[3].z = -.04f;
        world->add(0,backing,std::array{0u});
    }
    std::vector<uint8_t> color(count*8*8*4), maps(count*4*4*4);
    for (uint32_t i = 0; i < count; ++i) {
        mips::reduce(detail.baseColor.rgba.subspan(i*colorBytes,colorBytes),colorSide,
                     std::span(color).subspan(i*256,256),8,true);
        mips::reduce(detail.surface.rgba.subspan(i*surfaceBytes,surfaceBytes),mapSide,
                     std::span(maps).subspan(i*64,64),4,false);
    }
    Geometry low = detail;
    low.baseColor = {8,color};
    low.surface = {4,maps};
    auto config = std::make_shared<TextureSource>(source());
    if (overlays) config->read = fillDecal;
    low.textures = config;
    RendererOptions opts;
    opts.validate = true;
    opts.path = path;
    opts.rays = RayMode::Off;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Temporal;
    opts.renderScale = scale;
    opts.gi = GlobalIllumination::Environment;
    opts.optics = false;
    opts.pipelineCacheDirectory = "StreamingPipelines";
    Renderer renderer(OffscreenTarget{320,192},low,programs,opts);
    auto view = View{{0,0,3.8f},{0,0,0},glm::radians(59.f),0};
    view.waitForTextures = true;
    Capture image;
    auto sequence = [&](bool promote, bool preloaded = false) {
        for (int i = 0; i < 24; ++i) {
            view.cut = i == 0;
            const std::array<TextureHint,1> hint{{{preloaded || (promote && i == 23) ? 1u : 2u,1}}};
            view.textures = hint;
            require(renderer.render(view,*world,i == 23 ? image.name.c_str() : nullptr),"Missing stationary sample");
            require(renderer.sceneStats().viewPhase == uint32_t(i),"Texture promotion reset the camera phase");
            require(renderer.textureResident(hint[0].layer),"Blocking prefetch missed a frame");
        }
        using Surface = std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)>;
        Surface raw(SDL_LoadPNG(image.name.c_str()), SDL_DestroySurface);
        if (!raw) throw std::runtime_error(SDL_GetError());
        Surface rgb(SDL_ConvertSurface(raw.get(),SDL_PIXELFORMAT_RGB24), SDL_DestroySurface);
        require(rgb && rgb->w == 320 && rgb->h == 192,"Missing temporal texture comparison");
        return rgb;
    };
    const auto control = sequence(false);
    const auto changed = sequence(true);
    const auto reference = sequence(true,true);
    int stablePixels = 0, reactivePixels = 0;
    uint64_t coarseError{}, promotedError{};
    for (int y = 0; y < 192; ++y) {
        const auto a = static_cast<const uint8_t*>(control->pixels)+y*control->pitch;
        const auto b = static_cast<const uint8_t*>(changed->pixels)+y*changed->pitch;
        const auto c = static_cast<const uint8_t*>(reference->pixels)+y*reference->pitch;
        // The middle of the right card must regain contrast on the
        // blocking frame. A stale running mean changes many pixels too.
        if (y >= 60 && y < 132) {
            for (int i = 3*184; i < 3*241; ++i) {
                coarseError += std::abs(int(a[i])-int(c[i]));
                promotedError += std::abs(int(b[i])-int(c[i]));
            }
        }
        for (int x = 0; x < 320; ++x) {
            if (std::equal(a+3*x,a+3*x+3,b+3*x)) continue;
            if (x < 152) ++stablePixels;
            if (x >= 168) ++reactivePixels;
        }
    }
    std::cout << (overlays ? "Decal" : "Opaque") << " promotion changed " << stablePixels << " untouched and " << reactivePixels
              << " affected pixels at scale " << scale << ", color errors " << coarseError
              << " to " << promotedError << '\n';
    // At 24 samples, keeping the previous history would replace only
    // 1/24 of its color. Demand a substantial first-frame recovery.
    require(coarseError && promotedError*3 < coarseError*2,"Promoted pair did not recover contrast");
    require(stablePixels == 0 && reactivePixels > 2000,"Material change invalidated unrelated camera history");
    renderer.waitIdle();
}

void gpuTest(RenderPath path, DebugView diagnostic) {
    using namespace std::chrono;
    auto model = chart();
    auto detail = model.geometry();
    const auto programs = shaders(detail);
    auto world = model.createScene();
    const auto panel = world->add(0,glm::mat4(1),std::array{1u});
    constexpr OffscreenTarget output{240,144};
    RendererOptions opts;
    opts.validate = true;
    opts.viewportCapacity = 1;
    opts.path = path;
    opts.debug = diagnostic;
    opts.rays = RayMode::Off;
    opts.ambient = AmbientMode::Off;
    opts.antialiasing = AntiAliasing::Off;
    opts.gi = GlobalIllumination::Environment;
    opts.optics = false;
    opts.pipelineCacheDirectory = "StreamingPipelines";
    Renderer renderer(output,detail,programs,opts);
    auto view = View{{0,0,3.8f},{0,0,0},glm::radians(59.f),0};
    view.cut = true;
    const auto other = renderer.createViewport(output.width,output.height);
    Capture primary, inset;
    auto submit = [&](uint32_t layer, std::span<const TextureHint> hints = {}) {
        world->setMaterial(panel,0,layer);
        std::array<CameraRender,2> group{{{other,view,inset.name.c_str()},{{},view,primary.name.c_str()}}};
        // Only the first camera asks for prefetch. The shared transfer
        // belongs to the last one and must not affect either camera yet.
        group.front().view.textures = hints;
        const auto before = renderer.textureStats();
        require(renderer.renderViews(*world,group),"Streamed camera batch failed");
        const auto after = renderer.textureStats();
        require(view.waitForTextures || after.bytesUploaded-before.bytesUploaded <= 4096,"Upload cap exceeded across cameras");
        const auto result = primary.read();
        require(result == inset.read(),"Cameras observed different residency tables");
        return result;
    };
    std::array<std::vector<char>,count> fine, coarse;
    for (uint32_t i = 0; i < count; ++i) fine[i] = submit(i);
    std::vector<uint8_t> color(count*8*8*4), maps(count*4*4*4);
    for (uint32_t i = 0; i < count; ++i) {
        mips::reduce(detail.baseColor.rgba.subspan(i*colorBytes,colorBytes),colorSide,
                     std::span(color).subspan(i*256,256),8,true);
        mips::reduce(detail.surface.rgba.subspan(i*surfaceBytes,surfaceBytes),mapSide,
                     std::span(maps).subspan(i*64,64),4,false);
    }
    Geometry low = detail;
    low.baseColor = {8,color};
    low.surface = {4,maps};
    renderer.replaceGeometry(low,programs);
    for (uint32_t i = 1; i < count; ++i) {
        coarse[i] = submit(i);
        require(coarse[i] != fine[i],"Checker reference lost detail");
    }

    auto config = std::make_shared<TextureSource>(source());
    auto attempts = std::make_shared<std::atomic_uint>();
    config->read = [attempts](uint32_t layer, auto paint, auto surface) {
        if (layer == 3 && !(*attempts)++) throw std::runtime_error("Simulated unavailable layer");
        fill(layer,paint,surface);
    };
    low.textures = config;
    renderer.replaceGeometry(low,programs);
    const auto initial = renderer.textureStats();
    require(initial.streaming && initial.resident == 1 && initial.pinned == 1 && initial.slots == 3 &&
            initial.capacity == 2 && renderer.textureResident(0) && !renderer.textureResident(1),
            "Wrong initial texture pool");
    reject([&] { (void)submit(1,std::array<TextureHint,1>{{{count,1}}}); });
    reject([&] { (void)submit(1,std::array<TextureHint,1>{{{1,0}}}); });
    require(!renderer.textureStats().bytesUploaded,"Rejected request submitted an upload");
    require(submit(0) == fine[0],"Pinned cutout fell back to a coarse alpha test");
    for (auto layer : {1u,2u,3u,1u}) {
        const auto before = renderer.textureStats();
        bool retried = false;
        const std::array<TextureHint,1> hints{{{layer,1}}};
        const auto timeout = steady_clock::now()+seconds(20);
        for (;;) {
            const bool resident = renderer.textureResident(layer);
            const auto pixels = submit(layer,hints);
            require(pixels == (resident ? fine : coarse)[layer],"Incomplete or stale texture visible");
            auto stats = renderer.textureStats();
            require(stats.resident <= 2 && renderer.textureResident(0),"Resident count or pin violated");
            if (resident) break;
            if (stats.failed) {
                require(layer == 3 && !retried && renderer.textureResident(2) &&
                        stats.lastError.find("unavailable") != std::string::npos,"Unreported or destructive read failure");
                renderer.retryTextures();
                retried = true;
            }
            if (steady_clock::now() >= timeout) throw std::runtime_error("Texture upload stalled");
        }
        auto stats = renderer.textureStats();
        require(stats.promotions == before.promotions+1 && stats.bytesUploaded-before.bytesUploaded ==
                colorBytes+surfaceBytes && !stats.failed && !stats.missing && !stats.loading &&
                retried == (layer == 3),"Failed to commit a full material pair");
        const auto old = layer == 1 ? 3u : layer-1;
        require(!renderer.textureResident(old) && submit(old,hints) == coarse[old],
                "Prefetch lost to visible draw or evicted layer still sampled");
    }
    require(renderer.textureStats().evictions == 3,"Unexpected replacement count");
    view.waitForTextures = true;
    *attempts = 0;
    reject<std::runtime_error>([&] { (void)submit(3); });
    require(renderer.textureStats().failed == 1 && renderer.textureResident(1),
            "Blocking read failure changed the active texture set");
    renderer.retryTextures();
    renderer.setAllocationLimit(1);
    reject<AllocationLimitExceeded>([&] { (void)submit(3); });
    renderer.setAllocationLimit(0);
    require(renderer.textureResident(1) && submit(3) == fine[3] && renderer.textureResident(3),
            "Failed staging allocation damaged the retry");
    require(submit(1) == fine[1] && !renderer.textureResident(3),
            "Blocking upload missed the first frame or broke eviction");
    require(path == RenderPath::Visibility || !renderer.textureStats().feedback,
            "Visibility feedback selected on a path without packet IDs");
    if (renderer.textureStats().feedback) {
        // The rear panel is slightly smaller on screen. Hysteresis keeps
        // its detail if we rank by bounds alone. Every visible sample
        // belongs to the front panel. Both cameras should agree.
        auto behind = glm::mat4(1);
        behind[3].z = -.1f;
        const auto occluded = world->add(0,behind,std::array{1u});
        view.cut = false;
        const auto before = renderer.textureStats();
        require(submit(2) == coarse[2] && renderer.textureResident(1),
                "Incorrect initial prediction for the occluded panel");
        std::vector<char> visible;
        for (int i = 0; i < 6; ++i) visible = submit(2);
        auto measured = renderer.textureStats();
        require(visible == fine[2] && renderer.textureResident(2) && !renderer.textureResident(1) &&
                measured.feedbackViews >= before.feedbackViews+4 && measured.feedbackSamples &&
                measured.visibleWeight > 0 && measured.visibleWeight == measured.residentWeight,
                "Real visibility did not replace bounds after the camera fences");
        // Packet ordinals are stable across visibility changes. Both
        // cameras must discard old weights even before reading the next
        // fence, when the shared pool chooses the blocking upload.
        const auto topology = world->topologyRevision();
        world->setVisible(panel,false);
        const auto rear = submit(2);
        require(renderer.textureResident(1) && renderer.textureStats().feedbackViews == measured.feedbackViews &&
                rear != visible,"Hidden panel kept the front layer resident");
        for (int i = 0; i < 6; ++i) require(submit(2) == rear,"Revealed layer lost detail");
        world->setVisible(occluded,false);
        world->setVisible(panel,true);
        const auto views = renderer.textureStats().feedbackViews;
        require(submit(2) == fine[2] && renderer.textureStats().feedbackViews == views &&
                world->topologyRevision() == topology,"Reappearing layer used stale texture feedback");
        world->remove(occluded);
        require(submit(1) == fine[1] && renderer.textureStats().feedbackViews == views,
                "Old packet addresses survived a topology change");
        renderer.resize({243,143});
        for (int i = 0; i < 3; ++i) require(renderer.render(view,*world),"Feedback resize failed");
        measured = renderer.textureStats();
        require(measured.feedbackViews == views+1 && measured.feedbackSamples >= 31*18,
                "Odd feedback extent or stale samples after resizing");
        view.cut = true;
        require(renderer.render(view,*world) && renderer.textureStats().feedbackViews == measured.feedbackViews,
                "A cut used an old visibility estimate");
        renderer.resize(output);
        std::cout << "Texture feedback across occlusion, topology changes, cuts and odd extents passed\n";
    }
    // A malformed replacement must leave the published library usable.
    config->pinned.push_back(0);
    reject([&] { renderer.replaceGeometry(low,programs); });
    require(submit(1) == fine[1],"Rejected texture pool damaged the live library");
    // Capture an independently reduced material as the reference for
    // raw mip 1. Observe both minification and magnification on every
    // exchange so an upload of mip 0 alone cannot satisfy the comparison.
    using T = TextureDetail;
    using Pair = std::array<TextureHint,2>;
    const Pair order{{{1,8},{2,2}}}, swapped{{{1,2},{2,8}}}, cold{{{3,8},{2,2}}};
    const auto sample = [&](uint32_t layer, std::span<const TextureHint> hints) {
        const auto z = view.eye.z;
        view.eye.z = 2.4f;
        const auto close = submit(layer,hints);
        view.eye.z = 8.3f;
        const auto far = submit(layer,hints);
        view.eye.z = z;
        return std::pair{close,far};
    };
    std::vector<uint8_t> halfPaint(count*colorBytes/4), halfMaps(count*surfaceBytes/4);
    for (unsigned i = 0; i < count; ++i) {
        mips::reduce(detail.baseColor.rgba.subspan(i*colorBytes,colorBytes),colorSide,
                     std::span(halfPaint).subspan(i*colorBytes/4,colorBytes/4),colorSide/2,true);
        mips::reduce(detail.surface.rgba.subspan(i*surfaceBytes,surfaceBytes),mapSide,
                     std::span(halfMaps).subspan(i*surfaceBytes/4,surfaceBytes/4),mapSide/2,false);
    }
    Geometry halfDetail = detail;
    halfDetail.baseColor = {colorSide/2,halfPaint};
    halfDetail.surface = {mapSide/2,halfMaps};
    renderer.replaceGeometry(halfDetail,programs);
    const auto halfReference = sample(2,{});
    const auto exercise = [&](const TextureSource& data, bool bc) {
        low.textures = std::make_shared<TextureSource>(data);
        auto incompatible = programs;
        incompatible.halfTextures = false;
        reject([&] { renderer.replaceGeometry(low,incompatible); });
        renderer.replaceGeometry(low,programs);
        const auto first = sample(1,order);
        const auto mid = sample(2,order);
        if (!bc) require(mid == halfReference && submit(1,order) == fine[1] && submit(0,order) == fine[0],
                         "Mip 1 disagreed with the separately reduced image or changed the pin");
        require(renderer.textureDetail(1) == T::Full && renderer.textureDetail(2) == T::Half &&
                renderer.textureDetail(3) == T::Coarse && submit(3,order) == coarse[3],
                "Incorrect visible texture tiers");
        const auto stats = renderer.textureStats();
        require(!stats.missing && stats.halfResident == 1 && stats.resident == 2,"Tier prefetch missed a pair");
        view.waitForTextures = false;
        const auto deadline = steady_clock::now()+seconds(15);
        const auto before = submit(2,order);
        while (!renderer.textureResident(2)) {
            require(submit(2,swapped) == before,"Visible tier changed in the middle of a camera batch");
            require(steady_clock::now() < deadline,"Stalled tier promotion");
        }
        view.waitForTextures = true;
        const auto after = renderer.textureStats();
        const auto base = bc ? bc7::levelBytes(colorSide)+bc7::levelBytes(mapSide) : colorBytes+surfaceBytes;
        require(after.upgrades == 1 && after.downgrades == 1 && !after.evictions &&
                after.bytesUploaded-stats.bytesUploaded == base &&
                after.bytesCopied == data.halfBudgetBytes/2*(bc ? 2 : 1) &&
                renderer.textureDetail(1) == T::Half && renderer.textureDetail(2) == T::Full,
                "Incorrect transfer or GPU copy count");
        const auto second = sample(2,swapped);
        require(second.first != mid.first && (!bc ? submit(2,swapped) == fine[2] : true),
                "Upgrade did not restore the highest mip");
        require(sample(1,order) == first && sample(2,order) == mid,
                "Repeated mip exchange changed the color or surface maps");
        require(sample(2,cold) == mid && renderer.textureDetail(1) == T::Coarse,
                "Retiring a different layer altered retained mips");
        // Compare both directions of a GPU copy to freshly loaded data.
        renderer.replaceGeometry(low,programs);
        require(sample(2,swapped) == second,"Reconstructed pair differs from a cold full upload");
        require(sample(2,order) == mid && sample(1,order) == first,
                "GPU downgrade differs from a fresh mip-1 load");
        if (renderer.textureStats().feedback) {
            // Exercise the individual camera and its 16-frame estimate.
            auto behind = glm::mat4(1);
            behind[3].z = -.1f;
            const auto back = world->add(0,behind,std::array{2u});
            view.cut = false;
            for (int i = 0; i < 18; ++i) require(renderer.render(view,*world),"Tiered feedback warmup failed");
            const auto seen = renderer.textureStats().feedbackViews;
            require(renderer.textureResident(1) && seen > 0,"Front mip was not observed");
            world->setVisible(panel,false);
            for (int i = 0; i < 6; ++i) {
                require(renderer.render(view,*world) && renderer.textureResident(2),
                        "Hidden mip-zero estimate displaced the newly visible surface");
                if (!i) require(renderer.textureStats().feedbackViews == seen,"Consumed a stale visibility tile");
            }
            require(renderer.textureStats().feedbackViews > seen,"Feedback did not resume after hiding an object");
            world->setVisible(panel,true);
            world->remove(back);
            view.cut = true;
        }
    };
    exercise(tierSource(false),false);
#ifdef COSMIC_TEST_BC7
    if (renderer.info().bcTextures) {
        struct Chains { std::vector<uint8_t> paint, maps; };
        bake::BlockEncoder encoder(2);
        auto blocks = std::make_shared<std::array<Chains,count>>();
        for (size_t i = 0; i < count; ++i) {
            blocks->at(i).paint = encoder.encode(detail.baseColor.rgba.subspan(i*colorBytes,colorBytes),colorSide,true);
            blocks->at(i).maps = encoder.encode(detail.surface.rgba.subspan(i*surfaceBytes,surfaceBytes),mapSide,false);
        }
        auto cfg = tierSource(true);
        auto load = [blocks](bool skipBase) {
            return [blocks,skipBase](uint32_t i, auto paint, auto maps) {
                const auto& src = blocks->at(i);
                auto copy = [skipBase](const auto& data, auto dst) {
                    const auto range = skipBase ? std::span(data).last(dst.size()) : std::span(data).first(dst.size());
                    std::ranges::copy(range,dst.begin());
                };
                copy(src.paint,paint);
                copy(src.maps,maps);
            };
        };
        cfg.read = cfg.readBase = load(false);
        cfg.readHalf = load(true);
        cfg.bytesPerFrame = 339;
        exercise(cfg,true);
        const auto half = submit(2,order);
        const auto full = submit(2,swapped);
        require(full != half && half != coarse[2],"Test pattern cannot distinguish the three mip tiers");
        cfg.bytesPerFrame = 2048;
        low.textures = std::make_shared<TextureSource>(cfg);
        renderer.replaceGeometry(low,programs);
        view.waitForTextures = false;
        const auto deadline = steady_clock::now()+seconds(15);
        unsigned previews{};
        for (;;) {
            const auto prior = renderer.textureDetail(2);
            const auto pixels = submit(2);
            require(pixels == (prior == T::Full ? full : prior == T::Half ? half : coarse[2]),
                    "Intermediate preview disagreed with a cold upload");
            if (prior == T::Full) break;
            if (prior == T::Half) ++previews;
            require(steady_clock::now() < deadline,"Early preview stalled");
        }
        const auto stats = renderer.textureStats();
        require(previews && stats.previews == 1 && stats.upgrades == 1 && !stats.missing &&
                stats.bytesUploaded == bc7::chainBytes(colorSide)+bc7::chainBytes(mapSide),
                "BC7 preview repeated an upload or never reached full detail");
        view.waitForTextures = true;
        std::cout << "BC7 previews, split reads and GPU mip copies matched cold reference images\n";
    }
#endif

    renderer.replaceGeometry(detail,programs);
    require(!renderer.textureStats().streaming && submit(2) == fine[2],"Streaming state survived library change");
    renderer.waitIdle();
}
} // namespace

void checkTextureQueue() { queueTest(); blockTransfers(); tierQueueTest(); previewTest(); churnTest(); priorityTest(); }

void checkStreaming() {
    SDL_SetMainReady();
    if (!SDL_Init(0)) throw std::runtime_error(SDL_GetError());
    gpuTest(RenderPath::Visibility,DebugView::Base);
    gpuTest(RenderPath::GBuffer,DebugView::Normal);
    gpuTest(RenderPath::Forward,DebugView::Lit);
    stationaryTest(RenderPath::Visibility,1.f);
    stationaryTest(RenderPath::GBuffer,.75f);
    stationaryTest(RenderPath::Visibility,1.f,true);
    stationaryTest(RenderPath::GBuffer,.75f,true);
    SDL_Quit();
    require(Renderer::validationErrors() == 0,"Vulkan errors while replacing texture layers");
    std::cout << "Atomic color and surface residency across visibility, G-buffer and forward camera pairs passed\n";
}
