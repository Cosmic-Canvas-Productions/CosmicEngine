#include "Switchyard.h"

#include <array>
#include <atomic>
#include <cstring>
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

using Game = std::unique_ptr<SySession,decltype(&sy_close)>;
constexpr uint64_t first = (uint64_t{1}<<53)+17;

// Independent closed-form model. It retains only the original manifest,
// clock and switch choices. Derive every cart, slot and score from time.
// The game DLL evolves live Flecs entities instead.
struct Reference {
    uint32_t period, pattern;
    uint64_t tick{}, base = first;
    uint32_t time{}, gate = 2;
    std::array<uint32_t,12> decisions{};

    uint32_t target(uint32_t order) const {
        constexpr std::string_view cards = "132312132123";
        constexpr std::string_view colors[] = {"123","231","312","321","132","213"};
        return uint32_t(colors[pattern][size_t(cards[order]-'1')]-'0');
    }
    void advance(uint32_t lane, uint32_t presses) {
        ++tick;
        gate = lane;
        if ((presses & 2) || ((presses & 1) && time == 15*period)) {
            base += 12;
            time = 0;
            decisions.fill(0);
        }
        if (presses & 2) return;
        if (!time && !presses) return;
        if (time == 15*period) return;
        ++time;
        for (uint32_t i=0; i<12; ++i)
            if (time == (i+2)*period) decisions[i] = lane;
    }
    SyFrame expected() const {
        SyFrame out{};
        out.state = {tick,base,1,period,pattern,time,gate,0};
        out.phase = time == 0 ? 0u : time == 15*period ? 2u : 1u;
        for (uint32_t i=0; i<12; ++i) {
            if (time < i*period) break;
            out.state.routes |= decisions[i]<<(2*i);
            const uint32_t aim = target(i);
            if (time >= (i+4)*period) {
                ++out.delivered;
                if (aim == decisions[i]) {
                    ++out.score;
                    out.matched |= 1u<<i;
                }
            } else {
                const auto slot = 4*(aim-1)+(i%4);
                require(!out.carts[slot].actor,"Oracle double-booked a cart");
                out.carts[slot] = {base+i,time-i*period,decisions[i]};
                if (!out.next && !decisions[i]) {
                    out.next = aim;
                    out.countdown = (i+2)*period-time;
                }
            }
        }
        return out;
    }
};

struct Trial {
    Reference reference;
    Game game{nullptr,sy_close};
    SyFrame frame{};

    Trial(uint32_t speed, uint32_t pattern) : reference{speed,pattern} {
        SySession* handle{};
        require(sy_open(speed,pattern,&handle,&frame) == SY_OK && handle,"Cannot open game");
        game.reset(handle);
        check();
    }
    void check() const {
        const auto want = reference.expected();
        if (std::memcmp(&frame,&want,sizeof(frame))) {
            std::cerr << "Diverged on tick " << reference.tick << ", period " << reference.period
                      << ", pattern " << reference.pattern << ", phase " << frame.phase << ", routes "
                      << frame.state.routes << " expected " << want.state.routes << '\n';
            throw std::runtime_error("Mismatched Switchyard frame");
        }
    }
    void step(uint32_t lane, uint32_t buttons = 0) {
        reference.advance(lane,buttons);
        require(sy_step(game.get(),reference.tick,lane,buttons,&frame) == SY_OK,"Unexpected rejected command");
        check();
    }
    void reopen() {
        SySession* fresh{};
        SyFrame copy{};
        require(sy_restore(&frame.state,&fresh,&copy) == SY_OK && fresh,"Cannot restore checkpoint");
        require(!std::memcmp(&copy,&frame,sizeof(copy)),"Restored different game state");
        game.reset(fresh);
        frame = copy;
        check();
    }
    void reject(SyCheckpoint checkpoint) {
        SySession* illegal{};
        SyFrame copy = frame;
        const auto status = sy_restore(&checkpoint,&illegal,&copy);
        Game cleanup(illegal,sy_close);
        require(status == SY_INVALID && !illegal && !std::memcmp(&copy,&frame,sizeof(copy)),
                "Malformed checkpoint changed the session");
    }
};

