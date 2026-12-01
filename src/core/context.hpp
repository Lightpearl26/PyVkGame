#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>

#include <vulkan/vulkan_core.h>

#include "core/vulkan_probe.hpp"

namespace pvk {

class Window;

struct ContextConfig {
    std::string app_name = "PyVkGame";
    /// Enable VK_LAYER_KHRONOS_validation. Default: on in Debug builds, or when
    /// PYVKGAME_VALIDATION=1. Ignored (with a warning) if the layer is missing.
    std::optional<bool> validation;
    /// Device override: index or name substring. Default: PYVKGAME_DEVICE, then best score.
    std::optional<std::string> device;
    /// Route Vulkan through NVIDIA Streamline (sl.interposer) for Reflex and DLSS. Falls back
    /// to the plain loader, with a warning, when the runtime is missing or slInit fails.
    bool streamline = false;
};

struct ValidationStats {
    std::uint32_t errors = 0;
    std::uint32_t warnings = 0;
};

/// Instance, surface, physical and logical device for one window.
/// Only one Context may exist at a time (volk keeps function pointers in globals).
class Context {
public:
    Context(const Window& window, const ContextConfig& config);
    ~Context();
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;

    [[nodiscard]] VkInstance instance() const noexcept { return instance_; }
    [[nodiscard]] VkSurfaceKHR surface() const noexcept { return surface_; }
    [[nodiscard]] VkPhysicalDevice physical_device() const noexcept { return physical_device_; }
    [[nodiscard]] VkDevice device() const noexcept { return device_; }
    [[nodiscard]] VkQueue queue() const noexcept { return queue_; }
    [[nodiscard]] std::uint32_t queue_family() const noexcept { return queue_family_; }
    [[nodiscard]] const DeviceInfo& device_info() const noexcept { return device_info_; }
    [[nodiscard]] bool validation_enabled() const noexcept { return messenger_ != VK_NULL_HANDLE; }
    /// Storage images (compute writes into textures): unformatted load/store, bindless.
    [[nodiscard]] bool storage_images() const noexcept { return storage_images_; }
    /// Acceleration structures + ray queries enabled (off with PYVKGAME_RAY_QUERY=0).
    [[nodiscard]] bool ray_query() const noexcept { return ray_query_; }
    /// separateDepthStencilLayouts is enabled: depth images can use DEPTH_ATTACHMENT_OPTIMAL.
    [[nodiscard]] bool separate_depth_layouts() const noexcept { return separate_depth_layouts_; }
    /// VK_EXT_debug_utils is enabled: command labels show up in RenderDoc / Nsight.
    [[nodiscard]] bool debug_labels() const noexcept { return debug_utils_; }
    /// Vulkan goes through the Streamline interposer (see pvk::Streamline).
    [[nodiscard]] bool streamline() const noexcept { return streamline_; }
    [[nodiscard]] ValidationStats validation_stats() const noexcept;

    void wait_idle() const;

private:
    static VKAPI_ATTR VkBool32 VKAPI_CALL on_debug_message(
        VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT types,
        const VkDebugUtilsMessengerCallbackDataEXT* data, void* user);

    void destroy() noexcept;
    void create_instance(const ContextConfig& config, bool validation);
    void pick_physical_device(const ContextConfig& config);
    void create_device();

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    std::uint32_t queue_family_ = 0;
    DeviceInfo device_info_;
    bool owns_slot_ = false;
    bool storage_images_ = false;
    bool ray_query_ = false;
    bool separate_depth_layouts_ = false;
    bool debug_utils_ = false;
    bool streamline_ = false;
    std::atomic<std::uint32_t> validation_errors_{0};
    std::atomic<std::uint32_t> validation_warnings_{0};
};

/// Score a device for automatic selection (higher is better, < 0 = unusable).
int score_device(const DeviceInfo& info, bool has_present_queue, bool has_swapchain);

}  // namespace pvk
