#include <Core/FixedStepClock.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using namespace std::chrono_literals;
using cosmic::FixedStepClock;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

template<class Error>
void rejects(auto operation) {
    try { operation(); }
    catch (const Error&) { return; }
    throw std::runtime_error("Invalid clock operation was accepted");
}

void partitioning() {
    FixedStepClock clock({120,12});
    check(clock.advance(8'333'333ns).count == 0, "Rounded the first 120 Hz tick down");
    check(clock.advance(1ns).count == 1, "Missed a fractional tick boundary");
    check(clock.advance(16'666'666ns).count == 2 && clock.alpha() == 0, "25 ms must be three ticks");
    clock.reset();

    // The total and phase must be independent of how each second is split.
    constexpr std::array intervals{1ms, 8ms, 35ms, 0ms, 19ms, 2ms, 35ms};
    for (unsigned i = 0; i < 10'000; ++i) {
        unsigned steps{};
        for (auto elapsed : intervals) {
            const auto batch = clock.advance(elapsed);
            check(!batch.dropped && clock.alpha() >= 0 && clock.alpha() < 1, "Invalid phase or catch-up");
            steps += batch.count;
        }
        check(steps == 12 && clock.alpha() == 0, "Uneven frame drift");
    }
    check(clock.ticks() == 120'000 && clock.seconds() == 1000, "Incorrect accumulated time");
}

void control() {
    FixedStepClock clock({120,12});
    check(clock.advance(5ms).count == 0 && clock.alpha() == .6, "Lost partial step");
    clock.setPaused(true);
    check(!clock.advance(5h).count && !clock.advanceTicks(4).count, "Pause advanced time");
    check(clock.step().count == 1 && clock.paused() && clock.alpha() == .6, "Single step changed phase");
    clock.setPaused(false);
    check(clock.advance(20ms).count == 3 && clock.ticks() == 4, "Resume lost phase or counted paused time");
    rejects<std::logic_error>([&] { (void)clock.step(); });
    const auto stall = clock.advance(10s+1ms);
    check(stall.count == 12 && stall.dropped == 1188 && clock.alpha() == .12, "Unbounded catch-up");
    check(!clock.advance(0ns).count && clock.ticks() == 16, "Stall left a backlog");
    clock.setPaused(true);
    clock.reset();
    check(clock.paused() && !clock.ticks() && clock.alpha() == 0, "Reset kept stale time or unpaused");
    clock.setPaused(false);
    for (unsigned i = 0; i < 108'000; ++i)
        check(clock.advanceTicks(4).count == 4, "Wrong automated step count");
    check(clock.ticks() == 432'000 && clock.seconds() == 3600 && clock.alpha() == 0, "Scripted time drift");
}

void limits() {
    rejects<std::invalid_argument>([] { FixedStepClock clock({0,1}); });
    rejects<std::invalid_argument>([] { FixedStepClock clock({1,0}); });
    rejects<std::invalid_argument>([] { FixedStepClock clock({1'000'000'001,1}); });
    FixedStepClock clock({1'000'000'000,1});
    rejects<std::invalid_argument>([&] { (void)clock.advance(-1ns); });
    const auto longest = std::chrono::nanoseconds::max();
    const auto stall = clock.advance(longest);
    check(stall.count == 1 && stall.dropped == uint64_t(longest.count())-1, "Long interval overflow");
    check(clock.advanceTicks(45).count == 45 && clock.ticks() == 46, "Interactive cap affected exact ticks");
}

void recordingLimit() {
    // At, below and above the catch-up threshold. Elapsed time beyond
    // a completed recording contributes neither dropped ticks nor phase.
    for (uint32_t stop : {1u,11u,12u,13u,24u,25u,53u,65'536u}) {
        FixedStepClock clock({120,12,stop});
        auto first = clock.advance(10s+1ms);
        if (stop > 12) {
            check(first.count == 12 && first.dropped == 1188 && clock.alpha() == .12, "Lost genuine catch-up drops");
            check(clock.advanceTicks(stop-13).count == stop-13, "Incorrect partial scripted input");
            auto last = clock.advance(std::chrono::nanoseconds::max());
            check(last.count == 1 && !last.dropped, "Overran final tick");
        } else check(first.count == stop && !first.dropped, "Past-end time counted as dropped");
        check(clock.ticks() == stop && clock.atTickLimit() && clock.alpha() == 0, "Invalid final phase");
        auto after = clock.advance(1h);
        check(!after.count && !after.dropped && !clock.advanceTicks(UINT32_MAX).count, "Advanced after the end");
        clock.setPaused(true);
        rejects<std::logic_error>([&] { (void)clock.step(); });
        clock.reset();
        clock.setPaused(false);
        check(clock.advance(2ms).count == 0 && clock.advanceTicks(stop-1).count == stop-1, "Failed bounded reset");
        clock.setPaused(true);
        check(clock.step().count == 1 && clock.atTickLimit() && clock.alpha() == 0, "Paused step kept a partial tick");
        clock.setPaused(false);
        check(clock.untilNextTick()==std::chrono::nanoseconds::max(),"Completed recording still requested a tick");
        clock.setPaused(true);
        clock.reset();
        clock.setPaused(false);
        check(clock.advanceTicks(UINT32_MAX).count == stop && clock.atTickLimit(), "Scripted input exceeded recording");
    }
}

void mixedIntervals() {
    // Keep the reference product within 64 bits. Compare direct multiplication
    // with the clock's split-second calculation after every operation.
    constexpr uint64_t base = 1'000'000'000;
    std::mt19937_64 random(7331);
    for (auto hz : {1u,7u,24u,30u,59u,60u,90u,120u,144u,165u,240u,360u,1001u,1'000'000'000u}) {
        for (auto cap : {1u,12u,999u}) {
            FixedStepClock clock({hz,cap});
            uint64_t expected{}, phase{};
            bool paused{};
            for (int i = 0; i < 100'000; ++i) {
                if (random()%256 == 0) { clock.reset(); expected = phase = 0; }
                if (random()%23 == 0) {
                    paused = !paused;
                    clock.setPaused(paused);
                }
                if (paused && random()%19 == 0) {
                    check(clock.step().count == 1,"Missing paused tick");
                    ++expected;
                }
                const auto range = random()%8 == 0 ? 10'000'000'000ull : 100'000'000ull;
                const auto ns = random()%range;
                if (!paused) phase += ns*hz;
                const auto total = phase/base;
                phase %= base;
                const auto due = std::min(total,uint64_t(cap));
                expected += due;
                const auto batch = clock.advance(std::chrono::nanoseconds(ns));
                check(batch.count == due && batch.dropped == total-due && clock.ticks() == expected &&
                      clock.paused() == paused && std::abs(clock.alpha()-double(phase)/base) < 1e-14,
                      "Mixed intervals diverged from integer reference");
                const auto wait=clock.untilNextTick();
                if (paused) check(wait==std::chrono::nanoseconds::max(),"Paused clock still requested a tick");
                else {
                    // The preceding nanosecond must be too early.
                    const auto delay=uint64_t(wait.count());
                    check(delay>=1 && delay<=base && (delay-1)*hz+phase<base && delay*hz+phase>=base,
                          "Next tick deadline rounded or drifted");
                }
            }
        }
    }
}
} // namespace

int main() {
    try {
        partitioning();
        control();
        limits();
        recordingLimit();
        mixedIntervals();
        std::cout << "Fixed steps, partitioning, controls, stalls and one hour of scripted time passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