void invalid() {
    require(sy_version()==1,"Wrong API");
    SyFrame out{};
    SySession* temp{};
    require(sy_open(120,1,nullptr,&out)==SY_INVALID && sy_open(120,1,&temp,nullptr)==SY_INVALID &&
            sy_restore(nullptr,&temp,&out)==SY_INVALID && sy_open(0,0,&temp,&out)==SY_INVALID &&
            sy_open(59,0,&temp,&out)==SY_INVALID && sy_open(301,0,&temp,&out)==SY_INVALID &&
            sy_open(120,6,&temp,&out)==SY_INVALID && !temp,"Opening invalid game");
    sy_close(nullptr);
    Trial t(60,0);
    const auto fresh = t.frame.state;
    auto c = fresh;
    c.version++; t.reject(c);
    c = fresh; c.first--; t.reject(c);
    c = fresh; c.first++; t.reject(c);
    c = fresh; c.first += 12; t.reject(c);
    c = fresh; c.first = UINT64_MAX; t.reject(c);
    c = fresh; c.elapsed = 1; t.reject(c);
    c = fresh; c.tick = c.elapsed = 1; c.first += 12; t.reject(c);
    c = fresh; c.gate = 4; t.reject(c);
    c = fresh; c.gate = 3; t.reject(c);
    c = fresh; c.routes = 1; t.reject(c);
    c = fresh; c.routes = 1u<<24; t.reject(c);
    c = fresh; c.tick = c.elapsed = 901; t.reject(c);
    t.reopen();
    for (uint32_t i=0; i<120; ++i) t.step(1,i==0);
    require(t.frame.state.routes==1,"Missed gate");
    c = t.frame.state; c.routes=0; t.reject(c);
    c = t.frame.state; c.routes=3; t.reject(c);
    c = t.frame.state; c.routes|=4; t.reject(c);
    c = t.frame.state; c.first+=12; t.reject(c);
    ++c.tick;
    require(sy_restore(&c,&temp,&out)==SY_OK,"Rejected a legal reset at the tick bound");
    sy_close(temp);
    c.first+=12; t.reject(c);
    auto* g = t.game.get();
    out = t.frame;
    require(sy_step(nullptr,121,3,1,&out)==SY_INVALID && sy_step(g,121,3,0,nullptr)==SY_INVALID &&
            sy_step(g,121,0,0,&out)==SY_INVALID && sy_step(g,121,4,0,&out)==SY_INVALID &&
            sy_step(g,121,1,4,&out)==SY_INVALID && sy_step(g,120,1,2,&out)==SY_STALE &&
            sy_step(g,122,1,2,&out)==SY_STALE && sy_step(g,UINT64_MAX,1,0,&out)==SY_STALE &&
            !std::memcmp(&out,&t.frame,sizeof(out)),"Rejected input changed output");
    t.reopen();
    t.step(2);
    t.step(3,SY_RESET|SY_START);
    require(t.frame.phase==SY_WAITING && !t.frame.state.routes &&
            t.frame.carts[0].actor==first+12,"Reset did not revoke cart identities");
    c = fresh; c.tick = UINT64_MAX;
    require(sy_restore(&c,&temp,&out)==SY_OK,"Cannot restore final clock tick");
    Game exhausted(temp,sy_close);
    require(sy_step(temp,0,2,0,&out)==SY_STALE,"Wrapped play tick");
    c = fresh; c.tick = UINT64_MAX-2;
    c.first += (UINT64_MAX-SY_CARS-first)/SY_CARS*SY_CARS;
    require(sy_restore(&c,&temp,&out)==SY_OK,"Cannot restore final actor range");
    Game last(temp,sy_close);
    const auto atLimit = out;
    require(sy_step(temp,c.tick+1,2,SY_RESET,&out)==SY_INVALID &&
            !std::memcmp(&out,&atLimit,sizeof(out)) &&
            sy_step(temp,c.tick+1,2,SY_START,&out)==SY_OK && out.state.first==c.first,
            "Actor ID exhaustion corrupted the session");
}

uint64_t exercise(uint32_t speed, uint32_t pattern, bool resume) {
    Trial t(speed,pattern);
    for (uint32_t i=0; i<17; ++i) t.step(1+i%3);
    for (uint32_t turn=0; turn<3; ++turn) {
        for (uint32_t i=1; i<=15*speed; ++i) {
            uint32_t lane = (i+turn)%3+1;
            if (!(i%speed) && i>=2*speed && i<=13*speed) {
                const auto correct = t.reference.target(i/speed-2);
                if (turn==0) lane = correct;
                if (turn==1) lane = correct%3+1;
            }
            t.step(lane,(i==1 || i==speed+1) ? SY_START : 0);
            if (resume && turn==0 && (i==1 || i==speed*2-1 || i==speed*2 || i==speed*4 ||
                                      i==speed*13 || i==speed*15)) t.reopen();
        }
        require(t.frame.phase==SY_COMPLETE && t.frame.delivered==12,"Stuck game");
        if (turn==0) require(t.frame.score==12 && t.frame.matched==4095,"Perfect delivery failed");
        if (turn==1) require(!t.frame.score && !t.frame.matched,"Wrong deliveries credited");
        t.step(3);
    }
    t.step(1,SY_RESET);
    return t.reference.tick;
}

uint64_t randomCommands(uint32_t seed, uint32_t ticks) {
    std::mt19937 rng(seed);
    Trial t(60+rng()%241,rng()%6);
    for (uint32_t i=0; i<ticks; ++i) {
        const auto press = rng()%401 == 0 ? SY_RESET : (rng()%13 == 0 ? SY_START : 0);
        t.step(1+rng()%3,press);
        if (i%7817==7816) t.reopen();
    }
    return t.reference.tick;
}

void parallel() {
    // Deliberately overlap world creation, simulation and checkpoint
    // reconstruction in different sessions, never two writers on one.
    std::atomic_uint64_t count{};
    std::atomic_bool failed{};
    {
        std::vector<std::jthread> jobs;
        for (uint32_t i=0; i<6; ++i) jobs.emplace_back([&,i]{
            try {
                for (uint32_t j=0; j<6; ++j) {
                    count += exercise(60+i,j,false);
                    count += randomCommands(431*i+23*j,8192);
                }
            } catch (...) { failed = true; }
        });
    }
    require(!failed && count>=6*6*8192,"Parallel world mismatch");
    std::cout << "Six concurrent sessions matched " << count << " reference ticks\n";
}
} // namespace

int main(int argc, char** argv) try {
    if (argc==2 && std::string_view(argv[1])=="parallel") { parallel(); return 0; }
    require(argc==1,"Expected no options or parallel");
    invalid();
    uint64_t count{};
    for (uint32_t pattern=0; pattern<6; ++pattern)
        for (const auto speed : {60u,127u,180u,300u}) count += exercise(speed,pattern,true);
    count += randomCommands(914637u,1'048'576);
    std::cout << "Switchyard validated " << count << " ticks, six manifests, checkpoint restore, reset, invalid commands and stale clocks\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "Switchyard: " << e.what() << '\n';
    return 1;
}
