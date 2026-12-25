#include <Storage/SaveArchive.hpp>
#include "AllocationProbe.hpp"
#include <blake3.h>

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace cosmic::storage;
using B=std::byte;
constexpr auto info=SaveInfo{{B{0x12},B{0x34},B{0x56},B{0x78},B{0x9a},B{0xbc},B{0xde},B{0xf0},
                              B{0xff},B{0xee},B{0xdd},B{0xcc},B{0xbb},B{0xaa},B{0x99},B{0x88}},
                             0x1122334455667788ull,UINT64_MAX,0x76543210};
static_assert(!Scalar<bool> && !Scalar<SaveInfo> && !Scalar<int*>);
static_assert(!std::is_constructible_v<SaveView,std::vector<B>&&>);
static_assert(GameSaveKeys::level==SaveKey{1,0} && GameSaveKeys::sound==SaveKey{4294967297ull,0});
static_assert(GameSaveKeys::levelMemory==SaveKey{4294967298ull,0} && !GameSaveKeys::isValue(GameSaveKeys::levelMemory));
static_assert(GameSaveKeys::levelMemoryVersion==2);
static_assert(!GameSaveKeys::value(0) && GameSaveKeys::value(1)==SaveKey{2,0});
static_assert(GameSaveKeys::value(UINT32_MAX)==SaveKey{4294967296ull,0});
static_assert(GameSaveKeys::isValue(*GameSaveKeys::value(UINT32_MAX)) &&
              !GameSaveKeys::isValue(GameSaveKeys::level) && !GameSaveKeys::isValue(GameSaveKeys::sound) &&
              GameSaveKeys::isComponent({GameSaveKeys::sound.type,12}));

void check(bool good,const char* why) {
    if (!good) throw std::runtime_error(why);
}
void reject(auto operation) {
    try { operation(); }
    catch (const std::logic_error&) { return; }
    throw std::runtime_error("Invalid save operation succeeded");
}

void reseal(Buffer record) {
    blake3_hasher h;
    blake3_hasher_init(&h);
    blake3_hasher_update(&h,record.data(),record.size()-32);
    blake3_hasher_finalize(&h,reinterpret_cast<uint8_t*>(record.data()+record.size()-32),32);
}

void scalars() {
    std::array<B,39> bytesOut{};
    BinaryOutput out(Buffer(bytesOut).subspan(1));
    out.put(uint8_t{0x89});
    out.put(int8_t{-1});
    out.put(uint16_t{0xfedc});
    out.put(int32_t{INT16_MIN});
    out.put(int16_t{-2});
    out.put(int64_t{-123456});
    out.put(uint64_t{0xfedcba9876543210ull});
    out.put(-0.f);
    out.put(1.25);
    out.requireEnd();
    reject([&]{out.put(uint8_t{0});});
    check(bytesOut[0]==B{} && bytesOut[1]==B{0x89} && bytesOut[2]==B{0xff} &&
          bytesOut[3]==B{0xdc} && bytesOut[4]==B{0xfe} && bytesOut[30]==B{0x80},
          "Wrong byte order");
    BinaryInput in(Bytes(bytesOut).subspan(1));
    reject([&]{(void)in.take(SIZE_MAX);});
    check(in.get<uint8_t>()==0x89 && in.get<int8_t>()==-1 && in.get<uint16_t>()==0xfedc &&
          in.get<int32_t>()==INT16_MIN && in.get<int16_t>()==-2 && in.get<int64_t>()==-123456 &&
          in.get<uint64_t>()==0xfedcba9876543210ull && std::bit_cast<uint32_t>(in.get<float>())==0x80000000u &&
          in.get<double>()==1.25,"Binary scalar round trip");
    in.requireEnd();
    reject([&]{(void)in.get<float>();});
    constexpr std::string_view value="Orbit \xce\x94 \xf0\x9f\x8e\xae";
    std::array<B,value.size()+8> buffer{};
    BinaryOutput text(buffer);
    reject([&]{text.text(value,uint32_t(value.size()-1));});
    reject([&]{text.text(std::string_view("x\0y",3),3);});
    reject([&]{text.text("\xc0\x80",2);});
    check(text.remaining()==buffer.size(),"Rejected text consumed output");
    text.text(value,uint32_t(value.size()));
    text.text("",0);
    text.requireEnd();
    BinaryInput read(buffer);
    reject([&]{(void)read.text(3);});
    check(read.remaining()==buffer.size() && read.text(100)==value && read.text(0).empty(),"UTF-8 round trip");
    read.requireEnd();
    buffer[5]=B{};
    BinaryInput bad(buffer);
    reject([&]{(void)bad.text(99);});
    check(bad.remaining()==buffer.size(),"Invalid text consumed input");
    buffer[0]=B{0xf0};
    reject([&]{(void)bad.text(256);});
}

