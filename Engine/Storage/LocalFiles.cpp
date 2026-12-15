#include "LocalFiles.h"

#include <algorithm>
#include <cerrno>
#include <random>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace cosmic::storage::local {
namespace {

constexpr size_t chunk=1u<<20;

[[noreturn]] void io(const char* operation,int code) {
    throw std::system_error(code,std::system_category(),operation);
}

[[noreturn]] void unexpected() {
    throw SlotError(SlotFailure::layout,"Expected a regular local save file or directory");
}

[[noreturn]] void busy() {
    throw SlotError(SlotFailure::busy,"Another reader or writer holds this save slot");
}

Path staging(const Path& parent) {
    std::random_device random;
    return parent/(".pending-"+std::to_string(random())+"-"+std::to_string(random()));
}

#if defined(_WIN32)
HANDLE native(intptr_t handle) { return reinterpret_cast<HANDLE>(handle); }
int last() { return static_cast<int>(GetLastError()); }
#else
int native(intptr_t handle) { return int(handle); }
bool sync(int fd) noexcept {
    for (;;) {
        if (::fsync(fd)==0) return true;
        if (errno!=EINTR) return false;
    }
}
#endif

} // namespace

void check(std::stop_token stop) {
    if (stop.stop_requested()) throw SlotError(SlotFailure::cancelled,"Save operation cancelled");
}

bool directory(const Path& path,bool create) {
    if (create && std::filesystem::create_directory(path)) {
        if (!flushDirectory(path.parent_path())) throw std::runtime_error("Cannot sync the save directory");
    }
#if defined(_WIN32)
    const auto flags=GetFileAttributesW(path.c_str());
    if (flags==INVALID_FILE_ATTRIBUTES) {
        const auto error=last();
        if (!create && (error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND)) return false;
        io("Inspect save directory",error);
    }
    if ((flags&FILE_ATTRIBUTE_REPARSE_POINT) || !(flags&FILE_ATTRIBUTE_DIRECTORY)) unexpected();
#else
    struct stat status{};
    if (::lstat(path.c_str(),&status)<0) {
        if (!create && errno==ENOENT) return false;
        io("Inspect save directory",errno);
    }
    if (!S_ISDIR(status.st_mode)) unexpected();
#endif
    return true;
}

bool flushDirectory(const Path& path) noexcept {
#if defined(_WIN32)
    // Windows uses MOVEFILE_WRITE_THROUGH for the publication itself.
    (void)path;
    return true;
#else
    const auto fd=::open(path.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    if (fd<0) return false;
    const auto synced=sync(fd);
    return ::close(fd)==0 && synced;
#endif
}

bool removeFile(const Path& path) noexcept {
#if defined(_WIN32)
    return DeleteFileW(path.c_str())!=0;
#else
    return ::unlink(path.c_str())==0;
#endif
}

File::File(const Path& path,Access mode) {
#if defined(_WIN32)
    const DWORD access=mode==Access::read ? GENERIC_READ : GENERIC_WRITE;
    const DWORD share=mode==Access::read ? FILE_SHARE_READ : 0;
    const DWORD creation=mode==Access::read ? OPEN_EXISTING : mode==Access::create ? CREATE_NEW : OPEN_ALWAYS;
    const auto opened=CreateFileW(path.c_str(),access,share,nullptr,creation,
                                  FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if (opened==INVALID_HANDLE_VALUE) {
        const auto error=last();
        if (mode==Access::lease && error==ERROR_SHARING_VIOLATION) busy();
        io("Open local save file",error);
    }
    handle=reinterpret_cast<intptr_t>(opened);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(opened,&info)) {
        const auto error=last();
        close();
        io("Inspect local save file",error);
    }
    if (GetFileType(opened)!=FILE_TYPE_DISK ||
        (info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))) {
        close();
        unexpected();
    }
#else
    const int flags=mode==Access::read ? O_RDONLY : mode==Access::lease ? O_RDWR|O_CREAT : O_WRONLY|O_CREAT|O_EXCL;
    const auto fd=::open(path.c_str(),flags|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK,0600);
    if (fd<0) io("Open local save file",errno);
    handle=fd;
    struct stat status{};
    if (::fstat(fd,&status)<0) {
        const auto error=errno;
        close();
        io("Inspect local save file",error);
    }
    if (!S_ISREG(status.st_mode)) {
        close();
        unexpected();
    }
    if (mode==Access::lease && ::flock(fd,LOCK_EX|LOCK_NB)<0) {
        const auto error=errno;
        close();
        if (error==EWOULDBLOCK || error==EAGAIN) busy();
        io("Lock local save slot",error);
    }
#endif
}

