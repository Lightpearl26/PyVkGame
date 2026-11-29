#include <catch2/catch_test_macros.hpp>

#include <vulkan/vulkan_core.h>

#include "core/vulkan_probe.hpp"

TEST_CASE("format_version unpacks Vulkan versions") {
    CHECK(pvk::format_version(VK_MAKE_API_VERSION(0, 1, 3, 250)) == "1.3.250");
    CHECK(pvk::format_version(VK_API_VERSION_1_0) == "1.0.0");
}

TEST_CASE("missing_baseline lists every unmet requirement") {
    pvk::DeviceInfo device;
    device.api_version = VK_API_VERSION_1_2;
    CHECK_FALSE(device.meets_baseline());
    CHECK(device.missing_baseline().size() == 6);

    device.api_version = VK_API_VERSION_1_3;
    device.dynamic_rendering = device.synchronization2 = device.descriptor_indexing = true;
    device.buffer_device_address = device.timeline_semaphore = true;
    CHECK(device.meets_baseline());
    CHECK(device.missing_baseline().empty());
}

TEST_CASE("probe_vulkan never throws and is consistent") {
    const auto result = pvk::probe_vulkan();
    if (!result.loader_available) {
        CHECK_FALSE(result.error.empty());
        SKIP("No Vulkan loader on this machine");
    }
    CHECK(result.instance_version >= VK_API_VERSION_1_0);
    for (const auto& d : result.devices) {
        CHECK_FALSE(d.name.empty());
        CHECK(d.meets_baseline() == d.missing_baseline().empty());
    }
}
