#include "Switchyard.h"
#include "../../Tests/AllocationProbe.hpp"
#include <flecs.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
constexpr unsigned warm = 4;
constexpr unsigned run = 15*60;
constexpr unsigned wait = 8;
constexpr unsigned cycle = run + 2*wait + 1;
enum Stage : unsigned { idle, flying, crossing, reset, stages };
constexpr std::array labels{"idle","flight","event","reset"};
struct Sample {
    int64_t ns, heap;
    uint64_t cpp, size;
    Stage stage;
};

int64_t flecsCalls() {
    return ecs_os_api_malloc_count + ecs_os_api_realloc_count + ecs_os_api_calloc_count;
}

void profile(unsigned rounds, const char* path) {
    std::vector<Sample> samples((rounds+warm)*cycle);
    SySession* handle{};
    SyFrame frame{};
    failAfter = 0;
    const auto rc = sy_open(60,0,&handle,&frame);
    failAfter = SIZE_MAX;
    if (rc!=SY_FAILED || handle) throw std::runtime_error("Partial world after allocation failure");
    if (sy_open(60,0,&handle,&frame)!=SY_OK) throw std::runtime_error("Startup failed");
    std::unique_ptr<SySession,decltype(&sy_close)> owned(handle,sy_close);
    const auto afterOpen = flecsCalls();
    watching = true;
    for (size_t i=0; i<samples.size(); ++i) {
        const auto n = i%cycle;
        uint32_t buttons{};
        auto stage = idle;
        if (n==cycle-1) {
            if (frame.score!=12 || frame.matched!=4095 || frame.phase!=SY_COMPLETE)
                throw std::runtime_error("Completed game failed");
            buttons=SY_RESET;
            stage=reset;
        } else if (n>=wait && n<wait+run) {
            if (n==wait) buttons=SY_START;
            stage = (n-wait+1)%60 ? flying : crossing;
        }
        const uint32_t gate = frame.next ? frame.next : SY_CENTER;
        const auto before = flecsCalls();
        const auto cpp = allocations.load(std::memory_order_relaxed);
        const auto size = bytes.load(std::memory_order_relaxed);
        const auto a = Clock::now();
        const auto result = sy_step(handle,i+1,gate,buttons,&frame);
        const auto b = Clock::now();
        if (result!=SY_OK || frame.state.tick!=i+1) throw std::runtime_error("Invalid step");
        samples[i]={std::chrono::duration_cast<std::chrono::nanoseconds>(b-a).count(),
                    flecsCalls()-before,allocations.load(std::memory_order_relaxed)-cpp,
                    bytes.load(std::memory_order_relaxed)-size,stage};
    }
    watching = false;

    std::array<std::vector<int64_t>,stages> times;
    int64_t warmHeap{}, heap{};
    uint64_t warmCpp{}, cpp{}, totalBytes{};
    std::ofstream out;
    if (path) {
        out.exceptions(std::ios::badbit|std::ios::failbit);
        out.open(path,std::ios::out|std::ios::noreplace);
        out << "Tick,Round,Measured,Stage,Nanoseconds,FlecsCalls,CppCalls,CppBytes\n";
    }
    for (size_t i=0;i<samples.size();++i) {
        const auto& row=samples[i];
        const bool measured = i>=warm*cycle;
        if (measured) {
            heap+=row.heap;
            cpp+=row.cpp;
            totalBytes+=row.size;
            times[row.stage].push_back(row.ns);
        } else {
            warmHeap+=row.heap;
            warmCpp+=row.cpp;
        }
        if (path) out << (i+1) << ',' << i/cycle << ',' << int(measured) << ',' << labels[row.stage] << ','
                      << row.ns << ',' << row.heap << ',' << row.cpp << ',' << row.size << '\n';
    }
    if (path) out.close();
    if (afterOpen+warmHeap+heap!=flecsCalls()) throw std::runtime_error("Allocation counters lost calls");
    std::cout << "Warm ticks=" << warm*cycle << " Flecs calls=" << warmHeap << " C++ new=" << warmCpp
              << "\nMeasured ticks=" << rounds*cycle << " Flecs calls=" << heap << " C++ new=" << cpp
              << " bytes=" << totalBytes << '\n';
    for (unsigned i=0; i<stages; ++i) {
        auto& v=times[i];
        std::sort(v.begin(),v.end());
        auto n=v.size();
        std::cout << labels[i] << " count=" << n << " ns median=" << (v[(n-1)/2]+v[n/2])*.5
                  << " p99=" << v[(99*n+99)/100-1] << " maximum=" << v.back() << '\n';
    }
    if (warmCpp || warmHeap || cpp || heap) throw std::runtime_error("Allocation after session startup");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc==2 && std::string_view(argv[1])=="--check") profile(16,nullptr);
        else if (argc==3) {
            unsigned rounds{};
            std::string_view text(argv[1]);
            auto last=text.data()+text.size();
            auto result=std::from_chars(text.data(),last,rounds);
            if (result.ec!=std::errc{} || result.ptr!=last || !rounds || rounds>2048)
                throw std::invalid_argument("Supply 1 to 2048 rounds");
            profile(rounds,argv[2]);
        } else throw std::invalid_argument("SwitchyardProbe --check | ROUNDS NEW.csv");
        return 0;
    } catch (const std::exception& e) {
        watching=false;
        std::cerr << "Switchyard probe failed. " << e.what() << '\n';
        return 1;
    }
}
