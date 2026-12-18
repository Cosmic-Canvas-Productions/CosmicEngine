#pragma once
#include <windows.h>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>

namespace job {
constexpr std::uint32_t version=0x31305743; // CW01
constexpr std::uint32_t limit=64*1024*1024;
struct Result {
    std::uint32_t magic,status,bytes,width,height;
};
struct Boundary {
    DWORD readError,writeError,networkError;
};
struct Probe {
    unsigned short port;
    bool fullWait;
    wchar_t canary[1024];
};
struct Stats {
    DWORD phase,error,appContainer,lessPrivileged,capabilities;
    Boundary probe;
    DWORD cleanup,exitCode,strictNetwork;
};
static_assert(sizeof(Stats)==44 && sizeof(Result)==20);

// The broker passes two inherited, bounded sections. There is no filesystem
// request channel, no user environment and no handle to the Studio process.
template<class Callback>
int invoke(int argc,wchar_t** argv,Callback run) {
    if (argc!=5) return 101;
    auto input=reinterpret_cast<HANDLE>(_wcstoui64(argv[1],nullptr,10));
    auto output=reinterpret_cast<HANDLE>(_wcstoui64(argv[2],nullptr,10));
    const auto length=wcstoul(argv[3],nullptr,10),capacity=wcstoul(argv[4],nullptr,10);
    if (!length || !capacity || length>limit || capacity>limit) return 102;
    auto* bytes=static_cast<const std::uint8_t*>(MapViewOfFile(input,FILE_MAP_READ,0,0,length));
    auto* record=static_cast<Result*>(MapViewOfFile(output,FILE_MAP_WRITE,0,0,capacity+sizeof(Result)));
    if (!bytes || !record) return 103;
    *record={version,1,0,0,0};
    auto* data=reinterpret_cast<std::uint8_t*>(record+1);
    const auto status=run(std::span(bytes,length),std::span(data,capacity),*record);
    record->status=status;
    UnmapViewOfFile(bytes);
    UnmapViewOfFile(record);
    return 0;
}
}
