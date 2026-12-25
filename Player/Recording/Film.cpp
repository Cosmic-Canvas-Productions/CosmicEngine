#include "Film.hpp"

#include <Core/Paths.hpp>
#include <Platform/PublishFile.hpp>
#include <SDL3/SDL.h>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <format>
#include <limits>
#include <mutex>
#include <ostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace cosmic::player {
namespace fs=std::filesystem;
namespace {
constexpr uint32_t mostWorkers=4;

struct Sink {
    std::ostream& out;
    std::atomic<uint64_t>& remaining;
    uint64_t written{};
    enum class Error { None, Full, Write } error{};

    // SDL can issue more than one write. A positive short write can otherwise
    // look successful. Reserve bytes across all encoders before touching disk.
    static size_t SDLCALL append(void* context,const void* bytes,size_t count,SDL_IOStatus* status) noexcept {
        auto& self=*static_cast<Sink*>(context);
        auto available=self.remaining.load(std::memory_order_relaxed);
        while (self.error==Error::None) {
            if (count>available) { self.error=Error::Full; break; }
            if (!self.remaining.compare_exchange_weak(available,available-count,std::memory_order_relaxed)) continue;
            try {
                if (count<=size_t(std::numeric_limits<std::streamsize>::max()) &&
                    self.out.write(static_cast<const char*>(bytes),std::streamsize(count))) {
                    self.written+=count;
                    *status=SDL_IO_STATUS_READY;
                    return count;
                }
            } catch (...) {} // No exceptions across the SDL C boundary.
            self.error=Error::Write;
        }
        *status=SDL_IO_STATUS_ERROR;
        return 0;
    }
};

void encode(const fs::path& path,uint32_t w,uint32_t h,uint32_t* pixels,std::atomic<uint64_t>& remaining) {
    using Surface=std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)>;
    Surface surface(SDL_CreateSurfaceFrom(int(w),int(h),SDL_PIXELFORMAT_ARGB8888,pixels,int(w*4)),
                    SDL_DestroySurface);
    if (!surface) throw std::runtime_error(SDL_GetError());
    platform::writeNew(path,[&](std::ostream& file) {
        Sink sink{file,remaining};
        SDL_IOStreamInterface functions;
        SDL_INIT_INTERFACE(&functions);
        functions.write=Sink::append;
        auto* stream=SDL_OpenIO(&functions,&sink);
        if (!stream) throw std::runtime_error(SDL_GetError());
        const bool ok=SDL_SavePNG_IO(surface.get(),stream,true);
        if (sink.error==Sink::Error::Full) throw std::length_error("Film PNG byte limit exceeded");
        if (sink.error!=Sink::Error::None || !sink.written || !file) throw std::runtime_error("Incomplete film PNG");
        if (!ok) throw std::runtime_error(SDL_GetError());
    });
}
} // namespace

void FilmSettings::validate(uint32_t width,uint32_t height,uint32_t frames) const {
    if (!width || !height || width>8192 || height>8192 || !frames || frames>24*60*60*120u ||
        !folder || !*folder || !workers || workers>mostWorkers || !step || step>5 ||
        uint64_t(frames)*step>24*60*60*120u || !imageLimit || imageLimit>(1ull<<40) ||
        pixelLimit>(2ull<<30))
        throw std::invalid_argument("Invalid film settings");
    if (uint64_t(width)*height*4*(workers+1)>pixelLimit)
        throw std::length_error("Film pixel buffers exceed their budget");
}

struct FilmWriter::State {
    struct Slot {
        std::vector<uint32_t> pixels;
        uint32_t ordinal{}; // Nonzero while queued or encoding
        std::thread thread;
    };
    fs::path folder;
    const uint32_t width,height,count,workers;
    const uint64_t limit;
    std::atomic<uint64_t> remaining;
    std::vector<uint32_t> input;
    std::array<Slot,mostWorkers> slots;
    std::mutex gate;
    std::condition_variable changed;
    std::exception_ptr failure;
    bool stopping{};
    uint32_t submitted{},complete{};
    uint64_t waitNs{};

    State(const FilmSettings& s,uint32_t w,uint32_t h,uint32_t frames)
        :folder(pathFromUtf8(s.folder)),width(w),height(h),count(frames),workers(s.workers),
         limit(s.imageLimit),remaining(limit),input(size_t(w)*h) {
        if (!fs::is_directory(fs::symlink_status(folder)))
            throw std::invalid_argument("Expected a local film staging folder");
        for (unsigned i=0;i<workers;++i) slots[i].pixels.resize(input.size());
        try {
            for (unsigned i=0;i<workers;++i) slots[i].thread=std::thread([this,i]{run(slots[i]);});
        } catch (...) { close(); throw; }
    }
    ~State() { close(); }

    void close() {
        {
            std::lock_guard lock(gate);
            stopping=true;
        }
        changed.notify_all();
        for (auto& slot:slots) if (slot.thread.joinable()) slot.thread.join();
    }
    void run(Slot& slot) noexcept {
        try {
            for (;;) {
                uint32_t ordinal;
                {
                    std::unique_lock lock(gate);
                    changed.wait(lock,[&]{return stopping || failure || slot.ordinal;});
                    if (stopping || failure) return;
                    ordinal=slot.ordinal;
                }
                encode(folder/std::format("Frame-{:06}.png",ordinal),width,height,slot.pixels.data(),remaining);
                {
                    std::lock_guard lock(gate);
                    slot.ordinal=0;
                    ++complete;
                }
                changed.notify_all();
            }
        } catch (...) {
            {
                std::lock_guard lock(gate);
                if (!failure) failure=std::current_exception();
            }
            changed.notify_all();
        }
    }

    Slot* idle() {
        for (unsigned i=0;i<workers;++i) if (!slots[i].ordinal) return &slots[i];
        return nullptr;
    }
    void submit(uint64_t ordinal) {
        if (ordinal!=submitted+1 || ordinal>count) throw std::invalid_argument("Out of order film frame");
        std::unique_lock lock(gate);
        if (!idle() && !failure) {
            auto start=std::chrono::steady_clock::now();
            changed.wait(lock,[&]{return failure || idle();});
            waitNs+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                     std::chrono::steady_clock::now()-start).count());
        }
        if (failure) std::rethrow_exception(failure);
        auto& slot=*idle();
        input.swap(slot.pixels);
        slot.ordinal=++submitted;
        lock.unlock();
        changed.notify_all();
    }
    FilmResult finish() {
        if (submitted!=count) throw std::logic_error("Missing film frames");
        std::unique_lock lock(gate);
        changed.wait(lock,[&]{return failure || complete==count;});
        lock.unlock();
        close();
        if (failure) std::rethrow_exception(failure);
        return {limit-remaining.load(),uint64_t(width)*height*4*(workers+1),waitNs,complete};
    }
};

FilmWriter::FilmWriter(const FilmSettings& s,uint32_t w,uint32_t h,uint32_t frames) {
    s.validate(w,h,frames);
    state=std::make_unique<State>(s,w,h,frames);
}
FilmWriter::~FilmWriter()=default;
std::span<uint32_t> FilmWriter::pixels() {
    if (!state || state->submitted>=state->count) throw std::logic_error("No remaining film frames");
    return state->input;
}
void FilmWriter::submit(uint64_t ordinal) {
    if (!state) throw std::logic_error("Film already closed");
    state->submit(ordinal);
}
FilmResult FilmWriter::finish() {
    if (!state) throw std::logic_error("Film already closed");
    auto data=std::move(state);
    return data->finish();
}
} // namespace cosmic::player
