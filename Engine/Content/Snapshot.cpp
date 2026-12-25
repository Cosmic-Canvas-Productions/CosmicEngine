#include "Snapshot.h"
#include "Detail.h"

#include <Platform/FilePath.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#else
#include <cstdio>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace cosmic::content::detail {
namespace {
constexpr size_t chunk=1u<<20, small=16*chunk, heapLimit=256*chunk;
std::atomic_size_t allocated{};

bool reserve(size_t size,size_t limit) {
    auto used=allocated.load(std::memory_order_relaxed);
    while (used<=limit && size<=limit-used)
        if (allocated.compare_exchange_weak(used,used+size,std::memory_order_relaxed)) return true;
    return false;
}

struct Memory {
    size_t size;
    explicit Memory(size_t length) : size(length) {}
    void operator()(const char* address) const noexcept {
        delete[] address;
        allocated.fetch_sub(size,std::memory_order_relaxed);
    }
};

// Write the snapshot before mapping it. A full volume then produces an
// ordinary write error during import rather than a fault on a mapped write.
// No persistent cache entry is created. The OS reclaims even interrupted
// snapshots, including when a load is cancelled halfway through a page.
class Spool final {
#if defined(_WIN32)
    HANDLE file=INVALID_HANDLE_VALUE;
    static std::filesystem::path temporaryName() {
        std::array<unsigned char,16> salt{};
        if (BCryptGenRandom(nullptr,salt.data(),ULONG(salt.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)
            throw std::runtime_error("Cannot name temporary content file");
        std::string name="Cosmic-";
        for (auto v:salt) {
            constexpr char digits[]="0123456789abcdef";
            name+=digits[v>>4];
            name+=digits[v&15];
        }
        return platform::fileIoPath(std::filesystem::temp_directory_path()/(name+".tmp"),true);
    }
#else
    std::FILE* file{};
#endif
public:
    Spool()=default;
    Spool(const Spool&)=delete;
    Spool& operator=(const Spool&)=delete;
    bool open() {
#if defined(_WIN32)
        try {
            const auto path=temporaryName();
            file=CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,CREATE_NEW,
                             FILE_FLAG_DELETE_ON_CLOSE|FILE_FLAG_SEQUENTIAL_SCAN|FILE_ATTRIBUTE_NOT_CONTENT_INDEXED,
                             nullptr);
        } catch (const std::filesystem::filesystem_error&) { return false; }
        return file!=INVALID_HANDLE_VALUE;
#else
        file=std::tmpfile();
        return file!=nullptr;
#endif
    }
    ~Spool() {
#if defined(_WIN32)
        if (file!=INVALID_HANDLE_VALUE) CloseHandle(file);
#else
        if (file) std::fclose(file);
#endif
    }
    void append(const char* part,size_t count) {
#if defined(_WIN32)
        DWORD done{};
        if (WriteFile(file,part,DWORD(count),&done,nullptr) && done==count) return;
#else
        if (std::fwrite(part,1,count,file)==count) return;
#endif
        throw std::runtime_error("Cannot write temporary content. Check the free space in the temporary directory.");
    }
    std::shared_ptr<const char> map(size_t size) {
#if defined(_WIN32)
        // Complete buffered writes before readers fault in pages. A temporary
        // directory may be on a virtualized or redirected filesystem.
        if (!FlushFileBuffers(file))
            throw std::runtime_error("Cannot flush temporary content to disk");
        HANDLE mapping=CreateFileMappingW(file,nullptr,PAGE_READONLY,0,0,nullptr);
        if (mapping) {
            auto* p=static_cast<const char*>(MapViewOfFile(mapping,FILE_MAP_READ,0,0,size));
            CloseHandle(mapping);
            if (p) {
                // Keep the delete-on-close handle alive for the lifetime of
                // the view, including reads of pages evicted under pressure.
                const auto keep=file;
                file=INVALID_HANDLE_VALUE;
                return {p,[keep](const char* start){
                    UnmapViewOfFile(start);
                    CloseHandle(keep);
                }};
            }
        }
#else
        if (!std::fflush(file)) {
            void* p=mmap(nullptr,size,PROT_READ,MAP_PRIVATE,fileno(file),0);
            if (p!=MAP_FAILED)
                return {static_cast<const char*>(p),[size](const char* start){ munmap(const_cast<char*>(start),size); }};
        }
#endif
        throw std::runtime_error("Cannot map temporary content for reading");
    }
};
} // namespace

void Snapshot::capture(size_t size,const Read& read,std::stop_token stop) {
    if (!size || value) throw std::logic_error("Invalid source snapshot");
    checkStop(stop);
    Hasher received;
    auto fill=[&](char* memory,Spool* spool) {
        size_t used{};
        while (used<size) {
            checkStop(stop);
            const size_t count=std::min(chunk,size-used);
            auto* next=spool ? memory : memory+used;
            read(next,count);
            checkStop(stop);
            received.raw(next,count);
            if (spool) spool->append(next,count);
            used+=count;
        }
    };
    if (size>small || !reserve(size,heapLimit)) {
        Spool spool;
        if (spool.open()) {
            auto buffer=std::make_unique_for_overwrite<char[]>(std::min(chunk,size));
            fill(buffer.get(),&spool);
            checkStop(stop);
            auto view=spool.map(size);
            // A successful stream checksum alone cannot verify the
            // subsequent mapped view. This applies equally to editable
            // files, embedded buffers and both packed image layouts.
            Hasher copied;
            for (size_t offset=0;offset<size;offset+=chunk) {
                checkStop(stop);
                copied.raw(view.get()+offset,std::min(chunk,size-offset));
            }
            const auto digest=received.finish();
            if (copied.finish()!=digest)
                throw std::runtime_error("Temporary content snapshot does not match input");
            checkStop(stop);
            identity=digest;
            value=std::move(view);
            onDisk=true;
            length=size;
            return;
        }
        // Some players explicitly disable temporary writes. Continue to
        // serve ordinary scenes with bounded memory-only snapshots there.
        if (!reserve(size,2ull<<30)) throw std::runtime_error(
            "Temporary content storage unavailable and memory-only snapshot allowance exhausted");
    }
    char* data{};
    try { data=new char[size]; }
    catch (...) {
        allocated.fetch_sub(size,std::memory_order_relaxed);
        throw;
    }
    std::shared_ptr<char> memory(data,Memory(size));
    fill(memory.get(),nullptr);
    const auto digest=received.finish();
    checkStop(stop);
    identity=digest;
    value=std::move(memory);
    length=size;
}
} // namespace cosmic::content::detail
