// Compare the actual DLLs through the published C ABI. A change to how
// a game is stored must not change a single frame, even after a transfer.
#include "Switchyard.h"
#include <algorithm>
#include <chrono>
#include <array>
#include <bit>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string_view>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
class Game {
#ifdef _WIN32
    HMODULE library{};
#else
    void* library{};
#endif
    template<class T>
    T load(const char* name) {
#ifdef _WIN32
        auto address=GetProcAddress(library,name);
#else
        auto address=dlsym(library,name);
#endif
        require(address!=nullptr,"Missing game export");
        return std::bit_cast<T>(address);
    }
    SySession* handle{};
    decltype(&sy_open) initial{};
    decltype(&sy_restore) reload{};
    decltype(&sy_step) play{};
    decltype(&sy_close) close{};
public:
    SyFrame frame{};
    Game()=default;
    Game(const Game&)=delete;
    Game& operator=(const Game&)=delete;
    ~Game() {
        if (handle) close(handle);
#ifdef _WIN32
        if (library) FreeLibrary(library);
#else
        if (library) dlclose(library);
#endif
    }
    void bind(const std::filesystem::path& file) {
        require(file.is_absolute(),"Use an absolute library file");
#ifdef _WIN32
        library=LoadLibraryW(file.c_str());
#else
        library=dlopen(file.c_str(),RTLD_NOW|RTLD_LOCAL);
#endif
        require(library!=nullptr,"Could not load game");
        require(load<decltype(&sy_version)>("sy_version")()==SY_VERSION,"Wrong game version");
        initial=load<decltype(initial)>("sy_open");
        reload=load<decltype(reload)>("sy_restore");
        play=load<decltype(play)>("sy_step");
        close=load<decltype(close)>("sy_close");
    }
    void start(uint32_t period,uint32_t pattern) {
        if (handle) close(handle);
        handle=nullptr;
        require(initial(period,pattern,&handle,&frame)==SY_OK && handle,"Startup failed");
    }
    void restore(const SyCheckpoint& state) {
        close(handle);
        handle=nullptr;
        require(reload(&state,&handle,&frame)==SY_OK && handle,"Transfer failed");
    }
    void step(uint32_t gate,uint32_t buttons) {
        require(play(handle,frame.state.tick+1,gate,buttons,&frame)==SY_OK,"Step failed");
    }
};
static_assert(sizeof(SyCheckpoint)==40 && sizeof(SyFrame)==256);

// Bound timer quantization for the smallest games by timing whole blocks.
// Includes the ABI, lane decision, success checks and all reset ticks.
int blocks(std::array<Game,3>& games) {
    using Clock=std::chrono::steady_clock;
    constexpr uint32_t idle=8, moving=900, period=2*idle+moving+1, cycles=16;
    constexpr uint32_t ticks=period*cycles;
    constexpr uint32_t groups=12;
    constexpr std::array names{"Systems","Query","Slots"};
    struct Record { uint32_t group, order, position, game; int64_t ns; };
    std::array<Record,groups*18> data{};
    size_t written{};
    for (auto& game:games) game.start(60,0);
    uint64_t completed{};
    auto runBlock=[](Game& game) {
        const auto start=Clock::now();
        for (uint32_t cycle=0;cycle<cycles;++cycle) {
            for (uint32_t step=0;step<period;++step) {
                uint32_t buttons{};
                if (step==idle) buttons=SY_START;
                if (step==period-1) {
                    require(game.frame.score==12 && game.frame.matched==4095 && game.frame.phase==SY_COMPLETE,
                            "Incorrect batch ledger");
                    buttons=SY_RESET;
                }
                game.step(game.frame.next ? game.frame.next : SY_CENTER,buttons);
            }
        }
        const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();
        require(ns>0,"Invalid clock interval");
        return ns;
    };
    for (uint32_t group=0;group<=groups;++group) {
        std::array<uint32_t,3> order{0,1,2};
        uint32_t rotation{};
        do {
            for (uint32_t i=0;i<order.size();++i) {
                const auto id=order[i];
                auto& game=games[id];
                const auto ns=runBlock(game);
                if (group) data[written++]={group,rotation,i,id,ns};
            }
            completed+=ticks;
            const auto& base=games.front().frame;
            require(base.state.tick==completed && base.phase==SY_WAITING,"Invalid batch clock");
            for (size_t i=1;i<games.size();++i)
                require(!std::memcmp(&base,&games[i].frame,sizeof(base)),"Different game frames after batch");
            ++rotation;
        } while (std::next_permutation(order.begin(),order.end()));
    }
    require(written==data.size(),"Incomplete timing blocks");
    std::cout << "Group,Order,Position,Variant,Ticks,Nanoseconds\n";
    for (auto sample:data) {
        std::cout << sample.group << ',' << sample.order << ',' << sample.position << ',' << names[sample.game]
                  << ',' << ticks << ',' << sample.ns << '\n';
    }
    return 0;
}
} // namespace

