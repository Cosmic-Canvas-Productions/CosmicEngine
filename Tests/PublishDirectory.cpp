#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <Platform/PublishFile.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <thread>

namespace {
namespace fs=std::filesystem;
using cosmic::platform::publishNewDirectory;

void check(bool valid,const char* message) {
    if (!valid) throw std::runtime_error(message);
}

struct Fixture {
    fs::path root=fs::temp_directory_path()/("Cosmic publication "+std::to_string(std::random_device{}()));
    fs::path staged=root/L"Staging",child=staged/L"Artwork",dest=root/L"Project";
    Fixture() {
        check(fs::create_directory(root) && fs::create_directory(staged),"Cannot create publication inputs");
        cosmic::platform::writeNew(child,"source");
    }
    ~Fixture() {
        std::error_code ignored;
        fs::remove_all(root,ignored);
    }
    void rejected() const {
        try { publishNewDirectory(staged,dest); }
        catch (const fs::filesystem_error&) {
            check(fs::is_regular_file(child) && !fs::exists(dest/L"Artwork"),"Failed publication changed files");
            return;
        }
        throw std::runtime_error("Published through a lock or replaced an existing destination");
    }
};

// A reader that permits further reads and writes but not DELETE access
// models indexers scanning an import immediately after it was written.
struct Reader {
    HANDLE handle;
    explicit Reader(const fs::path& path) : handle(CreateFileW(path.c_str(),GENERIC_READ,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr)) {
        check(handle!=INVALID_HANDLE_VALUE,"Cannot open publication input");
    }
    Reader(const Reader&)=delete;
    void release() {
        if (handle!=INVALID_HANDLE_VALUE) CloseHandle(handle);
        handle=INVALID_HANDLE_VALUE;
    }
    ~Reader() { release(); }
};

void briefRead(bool folder) {
    Fixture f;
    Reader reader(folder ? f.staged : f.child);
    std::jthread release([&]{
        std::this_thread::sleep_for(std::chrono::milliseconds(35));
        reader.release();
    });
    publishNewDirectory(f.staged,f.dest);
    check(fs::is_regular_file(f.dest/L"Artwork") && !fs::exists(f.staged),"Transient read blocked publication");
}

void sustainedRead() {
    Fixture f;
    {
        Reader reader(f.staged);
        // Keep the handle alive until the publisher gives up. An unbounded
        // retry would deadlock this test, regardless of clock granularity.
        f.rejected();
        check(!fs::exists(f.dest),"Failed publication created a destination");
    }
    publishNewDirectory(f.staged,f.dest);
    check(fs::is_regular_file(f.dest/L"Artwork"),"Cannot recover after a sustained read");
}

void occupied() {
    Fixture f;
    check(fs::create_directory(f.dest),"Cannot create occupied destination");
    f.rejected();
    cosmic::platform::writeNew(f.dest/L"Owner","original");
    f.rejected();
    std::string owner;
    std::ifstream(f.dest/L"Owner")>>owner;
    check(owner=="original","Publication changed a concurrent writer's files");
}
} // namespace

int main() {
    try {
        briefRead(false);
        briefRead(true);
        sustainedRead();
        occupied();
        std::cout<<"Verified publication with transient and sustained reads and occupied destinations\n";
        return 0;
    } catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
