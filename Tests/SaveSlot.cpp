#include <Storage/SaveSlot.hpp>
#include <Storage/LocalFiles.h>
#include "AllocationProbe.hpp"

#include <algorithm>
#include <array>
#include <barrier>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {
namespace fs=std::filesystem;
using namespace cosmic::storage;
using B=std::byte;
using Data=std::vector<B>;
constexpr GameId game{B{0xf0},B{0x30},B{0x42},B{0x14},B{0x11},B{0xff},B{0x40},B{0xb3},
                      B{0xba},B{0x64},B{0xb3},B{0x2a},B{0x06},B{0x9f},B{0x34},B{0xdc}};
constexpr GameId other{B{0x54},B{0x01}};

void check(bool pass,const char* why) {
    if (!pass) throw std::runtime_error(why);
}
void expect(SlotFailure expected,auto action) {
    try { action(); }
    catch (const SlotError& e) {
        if (e.reason()!=expected) throw;
        return;
    }
    throw std::runtime_error("Missing slot error");
}

Data save(uint32_t slot,uint64_t serial,uint64_t tick=0,GameId id=game,size_t length=512) {
    Data data(saveBytes(2,length+8));
    SaveWriter writer(data,{id,serial,tick,slot},2);
    writer.record({3,0},4,8,[&](BinaryOutput& out){out.put(serial);});
    writer.record({7,UINT64_MAX},1,length,[&](BinaryOutput& out){
        for (size_t i=0;i<length;++i) out.put(uint8_t(i*17+tick));
    });
    writer.finish();
    return data;
}

fs::path location(const SaveSlot& slot,uint64_t serial) {
    constexpr auto letters="0123456789abcdef";
    std::string name="save-0000000000000000.csave";
    for (size_t i=21;i>5;serial>>=4) name[--i]=letters[serial&15];
    return slot.directory()/name;
}

void inject(const fs::path& path,Bytes bytesIn) {
    std::ofstream out(path,std::ios::binary|std::ios::trunc);
    check(bool(out),"Fixture open");
    if (!bytesIn.empty()) out.write(reinterpret_cast<const char*>(bytesIn.data()),std::streamsize(bytesIn.size()));
    out.close();
    check(bool(out),"Fixture write");
}

void unchanged(const SaveSlot& slot,SlotRevision expected,const Data& exact) {
    auto copy=slot.read();
    check(copy.revision()==expected && std::ranges::equal(copy.bytes(),exact),"Save data changed");
}

size_t generations(const SaveSlot& slot) {
    size_t count{};
    for (const auto& entry:fs::directory_iterator(slot.directory()))
        count+=entry.path().extension()==".csave";
    return count;
}

void rotation(const fs::path& root) {
    const SaveSlot slot(root,game,12);
    check(!slot.read() && !fs::exists(slot.directory()),"Empty slot read created a directory");
    const auto first=save(12,1,UINT64_MAX);
    const auto old=slot.commit({},first);
    check(old.revision.latest==1 && old.revision.selected==1 && old.revision.digest==SaveView(first).digest()
          && !old.cleanupPending && !old.syncPending,"First receipt");
    auto held=slot.read();
    check(held && held.revision()==old.revision,"Load failed");
    expect(SlotFailure::stale,[&]{ (void)slot.commit({},first); });
    const auto second=save(12,2,17,game,(2u<<20)+231);
    auto forged=old.revision;
    forged.digest[1]^=B{1};
    expect(SlotFailure::stale,[&]{ (void)slot.commit(forged,second); });
    forged=old.revision;
    forged.selected=0;
    expect(SlotFailure::stale,[&]{ (void)slot.commit(forged,second); });
    expect(SlotFailure::incompatible,[&]{ (void)slot.commit(old.revision,first); });
    expect(SlotFailure::incompatible,[&]{ (void)slot.commit(old.revision,save(13,2)); });
    expect(SlotFailure::incompatible,[&]{ (void)slot.commit(old.revision,save(12,2,0,other)); });
    auto damaged=first;
    damaged.back()^=B{1};
    bool refused{};
    try { (void)slot.commit(old.revision,damaged); }
    catch (const std::invalid_argument&) { refused=true; }
    check(refused,"Invalid source was saved");
    unchanged(slot,old.revision,first);
    const auto next=slot.commit(old.revision,second);
    check(!next.cleanupPending && generations(slot)==2,"Backup missing");
    expect(SlotFailure::stale,[&]{ (void)slot.commit(old.revision,second); });
    unchanged(slot,next.revision,second);
    expect(SlotFailure::limit,[&]{ (void)SaveSlot(root,game,12,{1}).read(); });
    expect(SlotFailure::limit,[&]{ (void)SaveSlot(root,game,12,{2,1024}).read(); });
    const SaveSlot alternate(root,other,12);
    check(!alternate.read(),"Cross-game read");
    const auto foreign=save(12,1,31,other);
    const auto receipt=alternate.commit({},foreign);
    SlotRevision stamp=next.revision;
    for (uint32_t i=3;i<21;++i) {
        const auto image=save(12,i,i*17);
        const auto committed=slot.commit(stamp,image);
        stamp=committed.revision;
        check(!committed.cleanupPending && !committed.syncPending && !stamp.recovered() &&
              generations(slot)==2 && fs::exists(location(slot,i-1)) && !fs::exists(location(slot,i-2)),
              "Incorrect cleanup");
        unchanged(slot,stamp,image);
    }
    unchanged(alternate,receipt.revision,foreign);
    check(std::ranges::equal(held.bytes(),first),"Pinned copy changed after rotation");
    expect(SlotFailure::limit,[]{ (void)SlotRevision{UINT64_MAX}.next(); });
}

