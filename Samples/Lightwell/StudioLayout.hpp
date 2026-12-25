#pragma once

#include <filesystem>

namespace lightwell {

void exportLayout(const std::filesystem::path& level,const std::filesystem::path& destination);
void applyLayout(const std::filesystem::path& folder,const std::filesystem::path& edited,
                 const std::filesystem::path& destination);
void checkLayout(const std::filesystem::path& level);

} // namespace lightwell