bool File::close() noexcept {
    if (handle==-1) return true;
    const auto opened=native(std::exchange(handle,-1));
#if defined(_WIN32)
    return CloseHandle(opened)!=0;
#else
    return ::close(opened)==0;
#endif
}

File::~File() noexcept { close(); }

uint64_t File::size() const {
#if defined(_WIN32)
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(native(handle),&length)) io("Measure local save file",last());
    return uint64_t(length.QuadPart);
#else
    struct stat status{};
    if (::fstat(native(handle),&status)<0) io("Measure local save file",errno);
    return uint64_t(status.st_size);
#endif
}

void File::read(Buffer destination,std::stop_token stop) {
    while (!destination.empty()) {
        check(stop);
        const auto amount=std::min(chunk,destination.size());
#if defined(_WIN32)
        DWORD done{};
        if (!ReadFile(native(handle),destination.data(),DWORD(amount),&done,nullptr)) io("Read save file",last());
#else
        const auto done=::read(native(handle),destination.data(),amount);
        if (done<0) {
            if (errno==EINTR) continue;
            io("Read save file",errno);
        }
#endif
        if (!done) throw std::runtime_error("Short read from save file");
        destination=destination.subspan(size_t(done));
    }
}

void File::write(Bytes source,std::stop_token stop) {
    while (!source.empty()) {
        check(stop);
        const auto amount=std::min(chunk,source.size());
#if defined(_WIN32)
        DWORD done{};
        if (!WriteFile(native(handle),source.data(),DWORD(amount),&done,nullptr)) io("Write save file",last());
#else
        const auto done=::write(native(handle),source.data(),amount);
        if (done<0) {
            if (errno==EINTR) continue;
            io("Write save file",errno);
        }
#endif
        if (!done) throw std::runtime_error("Short write to save file");
        source=source.subspan(size_t(done));
    }
}

void File::finish() {
#if defined(_WIN32)
    if (!FlushFileBuffers(native(handle))) io("Flush save file",last());
#else
    if (!sync(native(handle))) io("Flush save file",errno);
#endif
    if (!close()) throw std::runtime_error("Close of save file failed");
}

Pending::Pending(const Path& parent) : path(staging(parent)),file(path,Access::create) {}

Pending::~Pending() noexcept {
    if (owned) {
        file.close();
        removeFile(path);
    }
}

void Pending::write(Bytes bytes,std::stop_token stop) {
    if (closed) throw std::logic_error("Staged save already closed");
    file.write(bytes,stop);
    file.finish();
    closed=true;
}

void Pending::publish(const Path& target,SlotCommit& receipt) {
    if (!closed || !owned) throw std::logic_error("No complete staged save");
    const auto parent=target.parent_path();
#if defined(_WIN32)
    if (!MoveFileExW(path.c_str(),target.c_str(),MOVEFILE_WRITE_THROUGH)) io("Publish save",last());
#else
    if (::link(path.c_str(),target.c_str())<0) io("Publish save",errno);
    if (!removeFile(path)) receipt.cleanupPending=true;
#endif
    owned=false;
    receipt.syncPending=!flushDirectory(parent);
}

} // namespace cosmic::storage::local
