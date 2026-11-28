#pragma once

#include <string_view>

namespace pvk {

/// Library version, e.g. "0.2.0".
std::string_view version() noexcept;

/// "Debug" or "Release" — how the native core was compiled.
std::string_view build_type() noexcept;

}  // namespace pvk