std::vector<B> sample() {
    std::vector<B> file(saveBytes(3,10),B{0xa5});
    SaveWriter writer(file,info,3);
    // This native-only schema deliberately uses a different global record.
    // A managed game would require GameSaveKeys::levelVersion and levelBytes.
    writer.record({1,0},2,6,[](BinaryOutput& body) {
        body.put(uint16_t{0x5678});
        body.put(1.f);
    });
    writer.append({{1,1},1,{}});
    const std::array payload{B{0x42},B{0x41},B{0x44},B{}};
    writer.append({{UINT64_MAX,UINT64_MAX},UINT32_MAX,payload});
    const auto sum=writer.finish();
    SaveView view(file);
    check(view.info()==info && view.digest()==sum && view.size()==3,"Missing metadata");
    check(!view.find({}) && !view.find({1,2}) && !view.find({UINT64_MAX,1}),"False lookup");
    reject([&]{(void)view.at(3);});
    const auto first=view.at(0),last=*view.find({UINT64_MAX,UINT64_MAX});
    check(first.version==2 && first.key==SaveKey{1,0} && first.payload.size()==6 &&
          first.payload.data()==file.data()+160 && view.at(1).payload.empty() &&
          last.payload.data()==file.data()+166 && std::ranges::equal(last.payload,payload),"Bad directory offsets");
    const auto* p=file.data();
    check(file.size()==202 && std::memcmp(p,"COSMSAVE",8)==0 && p[8]==B{1} && p[12]==B{3} &&
          p[16]==B{0x12} && p[31]==B{0x88} && p[32]==B{0x88} && p[39]==B{0x11} && p[40]==B{0xff} &&
          p[48]==B{0x10} && p[51]==B{0x76} && p[56]==B{202} && p[88]==B{160} &&
          p[160]==B{0x78} && p[161]==B{0x56} && p[164]==B{0x80} && p[165]==B{0x3f},"Noncanonical bytes");
    return file;
}

void limits() {
    check(saveBytes(0,0)==96 && saveBytes(1,SaveLimits::maxBytes-128)==SaveLimits::maxBytes,
          "Unexpected storage budget");
    reject([]{(void)saveBytes(1,SIZE_MAX);});
    reject([]{(void)saveBytes(UINT32_MAX,0);});
    reject([]{(void)saveBytes(SaveLimits::maxRecords+1,0,{UINT32_MAX,SIZE_MAX});});
    reject([]{(void)saveBytes(0,SaveLimits::maxBytes,{0,SIZE_MAX});});
    reject([]{(void)saveBytes(0,0,{0,95});});
    std::array<B,96> empty{};
    reject([&]{SaveWriter bad(empty,SaveInfo{},0);});
    reject([&]{SaveWriter bad(empty,{info.game,0,1,1},0);});
    reject([&]{SaveWriter bad(empty,{{},42,1,1},0);});
    reject([&]{SaveWriter bad(empty,info,1);});
    SaveWriter writer(empty,info,0,{0,96});
    const auto sum=writer.finish();
    check(SaveView(empty,{0,96}).digest()==sum && !SaveView(empty).size(),"Empty archive");
    reject([&]{(void)writer.finish();});
    reject([&]{writer.append({{1,1},1,{}});});
    auto file=sample();
    reject([&]{(void)SaveView(file,{2,file.size()});});
    reject([&]{(void)SaveView(file,{3,file.size()-1});});
    reject([&]{SaveWriter bad(file,info,3,{3,file.size()-1});});
}

