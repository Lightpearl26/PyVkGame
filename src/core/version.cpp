#include "core/version.hpp"

namespace pvk {

std::string_view version() noexcept { return PYVKGAME_VERSION; }

std::string_view build_type() noexcept {
#ifdef PYVKGAME_DEBUG
    return "Debug";
#else
    return "Release";
#endif
}

}  // namespace pvk
