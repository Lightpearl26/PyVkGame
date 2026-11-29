#include "core/vulkan_probe.hpp"

#include <volk.h>

#include <algorithm>
#include <cstring>
#include <string_view>

namespace pvk {
namespace {

constexpr std::string_view kValidationLayer = "VK_LAYER_KHRONOS_validation";
VkInstance g_active_instance = VK_NULL_HANDLE;

std::string device_type_name(VkPhysicalDeviceType type) {
    switch (type) {
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return "discrete";
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated";
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return "virtual";
        case VK_PHYSICAL_DEVICE_TYPE_CPU: return "cpu";
        default: return "other";
    }
}

bool has_layer(std::string_view wanted) {
    std::uint32_t count = 0;
    if (vkEnumerateInstanceLayerProperties(&count, nullptr) != VK_SUCCESS) return false;
    std::vector<VkLayerProperties> layers(count);
    vkEnumerateInstanceLayerProperties(&count, layers.data());
    return std::any_of(layers.begin(), layers.end(),
                       [&](const VkLayerProperties& l) { return wanted == l.layerName; });
}

std::vector<std::string> device_extensions(VkPhysicalDevice device) {
    std::uint32_t count = 0;
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> props(count);
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, props.data());
    std::vector<std::string> names;
    names.reserve(count);
    for (const auto& p : props) names.emplace_back(p.extensionName);
    return names;
}

}  // namespace

DeviceInfo describe_device(VkPhysicalDevice device) {
    DeviceInfo info;

    VkPhysicalDeviceDriverProperties driver{};
    driver.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
    VkPhysicalDeviceProperties2 props2{};
    props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;

    VkPhysicalDeviceProperties base{};
    vkGetPhysicalDeviceProperties(device, &base);
    const bool v12 = base.apiVersion >= VK_API_VERSION_1_2;
    const bool v13 = base.apiVersion >= VK_API_VERSION_1_3;
    if (v12) {
        props2.pNext = &driver;
        vkGetPhysicalDeviceProperties2(device, &props2);
        info.driver_name = driver.driverName;
        info.driver_info = driver.driverInfo;
    }

    info.name = base.deviceName;
    info.type = device_type_name(base.deviceType);
    info.vendor_id = base.vendorID;
    info.device_id = base.deviceID;
    info.api_version = base.apiVersion;

    if (v12) {
        VkPhysicalDeviceVulkan13Features f13{};
        f13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        VkPhysicalDeviceVulkan12Features f12{};
        f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        f12.pNext = v13 ? &f13 : nullptr;
        VkPhysicalDeviceFeatures2 features{};
        features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features.pNext = &f12;
        vkGetPhysicalDeviceFeatures2(device, &features);

        info.dynamic_rendering = v13 && f13.dynamicRendering;
        info.synchronization2 = v13 && f13.synchronization2;
        info.descriptor_indexing = f12.descriptorIndexing && f12.runtimeDescriptorArray &&
                                   f12.descriptorBindingPartiallyBound &&
                                   f12.descriptorBindingVariableDescriptorCount &&
                                   f12.descriptorBindingSampledImageUpdateAfterBind &&
                                   f12.shaderSampledImageArrayNonUniformIndexing;
        info.buffer_device_address = f12.bufferDeviceAddress;
        info.timeline_semaphore = f12.timelineSemaphore;
    }

    const auto exts = device_extensions(device);
    auto has = [&](const char* name) {
        return std::find(exts.begin(), exts.end(), name) != exts.end();
    };
    info.ray_tracing_pipeline = has(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
    info.acceleration_structure = has(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
    info.ray_query = has(VK_KHR_RAY_QUERY_EXTENSION_NAME);
    return info;
}

void set_active_instance(VkInstance instance) noexcept { g_active_instance = instance; }

namespace {
bool g_loader_loaded = false;
bool g_custom_loader = false;
}  // namespace

bool load_vulkan_loader() {
    if (!g_loader_loaded && !g_custom_loader) g_loader_loaded = volkInitialize() == VK_SUCCESS;
    return g_loader_loaded || g_custom_loader;
}

void use_custom_loader(PFN_vkGetInstanceProcAddr get_instance_proc_addr) {
    volkInitializeCustom(get_instance_proc_addr);
    g_custom_loader = true;
}

void restore_default_loader() {
    if (!g_custom_loader) return;
    g_custom_loader = false;
    g_loader_loaded = volkInitialize() == VK_SUCCESS;
}

std::string format_version(std::uint32_t packed) {
    return std::to_string(VK_API_VERSION_MAJOR(packed)) + "." +
           std::to_string(VK_API_VERSION_MINOR(packed)) + "." +
           std::to_string(VK_API_VERSION_PATCH(packed));
}

bool DeviceInfo::meets_baseline() const noexcept {
    return api_version >= VK_API_VERSION_1_3 && dynamic_rendering && synchronization2 &&
           descriptor_indexing && buffer_device_address && timeline_semaphore;
}

std::vector<std::string> DeviceInfo::missing_baseline() const {
    std::vector<std::string> missing;
    if (api_version < VK_API_VERSION_1_3) missing.emplace_back("Vulkan 1.3");
    if (!dynamic_rendering) missing.emplace_back("dynamicRendering");
    if (!synchronization2) missing.emplace_back("synchronization2");
    if (!descriptor_indexing) missing.emplace_back("descriptorIndexing (bindless)");
    if (!buffer_device_address) missing.emplace_back("bufferDeviceAddress");
    if (!timeline_semaphore) missing.emplace_back("timelineSemaphore");
    return missing;
}

ProbeResult probe_vulkan() {
    ProbeResult result;
    if (!load_vulkan_loader()) {
        result.error = "Vulkan loader not found (is a Vulkan driver installed?)";
        return result;
    }
    result.loader_available = true;
    result.instance_version = volkGetInstanceVersion();
    result.validation_layer_available = has_layer(kValidationLayer);

    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "pyvkgame-probe";
    app.pEngineName = "PyVkGame";
    app.apiVersion = std::min<std::uint32_t>(result.instance_version, VK_API_VERSION_1_3);

    VkInstanceCreateInfo create{};
    create.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    create.pApplicationInfo = &app;

    VkInstance instance = VK_NULL_HANDLE;
    if (VkResult r = vkCreateInstance(&create, nullptr, &instance); r != VK_SUCCESS) {
        result.error = "vkCreateInstance failed (VkResult " + std::to_string(r) + ")";
        return result;
    }
    volkLoadInstanceOnly(instance);

    std::uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(instance, &count, devices.data());
    for (VkPhysicalDevice d : devices) result.devices.push_back(describe_device(d));

    vkDestroyInstance(instance, nullptr);
    if (g_active_instance != VK_NULL_HANDLE) volkLoadInstanceOnly(g_active_instance);
    return result;
}

}  // namespace pvk