int main(int argc,char** argv) try {
    const bool batch=argc==5 && std::string_view(argv[4])=="--batch";
    require(argc==4 || batch,"Expected three game libraries and optional --batch");
    std::array<Game,3> games;
    for (size_t i=0;i<games.size();++i) games[i].bind(argv[i+1]);
    if (batch) return blocks(games);
    uint64_t ticks=0, restores=0, checks=0;
    const auto& base=games.front().frame;
    const auto verify=[&] {
        for (size_t i=1;i<games.size();++i)
            require(std::memcmp(&base,&games[i].frame,sizeof(base))==0,"Different game frames");
        ++checks;
    };
    const auto transfer=[&](size_t direction) {
        const auto initial=base;
        std::array<SyCheckpoint,3> snapshot;
        for (size_t i=0;i<games.size();++i) snapshot[i]=games[i].frame.state;
        for (size_t i=0;i<games.size();++i) {
            games[i].restore(snapshot[(i+direction)%games.size()]);
            require(std::memcmp(&initial,&games[i].frame,sizeof(initial))==0,"Changed state after transfer");
            ++restores;
        }
        verify();
    };
    const auto advance=[&](uint32_t lane,uint32_t buttons) {
        for (auto& game : games) game.step(lane,buttons);
        ++ticks;
        verify();
    };
    uint32_t schedules=0,wrong=0;
    for (uint32_t pattern=0;pattern<6;++pattern) for (uint32_t period=60;period<=300;++period) {
        for (auto& game : games) game.start(period,pattern);
        require(base.state.first>(uint64_t{1}<<53),"An ID was narrowed");
        ++schedules;
        verify();
        advance(SY_DOWN,0);
        const auto miss=schedules%SY_CARS;
        for (uint32_t elapsed=1;elapsed<=period*15;++elapsed) {
            auto lane=base.next ? base.next : SY_CENTER;
            if (elapsed==(miss+2)*period) lane=lane%3+1;
            advance(lane,elapsed==1 ? SY_START : 0);
            if (elapsed==2*period-1 || elapsed==4*period+1) transfer(1);
            if (elapsed==2*period || elapsed==15*period) transfer(2);
        }
        require(base.phase==SY_COMPLETE && base.score==SY_CARS-1 &&
                base.matched==(4095u^(1u<<miss)),"Wrong result");
        wrong|=1u<<miss;
        advance(SY_UP,SY_START);
        advance(SY_CENTER,SY_RESET|SY_START);
        require(base.phase==SY_WAITING && !base.state.elapsed,"Reset did not win");
    }
    require(wrong==4095u,"Did not exercise every failure position");
    std::cout << "Schedules=" << schedules << " ticks=" << ticks << " frames=" << checks
              << " transfers=" << restores << " missMask=" << wrong << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << "Dispatch comparison failed. " << e.what() << '\n';
    return 1;
}
