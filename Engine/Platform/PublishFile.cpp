#include "PublishFile.hpp"
#include "FilePath.h"

#include <fstream>
#include <random>
#include <stdexcept>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#elif defined(__linux__)
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include <stdio.h>
#endif

namespace cosmic::platform {

void publishNew(const std::filesystem::path& staged, const std::filesystem::path& destination) {
#if defined(_WIN32)
    const auto source = fileIoPath(staged);
    const auto target = fileIoPath(destination);
    if (!MoveFileExW(source.c_str(),target.c_str(),MOVEFILE_WRITE_THROUGH)) {
        const std::error_code error(int(GetLastError()),std::system_category());
        throw std::filesystem::filesystem_error("Cannot publish new file",staged,destination,error);
    }
#else
    std::filesystem::create_hard_link(staged,destination);
    std::error_code ignored;
    std::filesystem::remove(staged,ignored);
#endif
}

void publishNewDirectory(const std::filesystem::path& staged, const std::filesystem::path& destination) {
#if defined(_WIN32)
    publishNew(staged,destination);
#elif defined(__linux__) && defined(SYS_renameat2)
    if (syscall(SYS_renameat2,AT_FDCWD,staged.c_str(),AT_FDCWD,destination.c_str(),RENAME_NOREPLACE) != 0)
        throw std::filesystem::filesystem_error("Cannot publish project",staged,destination,
                                                std::error_code(errno,std::generic_category()));
#elif defined(__APPLE__)
    if (renamex_np(staged.c_str(),destination.c_str(),RENAME_EXCL) != 0)
        throw std::filesystem::filesystem_error("Cannot publish project",staged,destination,
                                                std::error_code(errno,std::generic_category()));
#else
    throw std::runtime_error("Atomic directory publication is unavailable on this platform");
#endif
}

void writeNew(const std::filesystem::path& path, std::string_view data) {
    writeNew(path,[&](std::ostream& out) { out.write(data.data(),std::streamsize(data.size())); });
}

void writeNew(const std::filesystem::path& path, const std::function<void(std::ostream&)>& write) {
    // Never open the destination for writing. Publish a closed sibling
    // file with a no-replace operation, even if another editor won the race.
    writeStaged(path,write,[&](const auto& sibling) { publishNew(sibling,path); });
}

void writeStaged(const std::filesystem::path& path, const std::function<void(std::ostream&)>& write,
                 const std::function<void(const std::filesystem::path&)>& publish) {
    auto sibling = path;
    sibling += ".saving-" + std::to_string(std::random_device{}());
    const auto file = fileIoPath(sibling);
    struct Cleanup {
        const std::filesystem::path& path;
        bool active{};
        ~Cleanup() {
            std::error_code ignored;
            if (active) std::filesystem::remove(path,ignored);
        }
    } cleanup{file};
    // Close before cleanup on a writer exception, including on Windows.
    std::ofstream output(file,std::ios::binary | std::ios::noreplace);
    if (!output) throw std::runtime_error("Cannot create staging file");
    cleanup.active = true;
    write(output);
    output.close();
    if (!output) throw std::runtime_error("Cannot finish staging file");
    publish(sibling);
    cleanup.active = false;
}

} // namespace cosmic::platform
