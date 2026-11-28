#include <catch2/catch_test_macros.hpp>

#include <vector>

#include "core/context.hpp"
#include "frame/swapchain.hpp"

using namespace pvk;

TEST_CASE("surface format prefers 8-bit sRGB") {
    std::vector<VkSurfaceFormatKHR> formats = {
        {VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
        {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
        {VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
    };
    CHECK(choose_surface_format(formats).format == VK_FORMAT_B8G8R8A8_SRGB);

    std::vector<VkSurfaceFormatKHR> no_srgb = {
        {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}};
    CHECK(choose_surface_format(no_srgb).format == VK_FORMAT_B8G8R8A8_UNORM);
}

TEST_CASE("present mode follows vsync") {
    std::vector<VkPresentModeKHR> all = {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR,
                                         VK_PRESENT_MODE_MAILBOX_KHR};
    CHECK(choose_present_mode(all, true) == VK_PRESENT_MODE_FIFO_KHR);
    CHECK(choose_present_mode(all, false) == VK_PRESENT_MODE_MAILBOX_KHR);

    std::vector<VkPresentModeKHR> no_mailbox = {VK_PRESENT_MODE_FIFO_KHR,
                                                VK_PRESENT_MODE_IMMEDIATE_KHR};
    CHECK(choose_present_mode(no_mailbox, false) == VK_PRESENT_MODE_IMMEDIATE_KHR);

    std::vector<VkPresentModeKHR> fifo_only = {VK_PRESENT_MODE_FIFO_KHR};
    CHECK(choose_present_mode(fifo_only, false) == VK_PRESENT_MODE_FIFO_KHR);
}

TEST_CASE("extent uses currentExtent or clamps the framebuffer") {
    VkSurfaceCapabilitiesKHR caps{};
    caps.currentExtent = {800, 600};
    CHECK(choose_extent(caps, 1920, 1080).width == 800);

    caps.currentExtent = {0xFFFFFFFFu, 0xFFFFFFFFu};
    caps.minImageExtent = {1, 1};
    caps.maxImageExtent = {1600, 900};
    const VkExtent2D e = choose_extent(caps, 1920, 1080);
    CHECK(e.width == 1600);
    CHECK(e.height == 900);
}

TEST_CASE("image count is min+1 within max") {
    VkSurfaceCapabilitiesKHR caps{};
    caps.minImageCount = 2;
    caps.maxImageCount = 0;  // no limit
    CHECK(choose_image_count(caps) == 3);
    caps.maxImageCount = 2;
    CHECK(choose_image_count(caps) == 2);
}

TEST_CASE("device scoring prefers discrete GPUs and rejects incomplete ones") {
    DeviceInfo gpu;
    gpu.api_version = VK_API_VERSION_1_3;
    gpu.dynamic_rendering = gpu.synchronization2 = gpu.descriptor_indexing = true;
    gpu.buffer_device_address = gpu.timeline_semaphore = true;

    DeviceInfo discrete = gpu, integrated = gpu, cpu = gpu;
    discrete.type = "discrete";
    integrated.type = "integrated";
    cpu.type = "cpu";
    CHECK(score_device(discrete, true, true) > score_device(integrated, true, true));
    CHECK(score_device(integrated, true, true) > score_device(cpu, true, true));
    CHECK(score_device(discrete, false, true) < 0);
    CHECK(score_device(discrete, true, false) < 0);

    DeviceInfo old = discrete;
    old.api_version = VK_API_VERSION_1_2;
    CHECK(score_device(old, true, true) < 0);
}
