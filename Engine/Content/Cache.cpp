#include "Detail.h"

#include <Platform/PublishFile.hpp>

#include <fstream>

namespace cosmic::content {
using namespace detail;
namespace {
// One reserved file in a trusted, disposable directory. This is separate
// from source files and runtime packs. A checksum detects accidental
// corruption, not a forged entry from an untrusted cache provider.
enum class Slot { Missing, Owned, Foreign };

Slot inspect(const fs::path& file) {
    if (!fs::exists(fs::symlink_status(file))) return Slot::Missing;
    if (!regularEntry(file) || !fs::is_regular_file(file) || fs::hard_link_count(file) != 1)
        return Slot::Foreign;
    std::array<uint8_t,cacheHeader.size()> header{};
    std::ifstream in(file,std::ios::binary);
    return in.read(reinterpret_cast<char*>(header.data()),header.size()) && header == cacheHeader
        ? Slot::Owned : Slot::Foreign;
}

// Reserve only a child of an existing local directory, never make a
// directory inside a source tree, and refuse links including junctions.
// Trusted writers coordinate by publishing a whole closed file. There
// is no shared stream or lock that has to survive a process crash.
fs::path slot(const fs::path& recipe, const fs::path& directory) {
    require(!directory.empty(),"Expected a content cache folder");
    auto folder = fs::absolute(directory);
    if (!folder.has_filename()) folder = folder.parent_path();
    const auto assets = fs::canonical(recipe.parent_path());
    auto parent = folder.root_path();
    for (const auto& part : folder.parent_path().relative_path()) {
        parent /= part;
        require(regularEntry(parent) && fs::is_directory(parent),"Invalid content cache path");
    }
    const auto leaf = pathToUtf8(folder.filename());
    validatePath(leaf);
    for (auto current = fs::canonical(parent); ; current = current.parent_path()) {
        require(!fs::equivalent(current,assets),"Content cache inside the source folder");
        if (current == current.root_path()) break;
    }
    if (fs::exists(fs::symlink_status(folder))) {
        require(regularEntry(folder) && fs::is_directory(folder) && !fs::equivalent(folder,assets),
                "Invalid content cache folder");
    }
    return folder/"Content.cosmiccache";
}

uint64_t publish(const Library& library, const fs::path& recipe, const fs::path& directory,
                 const fs::path& file, std::stop_token stop, bool newOnly = false) {
    checkStop(stop);
    require(slot(recipe,directory) == file,"Content cache folder changed");
    fs::create_directory(file.parent_path());
    require(regularEntry(file.parent_path()),"Invalid cache directory");
    uint64_t bytes{};
    platform::writeStaged(file,[&](std::ostream& out) {
        bytes = writeDerived(library,out,stop);
    },[&](const fs::path& staged) {
        checkStop(stop);
        const auto before = inspect(file);
        require(before != Slot::Foreign,"Reserved cache file is unavailable");
        checkStop(stop);
        if (newOnly || before == Slot::Missing) platform::publishNew(staged,file);
        else fs::rename(staged,file);
    });
    return bytes;
}
} // namespace

uint64_t Library::saveCacheNew(const fs::path& recipe, const fs::path& directory, std::stop_token stop) const {
    checkStop(stop);
    require(!motion(),"Animated libraries must retain their motion and cannot prime a geometry-only cache");
    require(!stats().packed && recipe.extension() == ".json" && !files().empty() &&
            files().front().path == pathToUtf8(recipe.filename()),"Expected the original source recipe");
    const auto path = fs::absolute(recipe);
    const auto file = slot(path,directory);
    require(inspect(file) == Slot::Missing,"This content cache already exists");
    return publish(*this,path,directory,file,stop,true);
}

LibraryPtr Loader::openCached(const fs::path& input, const fs::path& directory, std::stop_token stop) {
    return openCache(input,directory,stop,true);
}

LibraryPtr Loader::openCachedReadOnly(const fs::path& input, const fs::path& directory, std::stop_token stop) {
    return openCache(input,directory,stop,false);
}

LibraryPtr Loader::openCache(const fs::path& input, const fs::path& directory, std::stop_token stop, bool writable) {
    checkStop(stop);
    const auto path = fs::absolute(input);
    require(path.extension() == ".json","Caching requires a source library recipe");
    CacheStats report;
    fs::path file;
    LibraryPtr previous;
    CacheIndex index;
    try {
        file = slot(path,directory);
        const auto status = inspect(file);
        if (status == Slot::Missing) report.state = CacheState::Empty;
        else if (status == Slot::Foreign) report.state = CacheState::Unavailable;
        else {
            report.state = CacheState::Rejected;
            previous = loadPack(file,{},stop,&index);
            report.acceptedBytes = previous->stats().bytesRead;
        }
    } catch (const std::exception&) {
        checkStop(stop);
        if (report.state != CacheState::Rejected) report.state = CacheState::Unavailable;
    }

    LibraryPtr result;
    if (previous) {
        try {
            result = restoreSource(path,previous,index,stop);
            report.state = CacheState::Hit;
        } catch (const std::bad_alloc&) {
            previous.reset();
            checkStop(stop);
        } catch (const std::exception&) {
            checkStop(stop);
        }
    }
    if (previous && !result && !writable) {
        // Never mix a stale editor revision with freshly imported data in
        // the player. Release it before rebuilding the complete library.
        const auto digest=previous->digest();
        previous.reset();
        result=openSource(path,{},stop);
        report.state=result->digest()==digest ? CacheState::Rejected : CacheState::Changed;
    }
    if (previous && !result) {
        // The recipe or a dependency changed. Redo selection and match
        // individual conversion outputs by freshly recomputed hashes.
        const auto digest = previous->digest();
        try {
            result = openSource(path,std::move(previous),stop);
            report.state = result->digest() == digest ? CacheState::Rejected : CacheState::Changed;
        } catch (const std::exception&) {
            // The previous revision has unwound. A stale or oversized cache
            // must not prevent a source that fits by itself from opening.
            checkStop(stop);
        }
    }
    if (!result) result = openSource(path,{},stop);
    if (result->motion()) report.state=CacheState::Disabled;
    if (writable && !result->motion() && report.state != CacheState::Hit && report.state != CacheState::Unavailable) {
        try {
            report.writtenBytes = publish(*result,path,directory,file,stop);
        } catch (const std::exception&) {
            checkStop(stop);
            report.writeFailed = true;
        }
    }
    checkStop(stop);
    auto measured = std::make_shared<Library>(*result);
    measured->metrics.bytesRead += index.extraReads;
    measured->metrics.hashOnlyBytes += index.extraHashOnly;
    measured->metrics.cache = report;
    return measured;
}

} // namespace cosmic::content
