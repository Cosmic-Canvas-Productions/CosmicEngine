#include "FailureJournal.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace cosmic::failure {
#ifdef _WIN32
namespace {
using trace::Kind;
using Clock=std::chrono::steady_clock;
using Tag=char[8];
using Label=char[24];
using ProcessId=LONG;
using Counter=LONG64;
#define COSMIC_JOURNAL_LAYOUT(id,size,entries,categories,extension) \
    constexpr char magic[]=#id, counterMagic[]=#extension; \
    constexpr size_t mappingBytes=size, history=entries, pins=categories;
#define COSMIC_JOURNAL_BEGIN(name) struct name {
#define COSMIC_JOURNAL_FIELD(type,name) type name;
#define COSMIC_JOURNAL_END() };
#include "FailureLayout.inc"
#undef COSMIC_JOURNAL_END
#undef COSMIC_JOURNAL_FIELD
#undef COSMIC_JOURNAL_BEGIN
#undef COSMIC_JOURNAL_LAYOUT

// Only the published process may write. The reader waits for its exit.
struct Page {
    Header header;
    Slot events[history];
    // Double-buffer important observations so a torn last record cannot
    // erase the prior one, even when it left the recent-event window.
    Slot last[pins*2][2];
    Counters counters;
};
static_assert(sizeof(Data)==104 && sizeof(Slot)==112 && offsetof(Page,events)==32);
static_assert(sizeof(Counters)==24 && sizeof(Page)==sizeof(Header)+(history+4*pins)*sizeof(Slot)+sizeof(Counters));
static_assert(sizeof(Page)<=mappingBytes && sizeof(magic)==sizeof(Tag)+1 && sizeof(counterMagic)==sizeof(Tag)+1);

struct Connection {
    Page* page{};
    Clock::time_point start{};
    std::atomic_flag writing{};
    uint64_t serial{};
    uint64_t rendering{};
    std::array<unsigned,pins*2> versions{};
    Connection() noexcept {
        wchar_t token[33]{};
        if (GetEnvironmentVariableW(L"COSMIC_REPORT_TOKEN",token,33)!=32) return;
        for (size_t i=0;i<32;++i)
            if ((token[i]<L'0' || token[i]>L'9') && (token[i]<L'a' || token[i]>L'f')) return;
        wchar_t name[80]=L"Local\\Cosmic.Report.";
        std::copy_n(token,33,name+std::char_traits<wchar_t>::length(name));
        const auto mapping=OpenFileMappingW(FILE_MAP_WRITE,FALSE,name);
        if (!mapping) return;
        auto* candidate=static_cast<Page*>(MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,sizeof(Page)));
        CloseHandle(mapping);
        if (!candidate) return;
        if (std::memcmp(candidate->header.signature,magic,sizeof(Tag))!=0 || candidate->header.capacity!=history ||
            InterlockedCompareExchange(&candidate->header.process,LONG(GetCurrentProcessId()),0)!=0) {
            UnmapViewOfFile(candidate);
            return;
        }
        page=candidate;
        std::memcpy(page->counters.signature,counterMagic,sizeof(Tag));
        start=Clock::now();
        connected.store(true,std::memory_order_release);
    }
    ~Connection() {
        connected.store(false,std::memory_order_release);
        if (page) UnmapViewOfFile(page);
    }
};

Connection& connection() noexcept {
    static Connection state;
    return state;
}

size_t retain(Phase phase,Kind kind) noexcept {
    switch (phase) {
    case Phase::Failed: return 0;
    case Phase::Warning: return 1;
    case Phase::Error: return 2;
    case Phase::Submitted: return 3;
    case Phase::DeviceLost: return 4;
    case Phase::Adapter: return 5;
    case Phase::Driver: return 6;
    case Phase::Retry:
    case Phase::Subframe:
    case Phase::Started: return pins;
    default: break;
    }
    switch (kind) {
    case Kind::Frame: return 7;
    case Kind::Fixed: return 8;
    case Kind::Gameplay: return 9;
    case Kind::GpuFrame: return 10;
    case Kind::Allocation: return 11;
    case Kind::Reserved: return 12;
    case Kind::DriverLocal: return 13;
    case Kind::DriverBudget: return 14;
    case Kind::WorkingSet: return 15;
    case Kind::PrivateCommit: return 16;
    case Kind::AssetBytes: return 17;
    case Kind::UploadBytes: return 18;
    case Kind::AssetPeak: return 19;
    case Kind::LevelActivate: return 20;
    case Kind::Pipeline: return 21;
    case Kind::RendererSetup: return 22;
    case Kind::GraphicsInstall: return 23;
    default: return pins;
    }
}

void publish(Slot& slot,const Data& data) noexcept {
    InterlockedExchange64(&slot.commit,0);
    slot.data=data;
    InterlockedExchange64(&slot.commit,LONG64(data.sequence));
}
} // namespace

void connect() noexcept { (void)connection(); }

void record(Phase phase,Kind kind,trace::Ids ids,uint64_t value,uint64_t duration) noexcept {
    if (!enabled()) return;
    auto& sink=connection();
    auto& page=*sink.page;
    if (kind==Kind::GpuPass) {
        InterlockedIncrement64(&page.counters.skippedGpuPass);
        return;
    }
    if (phase==Phase::ManagedEntry) InterlockedExchange64(&page.counters.managedEntry,1);
    // A worker must never wait for the journal. Make any contention visible.
    if (sink.writing.test_and_set(std::memory_order_acquire)) {
        InterlockedIncrement64(&page.header.skipped);
        return;
    }
    const auto now=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-sink.start).count();
    auto* recorder=trace::current().recorder;
    Data data{++sink.serial,uint64_t(now),recorder ? recorder->session() : 0,ids.frame,ids.tick,ids.world,
              ids.submission,value,duration,phase,GetCurrentThreadId(),{}};
    const auto name=kind==Kind::Count ? std::string_view{"engine"} : trace::name(kind);
    std::copy_n(name.data(),std::min(name.size(),sizeof(data.name)-1),data.name);
    publish(page.events[(data.sequence-1)%history],data);
    const auto pin=retain(phase,kind);
    if (phase==Phase::Submitted) sink.rendering=data.session;
    if (pin<pins) {
        publish(page.last[pin][sink.versions[pin]++%2],data);
        // A separate verification runtime can replay the entire simulation
        // after the last submission. Keep the rendering session identifiable.
        if (sink.rendering && sink.rendering==data.session)
            publish(page.last[pins+pin][sink.versions[pins+pin]++%2],data);
    }
    InterlockedExchange64(&page.header.published,LONG64(data.sequence));
    sink.writing.clear(std::memory_order_release);
}

void signal(Phase phase,uint64_t value,uint64_t submission) noexcept {
    if (!enabled()) return;
    auto ids=trace::current().ids;
    if (submission) ids.submission=submission;
    record(phase,Kind::Count,ids,value);
}
#else
void connect() noexcept {}
void record(Phase,trace::Kind,trace::Ids,uint64_t,uint64_t) noexcept {}
void signal(Phase,uint64_t,uint64_t) noexcept {}
#endif
} // namespace cosmic::failure
