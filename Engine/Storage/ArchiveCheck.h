#pragma once

#include "Binary.hpp"

namespace cosmic::storage::detail {
// Only used after full validation fails. Keep a readable newer format
// or a well-checksummed but unsupported file from silently rolling back.
bool damagedImage(Bytes file) noexcept;
} // namespace cosmic::storage::detail
