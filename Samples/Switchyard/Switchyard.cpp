#include "Switchyard.h"
#include <flecs.h>

#include <array>
#include <bit>
#include <cstddef>
#include <memory>
#include <mutex>
#include <stdexcept>

static_assert(sizeof(SyCheckpoint) == 40 && sizeof(SyCart) == 16);
static_assert(sizeof(SyFrame) == 256 && offsetof(SyFrame,carts) == 64);

namespace {
constexpr uint64_t origin = (uint64_t{1} << 53) + 17;
constexpr uint32_t crossing = 2, departure = 4;
constexpr uint32_t duration = SY_CARS-1+departure;
constexpr uint32_t kinds = 3;
static_assert(SY_SLOTS == kinds*departure);

// Keep process-level component registration and Flecs world teardown in
// one place. Simulation uses private worlds, with one writer per game.
std::mutex lifecycle;

struct Family { uint32_t target, firstSlot; };
constexpr std::array<Family,kinds> families{{{SY_UP,0},{SY_CENTER,4},{SY_DOWN,8}}};
constexpr std::array<uint32_t,SY_CARS> manifest{0,2,1,2,0,1,0,2,1,0,1,2};
uint32_t kind(uint32_t order, uint32_t pattern) {
    const auto value = manifest[order];
    return ((pattern < kinds ? value : kinds-1-value) + pattern) % kinds;
}

struct Cargo { uint64_t actor; uint32_t order, family, slot; };
struct Flight { uint32_t age; };
struct Branch { uint32_t route; };

uint32_t choice(const SyCheckpoint& s, uint32_t i) { return (s.routes >> (2*i)) & 3; }
bool valid(const SyCheckpoint& s) {
    if (s.version != SY_VERSION || s.period < 60 || s.period > 300 || s.pattern >= 6 ||
        s.elapsed > duration*s.period || s.tick < s.elapsed || s.gate < SY_UP || s.gate > SY_DOWN ||
        s.first < origin || s.first > UINT64_MAX-SY_CARS || (s.first-origin)%SY_CARS ||
        s.routes >> (SY_CARS*2)) return false;
    // Each previous set of IDs consumed at least one tick outside this
    // round. Reset takes a whole tick. A direct restart on Start requires
    // a completed previous round, even if it advances the new one at once.
    if ((s.first-origin)/SY_CARS > s.tick-s.elapsed) return false;
    if (!s.tick && s.gate != SY_CENTER) return false;
    for (uint32_t i=0; i<SY_CARS; ++i) {
        const auto boundary = (i+crossing)*s.period;
        if (bool(choice(s,i)) != (s.elapsed >= boundary)) return false;
        if (s.elapsed == boundary && choice(s,i) != s.gate) return false;
    }
    return true;
}
} // namespace

struct SySession {
    SyCheckpoint state;
    uint32_t delivered{}, matched{};
    bool failed{};
    flecs::world world;
    std::array<flecs::entity_t,SY_SLOTS> slots{};
    flecs::query<const Cargo,const Flight,const Branch*> publication;

    explicit SySession(const SyCheckpoint& start) : state{} {
        world.system<Flight>().each([](Flight& move) { ++move.age; });
        // A branch is chosen once. Flecs defers the structural change
        // until it is safe to change the table containing the current row.
        world.system<const Cargo,const Flight>().without<Branch>()
            .each([this](flecs::entity e, const Cargo& info, const Flight& move) {
                if (move.age != crossing*state.period) return;
                state.routes |= state.gate << (info.order*2);
                e.set(Branch{state.gate});
            });
        world.system<const Cargo,const Flight,const Branch>()
            .each([this](flecs::entity e, const Cargo& info, const Flight& move, const Branch& branch) {
                if (move.age != departure*state.period) return;
                deliver(info.order,info.family,branch.route);
                slots[info.slot] = 0;
                e.destruct();
            });
        publication = world.query_builder<const Cargo,const Flight,const Branch*>().cached().build();
        prepareStorage();
        state = start;
        for (uint32_t i=0; i<SY_CARS; ++i) {
            if (state.elapsed < i*state.period) break;
            auto age = state.elapsed-i*state.period;
            if (age >= departure*state.period) deliver(i,kind(i,state.pattern),choice(state,i));
            else spawn(i,age);
        }
    }

