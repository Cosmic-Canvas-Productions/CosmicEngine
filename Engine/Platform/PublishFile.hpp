#pragma once

#include <filesystem>
#include <functional>
#include <iosfwd>
#include <string_view>

namespace cosmic::platform {

// Publish a closed staging file next to the destination. Never replace
// an existing file, even if another writer creates it during the save.
void publishNew(const std::filesystem::path& staged, const std::filesystem::path& destination);
// Publish the companion first and the entry file last. Neither target
// is replaced. A failed second publication rolls back the companion.
// Use a new directory when the pair must also be atomic across crashes.
void publishNewPair(const std::filesystem::path& staged,const std::filesystem::path& destination,
                    const std::filesystem::path& companion,const std::filesystem::path& companionTarget);
// Both directories must be on the same volume. Publication never merges
// into a concurrent writer's directory, even if it is still empty.
void publishNewDirectory(const std::filesystem::path& staged, const std::filesystem::path& destination);

// Write and close an exclusive temporary file before invoking publish.
// On failure remove only the staging file owned by this invocation.
void writeStaged(const std::filesystem::path& path, const std::function<void(std::ostream&)>& write,
                 const std::function<void(const std::filesystem::path&)>& publish);

void writeNew(const std::filesystem::path& path, std::string_view data);
void writeNew(const std::filesystem::path& path, const std::function<void(std::ostream&)>& write);

} // namespace cosmic::platform
