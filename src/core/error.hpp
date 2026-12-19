#pragma once

#include <filesystem>
#include <stdexcept>
#include <string>

#include <vulkan/vulkan_core.h>

namespace pvk {

/// Raised for Vulkan and platform failures. Maps to RuntimeError in Python.
class Error : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class VulkanError : public Error {
public:
    VulkanError(const std::string& what, VkResult result)
        : Error(what + " failed (VkResult " + std::to_string(static_cast<int>(result)) + ")"),
          result_(result) {}
    [[nodiscard]] VkResult result() const noexcept { return result_; }

private:
    VkResult result_;
};

/// A path as UTF-8 text, for messages and names (path.string() uses the ANSI code page on
/// Windows and throws for characters it cannot represent).
inline std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

/// A path from UTF-8 text (the inverse of utf8()).
inline std::filesystem::path path_from_utf8(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

/// Throw VulkanError unless `result` is VK_SUCCESS.
inline void check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) throw VulkanError(what, result);
}

}  // namespace pvk
