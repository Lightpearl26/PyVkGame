#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <vulkan/vulkan_core.h>

namespace pvk {

class Context;

// ---- pure selection helpers (unit-tested without a GPU) ---------------------

/// Prefer 8-bit sRGB BGRA/RGBA in the sRGB colour space, else the first format.
VkSurfaceFormatKHR choose_surface_format(std::span<const VkSurfaceFormatKHR> formats);

/// vsync → FIFO (always available). No vsync → MAILBOX, then IMMEDIATE, then FIFO.
VkPresentModeKHR choose_present_mode(std::span<const VkPresentModeKHR> modes, bool vsync);

/// The surface's current extent, or the framebuffer size clamped to the allowed range.
VkExtent2D choose_extent(const VkSurfaceCapabilitiesKHR& caps, std::uint32_t fb_width,
                         std::uint32_t fb_height);

/// One more image than the minimum (to avoid waiting on the driver), within the maximum.
std::uint32_t choose_image_count(const VkSurfaceCapabilitiesKHR& caps);

const char* present_mode_name(VkPresentModeKHR mode);

// ---- swapchain ---------------------------------------------------------------

class Swapchain {
public:
    Swapchain(const Context& context, std::uint32_t fb_width, std::uint32_t fb_height, bool vsync);
    ~Swapchain();
    Swapchain(const Swapchain&) = delete;
    Swapchain& operator=(const Swapchain&) = delete;

    /// Rebuild for a new size / vsync setting. The caller must ensure the GPU is idle.
    void recreate(std::uint32_t fb_width, std::uint32_t fb_height, bool vsync);
    /// The surface currently has a drawable area (Windows reports 0×0 while a window is
    /// minimised or hidden, and no swapchain can be created then).
    [[nodiscard]] bool surface_has_area() const;

    [[nodiscard]] VkSwapchainKHR handle() const noexcept { return swapchain_; }
    [[nodiscard]] VkFormat format() const noexcept { return format_.format; }
    [[nodiscard]] VkExtent2D extent() const noexcept { return extent_; }
    [[nodiscard]] VkPresentModeKHR present_mode() const noexcept { return present_mode_; }
    [[nodiscard]] std::uint32_t image_count() const noexcept {
        return static_cast<std::uint32_t>(images_.size());
    }
    [[nodiscard]] bool can_capture() const noexcept {
        return (usage_ & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    }
    [[nodiscard]] VkImage image(std::uint32_t i) const { return images_.at(i); }
    [[nodiscard]] VkImageView view(std::uint32_t i) const { return views_.at(i); }

private:
    void create(std::uint32_t fb_width, std::uint32_t fb_height, bool vsync, VkSwapchainKHR old);
    void destroy_views() noexcept;

    const Context& context_;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkSurfaceFormatKHR format_{};
    VkExtent2D extent_{};
    VkPresentModeKHR present_mode_ = VK_PRESENT_MODE_FIFO_KHR;
    VkImageUsageFlags usage_ = 0;
    std::vector<VkImage> images_;
    std::vector<VkImageView> views_;
};

}  // namespace pvk