void recovery(const fs::path& root) {
    const SaveSlot slot(root,game,27);
    const auto first=save(27,1),second=save(27,2);
    const auto before=slot.commit({},first);
    const auto after=slot.commit(before.revision,second);
    const auto path=location(slot,2);
    for (size_t length:{size_t(0),size_t(1),size_t(63),size_t(220),second.size()-1}) {
        inject(path,Bytes(second).first(length));
        const auto loaded=slot.read();
        check(loaded.revision().recovered() && loaded.revision().selected==1 && loaded.revision().next()==3 &&
              std::ranges::equal(loaded.bytes(),first),"Truncated generation did not fall back");
    }
    auto broken=second;
    broken[41]^=B{8};
    inject(path,broken);
    const auto recovered=slot.read().revision();
    const auto third=save(27,3);
    expect(SlotFailure::stale,[&]{ (void)slot.commit(after.revision,third); });
    inject(path,second);
    expect(SlotFailure::stale,[&]{ (void)slot.commit(recovered,third); });
    inject(path,broken);
    inject(location(slot,1),{});
    expect(SlotFailure::corrupt,[&]{ (void)slot.read(); });
    expect(SlotFailure::corrupt,[&]{ (void)slot.commit(recovered,third); });
    inject(location(slot,1),first);
    const auto result=slot.commit(recovered,third);
    check(result.cleanupPending && result.revision.selected==3 && !result.revision.recovered() &&
          generations(slot)==3 && fs::exists(location(slot,1)),"Recovery overwrote a file");
    unchanged(slot,result.revision,third);
    const auto newest=slot.commit(result.revision,save(27,4));
    check(newest.cleanupPending && generations(slot)==3 && !fs::exists(location(slot,1)) &&
          fs::exists(location(slot,2)) && fs::exists(location(slot,3)),"Recovery retention failed");
    std::ifstream in(path,std::ios::binary);
    Data exact(broken.size());
    check(in.read(reinterpret_cast<char*>(exact.data()),std::streamsize(exact.size())) &&
          exact==broken,"Damaged file was overwritten");
}

void compatibility(const fs::path& root) {
    const SaveSlot slot(root,game,36);
    const auto current=slot.commit({},save(36,1)).revision;
    const auto path=location(slot,2);
    auto future=save(36,2);
    future[8]=B{2};
    for (const auto& data:{save(36,2,0,other),save(37,2),save(36,4),future}) {
        inject(path,data);
        expect(SlotFailure::incompatible,[&]{ (void)slot.read(); });
        expect(SlotFailure::incompatible,[&]{ (void)slot.commit({2,1,current.digest},save(36,3)); });
        check(fs::file_size(path)==data.size(),"Foreign file changed");
    }
    inject(path,save(36,2));
    const auto second=slot.read().revision();
    inject(location(slot,1),save(36,1,0,other));
    expect(SlotFailure::incompatible,[&]{ (void)slot.commit(second,save(36,3)); });
    inject(slot.directory()/"save-not-a-number.csave",save(36,1));
    expect(SlotFailure::layout,[&]{ (void)slot.read(); });

    const SaveSlot full(root,game,37);
    (void)full.commit({},save(37,1));
    for (uint32_t i=2;i<=16;++i) inject(location(full,i),save(37,i));
    const auto newest=full.read().revision();
    expect(SlotFailure::limit,[&]{ (void)full.commit(newest,save(37,17)); });
    inject(location(full,17),save(37,17));
    expect(SlotFailure::limit,[&]{ (void)full.read(); });
    const SaveSlot large(root,game,38);
    (void)large.commit({},save(38,1));
    inject(location(large,UINT64_MAX),save(38,UINT64_MAX));
    check(large.read().revision().selected==UINT64_MAX,"Save serial narrowed");
}