    void deliver(uint32_t order, uint32_t family, uint32_t route) {
        ++delivered;
        if (families[family].target == route) matched |= 1u << order;
    }
    void spawn(uint32_t order, uint32_t age) {
        const auto family = kind(order,state.pattern);
        const auto slot = families[family].firstSlot + order%departure;
        if (slots[slot]) throw std::logic_error("Occupied dispatch slot");
        auto cart = world.entity().set(Cargo{state.first+order,order,family,slot}).set(Flight{age});
        if (const auto route = choice(state,order)) cart.set(Branch{route});
        slots[slot] = cart.id();
    }
    void clear() {
        for (auto& owner : slots) {
            if (owner) world.entity(owner).destruct();
            owner = 0;
        }
        delivered = matched = 0;
    }
    void prepareStorage() {
        // The busiest boundary has two approaching carts and two that
        // have branched. Prime both tables, the scheduled queries and the
        // deferred add/delete commands before installing the checkpoint.
        // No real actor IDs, game ticks or input are consumed here.
        state.period = 60;
        state.gate = SY_CENTER;
        state.routes = SY_UP | (SY_DOWN<<2);
        for (uint32_t i=0; i<departure; ++i) spawn(i,(departure-i)*state.period-1);
        world.run_pipeline(world.get_pipeline(),1.f/120.f);
        clear();
    }
    void restart() {
        clear();
        state.first += SY_CARS;
        state.elapsed = state.routes = 0;
        spawn(0,0);
    }
    void step(uint32_t gate, uint32_t pressed) {
        ++state.tick;
        state.gate = gate;
        const bool ended = state.elapsed == duration*state.period;
        if ((pressed & SY_RESET) || (ended && (pressed & SY_START))) restart();
        if ((pressed & SY_RESET) || (!state.elapsed && !(pressed & SY_START)) ||
            state.elapsed == duration*state.period) return;
        ++state.elapsed;
        if (!world.progress(1.f/120.f)) throw std::runtime_error("Simulation stopped");
        const auto order = state.elapsed/state.period;
        if (order < SY_CARS && state.elapsed%state.period == 0) spawn(order,0);
    }
    SyFrame read() {
        SyFrame out{};
        out.state = state;
        out.phase = !state.elapsed ? SY_WAITING : delivered == SY_CARS ? SY_COMPLETE : SY_RUNNING;
        out.delivered = delivered;
        out.matched = matched;
        out.score = uint32_t(std::popcount(matched));
        publication.each([&](const Cargo& info, const Flight& move, const Branch* branch) {
            out.carts[info.slot] = {info.actor,move.age,branch ? branch->route : 0u};
            if (branch) return;
            const auto time = crossing*state.period-move.age;
            if (!out.countdown || time < out.countdown) {
                out.countdown = time;
                out.next = families[info.family].target;
            }
        });
        return out;
    }
};

extern "C" {

uint32_t sy_version() { return SY_VERSION; }

uint32_t sy_open(uint32_t period, uint32_t pattern, SySession** out, SyFrame* frame) {
    const SyCheckpoint start{0,origin,SY_VERSION,period,pattern,0,SY_CENTER,0};
    return sy_restore(&start,out,frame);
}

uint32_t sy_restore(const SyCheckpoint* state, SySession** out, SyFrame* frame) {
    if (!out) return SY_INVALID;
    *out = nullptr;
    if (!state || !frame || !valid(*state)) return SY_INVALID;
    try {
        std::scoped_lock lock(lifecycle);
        auto game = std::make_unique<SySession>(*state);
        *frame = game->read();
        *out = game.release();
        return SY_OK;
    } catch (...) { return SY_FAILED; }
}

uint32_t sy_step(SySession* game, uint64_t nextTick, uint32_t gate, uint32_t pressed, SyFrame* frame) {
    if (!game || !frame || gate < SY_UP || gate > SY_DOWN || (pressed & ~uint32_t(SY_START | SY_RESET)))
        return SY_INVALID;
    if (game->failed) return SY_FAILED;
    const auto& s = game->state;
    if (s.tick == UINT64_MAX || nextTick != s.tick+1) return SY_STALE;
    if (s.first > UINT64_MAX-2*SY_CARS &&
        ((pressed & SY_RESET) || ((pressed & SY_START) && s.elapsed == duration*s.period))) return SY_INVALID;
    try {
        game->step(gate,pressed);
        *frame = game->read();
        return SY_OK;
    } catch (...) {
        // A failed native tick ends the play session. Never expose a
        // partially mutated state as a successful retry.
        game->failed = true;
        return SY_FAILED;
    }
}

void sy_close(SySession* game) {
    std::scoped_lock lock(lifecycle);
    delete game;
}

} // extern "C"
