#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <vulkan/vulkan_core.h>

namespace pvk {

/// Capabilities of one physical device, focused on what PyVkGame requires
/// (Vulkan 1.3 baseline) and what it can optionally use (ray tracing).
struct DeviceInfo {
    std::string name;
    std::string type;  // "discrete", "integrated", "virtual", "cpu", "other"
    std::uint32_t vendor_id = 0;
    std::uint32_t device_id = 0;
    std::uint32_t api_version = 0;
    std::string driver_name;
    std::string driver_info;

    // Baseline features (all required).
    bool dynamic_rendering = false;
    bool synchronization2 = false;
    bool descriptor_indexing = false;  // bindless sampled-image arrays
    bool buffer_device_address = false;
    bool timeline_semaphore = false;

    // Optional RTX-class features.
    bool ray_tracing_pipeline = false;
    bool acceleration_structure = false;
    bool ray_query = false;

    /// True when the device supports Vulkan 1.3 and every baseline feature.
    [[nodiscard]] bool meets_baseline() const noexcept;
    /// Names of the missing baseline requirements (empty when meets_baseline()).
    [[nodiscard]] std::vector<std::string> missing_baseline() const;
};

struct ProbeResult {
    bool loader_available = false;
    std::string error;  // set when the loader or instance creation failed
    std::uint32_t instance_version = 0;
    bool validation_layer_available = false;
    std::vector<DeviceInfo> devices;
};

/// Load the Vulkan loader, create a temporary instance and report every
/// physical device. Never throws: failures are reported in ProbeResult::error.
ProbeResult probe_vulkan();

/// Describe one physical device (the loader and instance functions must be loaded).
DeviceInfo describe_device(VkPhysicalDevice device);

/// Make sure the Vulkan loader is loaded through volk. Returns false if absent.
bool load_vulkan_loader();
/// Point volk at another vkGetInstanceProcAddr (the Streamline interposer).
void use_custom_loader(PFN_vkGetInstanceProcAddr get_instance_proc_addr);
/// Point volk back at the system Vulkan loader after use_custom_loader().
void restore_default_loader();

/// Register the instance owned by the live Context (or VK_NULL_HANDLE). probe_vulkan()
/// reloads its function pointers afterwards, since volk keeps them in globals.
void set_active_instance(VkInstance instance) noexcept;

/// Format a packed Vulkan version as "major.minor.patch".
std::string format_version(std::uint32_t packed);

}  // namespace pvk