void contention(const fs::path& root) {
    const SaveSlot slot(root,game,45);
    const auto first=save(45,1);
    const auto stamp=slot.commit({},first).revision;
    const auto second=save(45,2);
    std::stop_source source;
    source.request_stop();
    expect(SlotFailure::cancelled,[&]{ (void)slot.read(source.get_token()); });
    expect(SlotFailure::cancelled,[&]{ (void)slot.commit(stamp,second,source.get_token()); });
    {
        local::File held(slot.directory()/"slot.lock",local::Access::lease);
        expect(SlotFailure::busy,[&]{ (void)slot.read(); });
        expect(SlotFailure::busy,[&]{ (void)slot.commit(stamp,second); });
        // A different slot can make progress under this lease.
        (void)SaveSlot(root,game,46).commit({},save(46,1));
    }
    {
        local::Pending abandoned(slot.directory());
        expect(SlotFailure::cancelled,[&]{ abandoned.write(second,source.get_token()); });
    }
    {
        local::Pending collision(slot.directory());
        collision.write(second,{});
        SlotCommit result;
        bool failed{};
        try { collision.publish(location(slot,1),result); }
        catch (const std::system_error&) { failed=true; }
        check(failed,"Replaced a generation in a publication race");
    }
    unchanged(slot,stamp,first);
    constexpr size_t writers=12;
    std::barrier gate(writers);
    std::array<int,writers> status{};
    {
        std::array<std::jthread,writers> workers;
        for (size_t i=0;i<writers;++i) workers[i]=std::jthread([&,i]{
            const auto candidate=save(45,2,i);
            gate.arrive_and_wait();
            try {
                (void)slot.commit(stamp,candidate);
                status[i]=1;
            } catch (const SlotError& e) {
                if (e.reason()==SlotFailure::stale || e.reason()==SlotFailure::busy) status[i]=2;
            } catch (...) {}
        });
    }
    check(std::ranges::count(status,1)==1 && std::ranges::count(status,2)==writers-1,"Lost update");
    const auto loaded=slot.read();
    const auto winner=std::ranges::find(status,1)-status.begin();
    check(std::ranges::equal(loaded.bytes(),save(45,2,uint64_t(winner))),"The winning file changed");
}

size_t allocationFaults(const fs::path& root) {
    const SaveSlot slot(root,game,54);
    const auto first=save(54,1);
    const auto second=save(54,2);
    const auto third=save(54,3);
    const auto stamp=slot.commit(slot.commit({},first).revision,second).revision;
    for (size_t attempt=0;attempt<2048;++attempt) {
        try {
            failAfter=attempt;
            const auto result=slot.commit(stamp,third);
            failAfter=SIZE_MAX;
            unchanged(slot,result.revision,third);
            check(generations(slot)==2 && attempt>1,"Allocation injection did not run");
            return attempt;
        } catch (const std::bad_alloc&) {
            failAfter=SIZE_MAX;
            unchanged(slot,stamp,second);
            check(generations(slot)==2 && fs::exists(location(slot,1)) &&
                  std::distance(fs::directory_iterator(slot.directory()),fs::directory_iterator{})==3,
                  "Partial save or staging file survived an allocation failure");
        } catch (...) {
            failAfter=SIZE_MAX;
            throw;
        }
    }
    throw std::runtime_error("No successful save after allocation failures");
}

// The CTest driver starts a fresh process for each transition. Use _Exit
// to skip destructors at each boundary, including the live file lease.
void interrupt(std::string_view action,const fs::path& root) {
    const SaveSlot slot(root,game,61);
    const auto first=save(61,1);
    const auto second=save(61,2);
    const auto third=save(61,3);
    if (action=="init") {
        const auto initial=slot.commit({},first);
        (void)slot.commit(initial.revision,second);
        return;
    }
    const auto loaded=slot.read();
    if (action=="recover") {
        check(generations(slot)==3 && std::ranges::equal(loaded.bytes(),third),"Lost the published generation");
        const auto final=slot.commit(loaded.revision(),save(61,4));
        check(!final.cleanupPending && generations(slot)==2 && fs::exists(location(slot,3)) &&
              fs::exists(location(slot,4)),"Failed to clean up old files after restarting");
        return;
    }
    check(std::ranges::equal(loaded.bytes(),second),"Uncommitted file replaced the valid save");
    local::File held(slot.directory()/"slot.lock",local::Access::lease);
    if (action=="partial") {
        local::File partial(slot.directory()/".pending-short",local::Access::create);
        partial.write(Bytes(third).first(63),{});
        std::_Exit(75);
    }
    local::Pending staged(slot.directory());
    staged.write(third,{});
    if (action=="flushed") std::_Exit(75);
    check(action=="published","Unknown interruption point");
    SlotCommit result;
    staged.publish(location(slot,3),result);
    std::_Exit(75);
}
} // namespace

int main(int argc,char** argv) try {
    if (argc==3) {
        interrupt(argv[1],fs::current_path()/argv[2]);
        return 0;
    }
    check(argc==1,"Unexpected command line");
    const auto root=fs::current_path()/("slot-test-"+std::to_string(std::random_device{}()));
    check(fs::create_directory(root),"Expected a new fixture directory");
    const auto saves=root/u8"Δοκιμή あり";
    check(fs::create_directory(saves),"Unicode save directory");
    rotation(saves);
    recovery(saves);
    compatibility(saves);
    contention(saves);
    const auto failures=allocationFaults(saves);
    check(root.parent_path()==fs::current_path() && root.filename().string().starts_with("slot-test-"),
          "Unexpected fixture directory");
    fs::remove_all(root);
    std::cout<<"Save history, recovery, foreign data, stale writes, cancellation, 12 writers and "
             <<failures<<" allocation failures passed\n";
    return 0;
} catch (const std::exception& e) {
    failAfter=SIZE_MAX;
    std::cerr<<e.what()<<'\n';
    return 1;
}
