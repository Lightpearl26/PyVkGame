#include "frame/swapchain.hpp"

#include <volk.h>

#include <algorithm>
#include <bit>

#include "core/context.hpp"
#include "core/error.hpp"

namespace pvk {

VkSurfaceFormatKHR choose_surface_format(std::span<const VkSurfaceFormatKHR> formats) {
    if (formats.empty()) throw Error("The surface reports no formats");
    for (VkFormat wanted : {VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB}) {
        for (const auto& f : formats) {
            if (f.format == wanted && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) return f;
        }
    }
    return formats.front();
}

VkPresentModeKHR choose_present_mode(std::span<const VkPresentModeKHR> modes, bool vsync) {
    if (vsync) return VK_PRESENT_MODE_FIFO_KHR;
    for (VkPresentModeKHR wanted : {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR}) {
        if (std::find(modes.begin(), modes.end(), wanted) != modes.end()) return wanted;
    }
    return VK_PRESENT_MODE_FIFO_KHR;
}

VkExtent2D choose_extent(const VkSurfaceCapabilitiesKHR& caps, std::uint32_t fb_width,
                         std::uint32_t fb_height) {
    if (caps.currentExtent.width != 0xFFFFFFFFu) return caps.currentExtent;
    return {std::clamp(fb_width, caps.minImageExtent.width, caps.maxImageExtent.width),
            std::clamp(fb_height, caps.minImageExtent.height, caps.maxImageExtent.height)};
}

std::uint32_t choose_image_count(const VkSurfaceCapabilitiesKHR& caps) {
    std::uint32_t count = caps.minImageCount + 1;
    if (caps.maxImageCount > 0) count = std::min(count, caps.maxImageCount);
    return count;
}

const char* present_mode_name(VkPresentModeKHR mode) {
    switch (mode) {
        case VK_PRESENT_MODE_FIFO_KHR: return "fifo";
        case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "fifo_relaxed";
        case VK_PRESENT_MODE_MAILBOX_KHR: return "mailbox";
        case VK_PRESENT_MODE_IMMEDIATE_KHR: return "immediate";
        default: return "other";
    }
}

Swapchain::Swapchain(const Context& context, std::uint32_t fb_width, std::uint32_t fb_height,
                     bool vsync)
    : context_(context) {
    create(fb_width, fb_height, vsync, VK_NULL_HANDLE);
}

Swapchain::~Swapchain() {
    destroy_views();
    if (swapchain_ != VK_NULL_HANDLE) vkDestroySwapchainKHR(context_.device(), swapchain_, nullptr);
}

bool Swapchain::surface_has_area() const {
    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(context_.physical_device(), context_.surface(),
                                                  &caps) != VK_SUCCESS)
        return false;
    return caps.currentExtent.width != 0 && caps.currentExtent.height != 0;
}

void Swapchain::recreate(std::uint32_t fb_width, std::uint32_t fb_height, bool vsync) {
    destroy_views();
    VkSwapchainKHR old = swapchain_;
    swapchain_ = VK_NULL_HANDLE;
    try {
        create(fb_width, fb_height, vsync, old);
    } catch (...) {
        vkDestroySwapchainKHR(context_.device(), old, nullptr);
        throw;
    }
    vkDestroySwapchainKHR(context_.device(), old, nullptr);
}

void Swapchain::destroy_views() noexcept {
    for (VkImageView v : views_) vkDestroyImageView(context_.device(), v, nullptr);
    views_.clear();
    images_.clear();
}

void Swapchain::create(std::uint32_t fb_width, std::uint32_t fb_height, bool vsync,
                       VkSwapchainKHR old) {
    VkPhysicalDevice gpu = context_.physical_device();
    VkSurfaceKHR surface = context_.surface();

    VkSurfaceCapabilitiesKHR caps{};
    check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps),
          "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");

    std::uint32_t count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, formats.data());

    vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, nullptr);
    std::vector<VkPresentModeKHR> modes(count);
    vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, modes.data());

    format_ = choose_surface_format(formats);
    present_mode_ = choose_present_mode(modes, vsync);
    extent_ = choose_extent(caps, fb_width, fb_height);

    VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(caps.supportedCompositeAlpha & alpha)) {
        alpha = static_cast<VkCompositeAlphaFlagBitsKHR>(
            1u << std::countr_zero(static_cast<std::uint32_t>(caps.supportedCompositeAlpha)));
    }

    VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)
        usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;  // for the final scaling blit (M3)
    if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
        usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;  // frame capture

    VkSwapchainCreateInfoKHR create{};
    create.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    create.surface = surface;
    create.minImageCount = choose_image_count(caps);
    create.imageFormat = format_.format;
    create.imageColorSpace = format_.colorSpace;
    create.imageExtent = extent_;
    create.imageArrayLayers = 1;
    create.imageUsage = usage;
    usage_ = usage;
    create.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    create.preTransform = caps.currentTransform;
    create.compositeAlpha = alpha;
    create.presentMode = present_mode_;
    create.clipped = VK_TRUE;
    create.oldSwapchain = old;
    check(vkCreateSwapchainKHR(context_.device(), &create, nullptr, &swapchain_),
          "vkCreateSwapchainKHR");

    vkGetSwapchainImagesKHR(context_.device(), swapchain_, &count, nullptr);
    images_.resize(count);
    vkGetSwapchainImagesKHR(context_.device(), swapchain_, &count, images_.data());

    views_.reserve(count);
    for (VkImage image : images_) {
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format_.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView handle = VK_NULL_HANDLE;
        check(vkCreateImageView(context_.device(), &view, nullptr, &handle), "vkCreateImageView");
        views_.push_back(handle);
    }
}

}  // namespace pvk
