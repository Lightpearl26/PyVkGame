#pragma once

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

/// Throw VulkanError unless `result` is VK_SUCCESS.
inline void check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) throw VulkanError(what, result);
}

}  // namespace pvk
