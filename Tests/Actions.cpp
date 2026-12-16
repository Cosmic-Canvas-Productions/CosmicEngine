#include <Core/Actions.hpp>
#include "AllocationProbe.hpp"
#include <iostream>
#include <random>
#include <vector>

namespace {
using namespace cosmic;

void check(bool valid) {
    if (!valid) throw std::runtime_error("Incorrect fixed-tick action");
}
void reject(auto operation) {
    try { operation(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("Invalid binding accepted");
}

void boundaries() {
    constexpr uint64_t first = 1, high = uint64_t{1} << 63;
    const auto bindings = std::array{ActionBinding{1,1},ActionBinding{1,64},ActionBinding{1023,64}};
    ActionMap map(bindings);
    check(!map.bound(0) && !map.bound(1024) && map.bound(1023));
    map.set(1024,true);
    map.set(1,true);
    map.set(1,true);
    map.set(1,false);
    map.set(1,false);
    check(map.step() == ActionState{0,first|high,first|high});
    check(map.step() == ActionState{});
    map.set(1023,true);
    map.set(1,true);
    map.set(1,false);
    check(map.step() == ActionState{high,first|high,first});
    check(map.step() == ActionState{high,0,0});
    map.set(1023,false);
    map.set(1023,true);
    check(map.step() == ActionState{high,high,high});
    map.set(1,true);
    map.cancel();
    map.set(1023,true);
    check(map.step() == ActionState{high,high,high});
    map.cancel();
    check(map.step() == ActionState{0,0,high});
    map.set(1,true);
    map.set(1,false);
    map.discardPulses();
    check(map.step() == ActionState{});
    map.set(1,true);
    map.discardPulses();
    const auto held = map.step();
    check(held.down(1) && held.down(64) && held.wentDown(64) && !held.wentUp(1));
    map.tap(64);
    map.tap(64);
    map.tap(2);
    reject([&] { map.tap(0); });
    reject([&] { map.tap(65); });
    check(map.step()==ActionState{first|high,high|2,high|2});
    check(map.step()==ActionState{first|high,0,0});
    map.tap(3);
    map.discardPulses();
    check(map.step()==ActionState{first|high,0,0});
    for (auto bad : {ActionBinding{0,1},ActionBinding{1024,1},ActionBinding{1,0},ActionBinding{1,65},
                     ActionBinding{2,64}}) {
        reject([&] { map.bind(std::array{ActionBinding{2,64},bad}); });
        check(map.held(1) && map.held(64) && map.step() == ActionState{first|high,0,0});
    }
    reject([&] { (void)held.down(0); });
    reject([&] { (void)held.wentDown(65); });
    map.bind({});
    check(map.step() == ActionState{0,0,first|high});
    check(map.step() == ActionState{});
}

void allSources() {
    std::vector<ActionBinding> bindings;
    for (uint16_t source = 1; source <= ActionMap::maxSource; ++source)
        for (uint16_t action = 1; action <= 64; ++action) bindings.push_back({source,action});
    ActionMap map(bindings);
    for (const auto& pair : bindings) map.set(pair.source,true);
    check(map.step() == ActionState{UINT64_MAX,UINT64_MAX,0});
    for (uint16_t source = 1; source < ActionMap::maxSource; ++source) map.set(source,false);
    check(map.step() == ActionState{UINT64_MAX,0,0});
    map.set(ActionMap::maxSource,false);
    check(map.step() == ActionState{0,0,UINT64_MAX});
}

void randomSequence() {
    std::mt19937_64 random(710955);
    std::array<uint64_t,24> masks{};
    std::array<bool,24> down{};
    std::vector<ActionBinding> bindings;
    for (uint16_t key = 0; key < masks.size(); ++key) {
        masks[key] = random() & random() & random();
        for (uint16_t bit = 0; bit < 64; ++bit)
            if (masks[key] & (uint64_t{1}<<bit)) bindings.push_back({uint16_t(key+1),uint16_t(bit+1)});
    }
    ActionMap map(bindings);
    // Compare the incremental counters with a full reduction after each
    // physical event. Random tick boundaries include empty and busy frames.
    ActionState expected;
    uint64_t previous = 0;
    watching.store(true);
    for (unsigned i = 0; i < 1'048'576; ++i) {
        const auto key = random()%down.size();
        if (random()%53 == 0) {
            map.cancel();
            down.fill(false);
            expected = {0,0,previous};
        } else {
            down[key] = (random()&1) != 0;
            map.set(unsigned(key+1),down[key]);
            uint64_t now = 0;
            for (size_t j = 0; j < masks.size(); ++j)
                if (down[j]) now |= masks[j];
            expected.pressed |= now & ~expected.held;
            expected.released |= expected.held & ~now;
            expected.held = now;
        }
        if (random()%7 == 0) {
            const auto next = map.step();
            check(next == expected && ActionState::advance(previous,next.sample()) == expected);
            previous = next.held;
            expected.pressed = expected.released = 0;
            if (random()%3 == 0) check(map.step() == expected);
        }
    }
    check(map.step() == expected);
    watching.store(false);
    check(allocations.load() == 0);
}
} // namespace

int main() try {
    boundaries();
    allSources();
    randomSequence();
    std::cout << "Action edges, cancellation, rebind, 1023 sources and 1048576 random events passed with no hot allocations\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    return 1;
}