void incomplete() {
    auto file=sample();
    SaveWriter writer(file,info,3);
    reject([&]{(void)SaveView(file);});
    reject([&]{(void)writer.finish();});
    for (SaveRecord bad : {SaveRecord{{0,1},1,{}},SaveRecord{{1,0},0,{}}}) reject([&]{writer.append(bad);});
    reject([&]{writer.record({1,0},1,SIZE_MAX,[](BinaryOutput&){});});
    reject([&]{writer.record({1,0},1,4,[](BinaryOutput&){});});
    reject([&]{writer.record({1,0},1,4,[](BinaryOutput& out){out.put(uint64_t{2});});});
    reject([&]{writer.record({1,0},1,4,[&](BinaryOutput&){writer.append({{2,0},1,{}});});});
    reject([&]{writer.record({1,0},1,4,[&](BinaryOutput&){(void)writer.finish();});});
    reject([&]{writer.record({1,0},1,4,[](BinaryOutput& out){out.put(2.f);throw std::invalid_argument("example");});});
    writer.record({1,0},2,6,[](BinaryOutput& out){out.put(uint16_t{0x5678});out.put(1.f);});
    reject([&]{writer.append({{1,0},1,{}});});
    writer.append({{1,1},1,{}});
    reject([&]{writer.append({{1,0},2,{}});});
    const std::array payload{B{0x42},B{0x41},B{0x44},B{}};
    writer.append({{UINT64_MAX,UINT64_MAX},UINT32_MAX,payload});
    writer.finish();
    check(file==sample(),"Retry did not produce identical bytes");
    SaveWriter partial(file,info,1);
    partial.append({{1,1},1,{}});
    reject([&]{(void)partial.finish();});
}

void corruption() {
    const auto original=sample();
    for (size_t i=0;i<original.size();++i)
        reject([&]{(void)SaveView(Bytes(original).first(i));});
    auto file=original;
    for (auto& value : file) {
        for (int bit=0;bit<8;++bit) {
            value^=B(1u<<bit);
            reject([&]{(void)SaveView(file);});
            value^=B(1u<<bit);
        }
    }
    const auto invalid=[&](auto change) {
        file=original;
        change(file.data());
        reseal(file);
        reject([&]{(void)SaveView(file);});
    };
    invalid([](B* p){p[8]=B{2};});
    invalid([](B* p){std::memset(p+12,0xff,4);});
    invalid([](B* p){std::memset(p+16,0,16);});
    invalid([](B* p){std::memset(p+32,0,8);});
    invalid([](B* p){p[52]=B{1};});
    invalid([](B* p){p[56]=B{201};});
    invalid([](B* p){p[64]=B{};});
    invalid([](B* p){p[80]=B{};});
    invalid([](B* p){std::memset(p+84,0xff,4);});
    invalid([](B* p){std::memset(p+88,0xff,8);});
    invalid([](B* p){p[104]=B{};});
    invalid([](B* p){p[64]=B{3};});
    invalid([](B* p){p[120]=B{165};});
    invalid([](B* p){p[120]=B{167};});
    invalid([](B* p){p[148]=B{3};});
    file=original;
    file.push_back(B{});
    reject([&]{(void)SaveView(file);});
}

void many() {
    constexpr uint32_t count=65537;
    std::vector<B> file(saveBytes(count,8*count)+2,B{0x55});
    const auto part=Buffer(file).subspan(1,file.size()-2);
    const auto before=allocations.load();
    watching=true;
    SaveWriter batch(part,info,count);
    for (uint32_t i=0;i<count;++i)
        batch.record({43,i},1,8,[&](BinaryOutput& out){out.put(UINT64_MAX-i);});
    (void)batch.finish();
    SaveView view(part);
    for (uint32_t i=count;i-->0;) {
        const auto row=view.find({43,i});
        check(row && row->version==1 && BinaryInput(row->payload).get<uint64_t>()==UINT64_MAX-i,
              "Random access to saved actor failed");
    }
    watching=false;
    check(allocations.load()==before && file.front()==B{0x55} && file.back()==B{0x55},
          "Archive processing allocated or exceeded its output span");
}
} // namespace

int main() try {
    scalars();
    limits();
    incomplete();
    corruption();
    many();
    std::cout<<"Archive round trips, limits, retries, 202 truncations, 1616 bit flips, "
                "15 invalid directories or headers and 65537 records without heap allocation passed\n";
    return 0;
} catch (const std::exception& e) {
    watching=false;
    std::cerr<<e.what()<<'\n';
    return 1;
}
