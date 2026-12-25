#pragma once

#include <Audio/Clip.hpp>
#include <limits>
#include <stdexcept>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace cosmic::audio {

// One immutable mapping per published file, shared with every mixer and
// prepared level. The caller retains its read handle through finish(). The
// OS keeps the file object alive after the caller closes or renames it.
class SoundMapping final : public SampleStorage {
public:
    SoundMapping(intptr_t file,uint64_t bytes) {
        if (!bytes || bytes%sizeof(float) || bytes>std::numeric_limits<size_t>::max())
            throw std::invalid_argument("Invalid mapped sound length");
        length=static_cast<size_t>(bytes);
#ifdef _WIN32
        auto handle=reinterpret_cast<HANDLE>(file);
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(handle,&size) || size.QuadPart<0 || uint64_t(size.QuadPart)!=bytes)
            throw std::invalid_argument("Mapped sound bank length changed");
        section=CreateFileMappingW(handle,nullptr,PAGE_READONLY,0,0,nullptr);
        if (!section) throw std::runtime_error("Cannot open sound bank mapping");
#else
        if (file<0 || file>std::numeric_limits<int>::max()) throw std::invalid_argument("Invalid sound file handle");
        const auto fd=static_cast<int>(file);
        struct stat info{};
        if (fstat(fd,&info)!=0 || !S_ISREG(info.st_mode) || info.st_size<0 || uint64_t(info.st_size)!=bytes)
            throw std::invalid_argument("Mapped sound bank length changed");
        section=dup(fd);
        if (section<0) throw std::runtime_error("Cannot open sound bank mapping");
#endif
        start=map();
        if (!start) {
            closeSection();
            throw std::runtime_error("Cannot map audio bank");
        }
#ifdef _WIN32
        // Preserve the opener's no-write sharing contract until the last
        // mixer releases its view. Delete sharing still permits replacement.
        if (!DuplicateHandle(GetCurrentProcess(),handle,GetCurrentProcess(),&reader,0,FALSE,DUPLICATE_SAME_ACCESS)) {
            unmap(start);
            closeSection();
            throw std::runtime_error("Cannot retain audio bank reader");
        }
#endif
    }

    SoundMapping(const SoundMapping&)=delete;
    SoundMapping& operator=(const SoundMapping&)=delete;
    ~SoundMapping() override {
        unmap(start);
        closeSection();
#ifdef _WIN32
        CloseHandle(reader);
#endif
    }

    std::span<const float> view() const noexcept override { return {start,length/sizeof(float)}; }

    // Validation touches every page to check samples and the fingerprint.
    // Drop that view before publication so a long clip does not retain a
    // full working set. All clips address the new view by sample offset.
    void publish() {
        auto playback=map();
        if (!playback) throw std::runtime_error("Cannot map validated audio bank for playback");
        unmap(start);
        start=playback;
        closeSection();
    }

private:
#ifdef _WIN32
    HANDLE section{},reader{};
    const float* map() const noexcept {
        return static_cast<const float*>(MapViewOfFile(section,FILE_MAP_READ,0,0,length));
    }
    static void unmap(const float* address) noexcept { UnmapViewOfFile(address); }
    void closeSection() noexcept {
        if (section) CloseHandle(section);
        section=nullptr;
    }
#else
    int section=-1;
    const float* map() const noexcept {
        void* result=mmap(nullptr,length,PROT_READ,MAP_PRIVATE,section,0);
        return result==MAP_FAILED ? nullptr : static_cast<const float*>(result);
    }
    void unmap(const float* address) const noexcept { munmap(const_cast<float*>(address),length); }
    void closeSection() noexcept {
        if (section>=0) close(section);
        section=-1;
    }
#endif
    size_t length{};
    const float* start{};
};

} // namespace cosmic::audio
