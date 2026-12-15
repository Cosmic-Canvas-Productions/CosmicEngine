#include <Core/Diagnostics.hpp>
#include <Core/WorkBatch.hpp>
#include "AllocationProbe.hpp"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace cosmic;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void expectExhausted(TrackingResource& resource, size_t requested) {
    try {
        auto* p = resource.allocate(requested);
        resource.deallocate(p,requested);
    } catch (const std::bad_alloc&) {
        return;
    }
    throw std::runtime_error("Memory limit ignored");
}

void accounting() {
    TrackingResource budget(128);
    auto* address = budget.allocate(128,64);
    check(reinterpret_cast<uintptr_t>(address)%64 == 0, "Upstream alignment lost");
    expectExhausted(budget,1);
    expectExhausted(budget,std::numeric_limits<size_t>::max());
    const auto full = budget.stats();
    check(full.bytes == 128 && full.allocations == 1 && full.failures == 2, "Failed allocation charged");
    budget.deallocate(address,128,64);
    const auto empty = budget.stats();
    check(empty.peakBytes == 128 && empty.peakAllocations == 1 && !empty.bytes && !empty.allocations,
          "Incorrect memory high water mark or leak");
    TrackingResource unavailable(128,std::pmr::null_memory_resource());
    expectExhausted(unavailable,1);
    check(unavailable.stats().failures == 1 && !unavailable.stats().bytes, "Upstream failure lost");
    try {
        DiagnosticLog log(1,&unavailable);
        throw std::runtime_error("Diagnostic ring ignored exhausted storage");
    } catch (const std::bad_alloc&) {
        check(!unavailable.stats().allocations, "Partial diagnostic log leaked");
    }
}

void history() {
    TrackingResource memory;
    {
        DiagnosticLog log(3,&memory);
        const auto initial = memory.stats();
        log.write(Severity::Info,"app","start");
        const auto first = log.read();
        log.write(Severity::Warning,"clock","late");
        log.write(Severity::Error,"io","missing");
        log.write(Severity::Info,"test",std::string(511,'a')+"\xe2\x82\xac");
        const auto snapshot = log.read();
        check(snapshot.missed == 1 && snapshot.records.size() == 3, "Log gap missing");
        check(snapshot.records[0].sequence == 2 && snapshot.records[1].category() == "io", "Log order lost");
        check(snapshot.records.back().truncated && snapshot.records.back().message().size() == 511,
              "Truncation split a UTF-8 character");
        check(first.records.front().message() == "start", "Overwrote borrowed snapshot");
        check(log.read(3).records.size() == 1 && log.read(4).records.empty(), "Cursor repeated entries");
        check(memory.stats().peakBytes == initial.bytes, "Log storage grew");
    }
    check(!memory.stats().allocations, "Log allocation leaked");
}

void pages() {
    TrackingResource resource;
    DiagnosticLog log(7,&resource);
    std::array<LogRecord,4> chunk;
    auto page = log.readInto(0,chunk);
    check(!page.next && !page.missed && !page.latest && !page.count,"Nonempty log on creation");
    const auto tag = std::string(51,'a');
    const auto longText = std::string(510,'b')+"\xf0\x9f\x8c\x8d";
    for (uint64_t i=1; i<=9; ++i) {
        log.write(Severity::Info,tag,longText,{7,i,UINT64_MAX-i,5,LogPhase::FixedUpdate});
    }
    page = log.readInto(0,{});
    check(page.next==0 && page.missed==2 && page.latest==9 && page.count==0,"Size query consumed data");
    page = log.readInto(0,chunk);
    check(page.next==6 && page.missed==2 && page.latest==9 && page.count==4,"Wrong first page");
    for (size_t j=0; j<page.count; ++j) {
        const auto n = j+3;
        const auto& item = chunk[j];
        check(item.sequence==n && item.source==LogSource{7,n,UINT64_MAX-n,5,LogPhase::FixedUpdate},
              "Lost source or sequence");
        check(item.truncated && item.category().size()==48 && item.message().size()==510,"Broken UTF-8 limit");
    }
    const auto saved = chunk;
    log.write(Severity::Warning,"test","producer clipped",{},true);
    page = log.readInto(page.next,chunk);
    check(page.missed==0 && page.next==10 && page.latest==10 && page.count==4,"Wrapped continuation");
    check(chunk[0].sequence==7 && chunk[1].sequence==8 && chunk[2].sequence==9 &&
          chunk[3].source==LogSource{} && chunk[3].truncated && chunk[3].message()=="producer clipped",
          "Reused stale metadata");
    check(saved[0].sequence==3 && saved[0].message().size()==510,"Read exposed ring storage");
    for (int i=0; i<10; ++i) log.write(Severity::Info,"app","x");
    page = log.readInto(page.next,chunk);
    check(page.next==17 && page.latest==20 && page.missed==3 && page.count==4 && !chunk[0].truncated,
          "Lost overwrite while paging");
    chunk[3] = saved[0];
    page = log.readInto(page.next,chunk);
    check(page.next==20 && page.count==3 && !page.missed && chunk[3].sequence==3,"Wrote beyond returned count");
    page = log.readInto(UINT64_MAX,chunk);
    check(!page.missed && !page.count && page.latest==20 && page.next==UINT64_MAX,"Cursor underflow");

    const auto base = resource.stats();
    const auto calls = allocations.load();
    watching = true;
    uint64_t cursor=20;
    for (uint64_t i=1; i<=65'536; ++i) {
        log.write(Severity::Warning,"perf","tick",{5,i,123,456,LogPhase::FixedUpdate});
        const auto step = log.readInto(cursor,chunk);
        check(step.next==cursor+1 && step.count==1 && step.latest==step.next && !step.missed &&
              chunk[0].source.tick==i && chunk[0].message()=="tick","Incorrect streamed page");
        cursor=step.next;
    }
    watching = false;
    check(allocations.load()==calls && base.totalAllocations==resource.stats().totalAllocations,
          "Fixed-size logging or paging allocated");
}

void workers() {
    WorkBatch pool(4);
    TrackingResource memory;
    DiagnosticLog log(64,&memory);
    const auto base = memory.stats();
    pool.run(20'000,[&](size_t i) {
        std::pmr::vector<size_t> jobs(&memory);
        jobs.resize(16,i);
        log.write(Severity::Info,"worker",std::to_string(jobs.back()),{1,i,4,5,LogPhase::FixedUpdate});
        if (i%32 == 0) {
            std::array<LogRecord,3> page;
            const auto part = log.readInto(0,page);
            check(part.next==part.missed+part.count && part.latest>=part.next,"Page bounds raced a writer");
            for (size_t j=0; j<part.count; ++j)
                check(page[j].sequence==part.missed+j+1 && page[j].message()==std::to_string(page[j].source.tick),
                      "Torn diagnostic");
        }
        if (i%64 == 0) (void)log.read();
    });
    const auto recent = log.read();
    check(recent.missed == 19'936 && recent.records.size() == 64, "Concurrent diagnostics lost");
    for (size_t i = 0; i < recent.records.size(); ++i)
        check(recent.records[i].sequence == recent.missed+i+1, "Concurrent log disorder");
    check(memory.stats().bytes == base.bytes && memory.stats().allocations == base.allocations, "Worker leak");
}
} // namespace

int main() {
    try {
        accounting();
        history();
        pages();
        workers();
        std::cout << "Memory budgets, 65,536 allocation-free log pages and 20,000 concurrent writes passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
