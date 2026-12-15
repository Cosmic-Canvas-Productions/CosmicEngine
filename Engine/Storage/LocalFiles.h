#pragma once

// Private local-filesystem adapter. Keep platform headers and file
// handles out of the public storage API.
#include "SaveSlot.hpp"

namespace cosmic::storage::local {
using Path=std::filesystem::path;

bool directory(const Path& path,bool create);
bool flushDirectory(const Path& path) noexcept;
bool removeFile(const Path& path) noexcept;
void check(std::stop_token stop);

enum class Access { read,create,lease };

class File final {
public:
    File(const Path& path,Access mode);
    ~File() noexcept;
    File(const File&)=delete;
    File& operator=(const File&)=delete;

    uint64_t size() const;
    void read(Buffer destination,std::stop_token stop);
    void write(Bytes source,std::stop_token stop);
    void finish();

private:
    friend class Pending;
    intptr_t handle{-1};
    bool close() noexcept;
};

class Pending final {
public:
    explicit Pending(const Path& parent);
    ~Pending() noexcept;
    Pending(const Pending&)=delete;
    Pending& operator=(const Pending&)=delete;

    void write(Bytes bytes,std::stop_token stop);
    // Either fail before publication, or return a receipt. A failure to
    // sync a directory or remove a temporary name is a warning once the
    // new file has become visible.
    void publish(const Path& target,SlotCommit& receipt);

private:
    Path path;
    File file;
    bool closed{},owned{true};
};

} // namespace cosmic::storage::local
