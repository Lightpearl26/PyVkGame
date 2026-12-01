#include "core/context.hpp"

#include <volk.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <vector>

#include "core/error.hpp"
#include "platform/window.hpp"
#include "streamline/streamline.hpp"

namespace pvk {
namespace {

constexpr const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";
std::atomic<bool> g_context_alive{false};

bool env_flag(const char* name) {
    const char* value = std::getenv(name);
    if (value == nullptr) return false;
    const std::string_view v = value;
    return v == "1" || v == "true" || v == "yes" || v == "on";
}

bool layer_available(const char* name) {
    std::uint32_t count = 0;
    vkEnumerateInstanceLayerProperties(&count, nullptr);
    std::vector<VkLayerProperties> layers(count);
    vkEnumerateInstanceLayerProperties(&count, layers.data());
    return std::any_of(layers.begin(), layers.end(),
                       [&](const VkLayerProperties& l) { return std::strcmp(l.layerName, name) == 0; });
}

bool device_has_extension(VkPhysicalDevice device, const char* name) {
    std::uint32_t count = 0;
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> exts(count);
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, exts.data());
    return std::any_of(exts.begin(), exts.end(), [&](const VkExtensionProperties& e) {
        return std::strcmp(e.extensionName, name) == 0;
    });
}

/// First queue family supporting graphics + compute + present.
std::optional<std::uint32_t> find_queue_family(VkPhysicalDevice device, VkSurfaceKHR surface) {
    std::uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, families.data());
    for (std::uint32_t i = 0; i < count; ++i) {
        const VkQueueFlags needed = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
        if ((families[i].queueFlags & needed) != needed) continue;
        VkBool32 present = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(device, i, surface, &present);
        if (present) return i;
    }
    return std::nullopt;
}

}  // namespace

int score_device(const DeviceInfo& info, bool has_present_queue, bool has_swapchain) {
    if (!info.meets_baseline() || !has_present_queue || !has_swapchain) return -1;
    int score = 0;
    if (info.type == "discrete") score += 1000;
    else if (info.type == "integrated") score += 500;
    else if (info.type == "virtual") score += 100;
    else if (info.type == "cpu") score += 10;
    if (info.ray_tracing_pipeline && info.acceleration_structure) score += 50;
    return score;
}

Context::Context(const Window& window, const ContextConfig& config) {
    if (g_context_alive.exchange(true)) {
        throw Error("Only one Renderer can exist at a time; close the previous one first");
    }
    owns_slot_ = true;
    try {
        if (config.streamline) {
            // slInit must run before vkCreateInstance, and every Vulkan call must then go
            // through the interposer's vkGetInstanceProcAddr.
            if (PFN_vkGetInstanceProcAddr gipa = Streamline::instance().initialize()) {
                use_custom_loader(gipa);
                streamline_ = true;
            } else {
                std::fprintf(stderr, "[pyvkgame] warning: Streamline disabled: %s\n",
                             Streamline::instance().last_error().c_str());
            }
        }
        if (!load_vulkan_loader()) throw Error("Vulkan loader not found");
#ifdef PYVKGAME_DEBUG
        constexpr bool kDefaultValidation = true;
#else
        constexpr bool kDefaultValidation = false;
#endif
        bool validation = config.validation.value_or(
            std::getenv("PYVKGAME_VALIDATION") ? env_flag("PYVKGAME_VALIDATION")
                                               : kDefaultValidation);
        if (validation && !layer_available(kValidationLayer)) {
            std::fprintf(stderr,
                         "[pyvkgame] warning: validation requested but %s is not installed\n",
                         kValidationLayer);
            validation = false;
        }
        create_instance(config, validation);
        surface_ = window.create_surface(instance_);
        pick_physical_device(config);
        create_device();
    } catch (...) {
        destroy();
        throw;
    }
}

Context::~Context() { destroy(); }

void Context::destroy() noexcept {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        // Streamline frees its own GPU resources, so it shuts down while the device lives.
        if (streamline_) Streamline::instance().shutdown();
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
    if (surface_ != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance_, surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
    }
    if (messenger_ != VK_NULL_HANDLE) {
        vkDestroyDebugUtilsMessengerEXT(instance_, messenger_, nullptr);
        messenger_ = VK_NULL_HANDLE;
    }
    if (instance_ != VK_NULL_HANDLE) {
        set_active_instance(VK_NULL_HANDLE);
        vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
    if (streamline_) {
        Streamline::instance().shutdown();  // no-op unless the device was never created
        restore_default_loader();
        streamline_ = false;
    }
    if (owns_slot_) {
        g_context_alive = false;
        owns_slot_ = false;
    }
}

ValidationStats Context::validation_stats() const noexcept {
    return {validation_errors_.load(), validation_warnings_.load()};
}

void Context::wait_idle() const { check(vkDeviceWaitIdle(device_), "vkDeviceWaitIdle"); }

VKAPI_ATTR VkBool32 VKAPI_CALL Context::on_debug_message(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT types,
    const VkDebugUtilsMessengerCallbackDataEXT* data, void* user) {
    auto* self = static_cast<Context*>(user);
    // Only validation/performance messages count. "General" messages come from the loader
    // and third-party implicit layers (overlays, capture tools, e.g. a stale layer manifest)
    // and say nothing about this application's API usage.
    const bool counted = (types & (VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                   VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT)) != 0;
    const char* level = "info";
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        level = counted ? "error" : "loader error";
        if (counted) ++self->validation_errors_;
    } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        level = counted ? "warning" : "loader warning";
        if (counted) ++self->validation_warnings_;
    }
    std::fprintf(stderr, "[pyvkgame][vulkan %s] %s\n", level, data->pMessage);
    return VK_FALSE;
}

void Context::create_instance(const ContextConfig& config, bool validation) {
    const std::uint32_t loader_version = volkGetInstanceVersion();
    if (loader_version < VK_API_VERSION_1_3) {
        throw Error("The Vulkan loader is " + format_version(loader_version) +
                    "; PyVkGame needs Vulkan 1.3");
    }

    std::vector<const char*> extensions = Window::required_instance_extensions();
    std::vector<const char*> layers;
    {
        std::uint32_t count = 0;
        vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
        std::vector<VkExtensionProperties> available(count);
        vkEnumerateInstanceExtensionProperties(nullptr, &count, available.data());
        debug_utils_ = std::any_of(available.begin(), available.end(), [](const auto& e) {
            return std::strcmp(e.extensionName, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) == 0;
        });
    }
    if (validation) layers.push_back(kValidationLayer);
    if (debug_utils_ || validation) {
        extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);  // labels for GPU debuggers
        debug_utils_ = true;
    }

    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = config.app_name.c_str();
    app.pEngineName = "PyVkGame";
    app.engineVersion = VK_MAKE_API_VERSION(0, 0, 2, 0);
    app.apiVersion = VK_API_VERSION_1_3;

    VkDebugUtilsMessengerCreateInfoEXT messenger_info{};
    messenger_info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    messenger_info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                     VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    messenger_info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                 VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                 VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    messenger_info.pfnUserCallback = &Context::on_debug_message;
    messenger_info.pUserData = this;

    VkInstanceCreateInfo create{};
    create.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    create.pApplicationInfo = &app;
    create.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
    create.ppEnabledExtensionNames = extensions.data();
    create.enabledLayerCount = static_cast<std::uint32_t>(layers.size());
    create.ppEnabledLayerNames = layers.data();
    if (validation) create.pNext = &messenger_info;  // also covers create/destroy calls

    check(vkCreateInstance(&create, nullptr, &instance_), "vkCreateInstance");
    volkLoadInstanceOnly(instance_);
    set_active_instance(instance_);

    if (validation) {
        check(vkCreateDebugUtilsMessengerEXT(instance_, &messenger_info, nullptr, &messenger_),
              "vkCreateDebugUtilsMessengerEXT");
    }
}

void Context::pick_physical_device(const ContextConfig& config) {
    std::uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance_, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(instance_, &count, devices.data());
    if (devices.empty()) throw Error("No Vulkan physical device found");

    std::optional<std::string> wanted = config.device;
    if (!wanted) {
        if (const char* env = std::getenv("PYVKGAME_DEVICE")) wanted = std::string(env);
    }

    int best_score = -1;
    std::string rejected;
    for (std::size_t i = 0; i < devices.size(); ++i) {
        const DeviceInfo info = describe_device(devices[i]);
        const auto family = find_queue_family(devices[i], surface_);
        const bool swapchain = device_has_extension(devices[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        int score = score_device(info, family.has_value(), swapchain);
        if (score < 0) {
            rejected += "\n  - " + info.name + ": ";
            for (const auto& m : info.missing_baseline()) rejected += m + ", ";
            if (!family) rejected += "no graphics+present queue, ";
            if (!swapchain) rejected += "no VK_KHR_swapchain, ";
            continue;
        }
        if (wanted) {
            const bool by_index = *wanted == std::to_string(i);
            const bool by_name = info.name.find(*wanted) != std::string::npos;
            if (!by_index && !by_name) continue;
            score += 100000;
        }
        if (score > best_score) {
            best_score = score;
            physical_device_ = devices[i];
            queue_family_ = *family;
            device_info_ = info;
        }
    }
    if (physical_device_ == VK_NULL_HANDLE) {
        std::string message = "No suitable Vulkan device";
        if (wanted) message += " matching '" + *wanted + "'";
        throw Error(message + rejected);
    }
}

void Context::create_device() {
    // Optional features: query, then enable what the device has.
    const bool rt_extensions =
        device_has_extension(physical_device_, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
        device_has_extension(physical_device_, VK_KHR_RAY_QUERY_EXTENSION_NAME) &&
        device_has_extension(physical_device_, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
    VkPhysicalDeviceRayQueryFeaturesKHR s_rq{};
    s_rq.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
    VkPhysicalDeviceAccelerationStructureFeaturesKHR s_as{};
    s_as.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    s_as.pNext = &s_rq;
    VkPhysicalDeviceVulkan12Features s12{};
    s12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    if (rt_extensions) s12.pNext = &s_as;  // only chain structs of extensions that exist
    VkPhysicalDeviceFeatures2 supported{};
    supported.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    supported.pNext = &s12;
    vkGetPhysicalDeviceFeatures2(physical_device_, &supported);
    storage_images_ = supported.features.shaderStorageImageReadWithoutFormat &&
                      supported.features.shaderStorageImageWriteWithoutFormat &&
                      s12.shaderStorageImageArrayNonUniformIndexing &&
                      s12.descriptorBindingStorageImageUpdateAfterBind;
    const bool disabled_by_env = [] {
        const char* env = std::getenv("PYVKGAME_RAY_QUERY");
        return env != nullptr && std::string(env) == "0";
    }();
    ray_query_ = rt_extensions && !disabled_by_env && s_as.accelerationStructure &&
                 s_rq.rayQuery && supported.features.shaderInt64;
    separate_depth_layouts_ = s12.separateDepthStencilLayouts == VK_TRUE;

    VkPhysicalDeviceRayQueryFeaturesKHR f_rq{};
    f_rq.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
    f_rq.rayQuery = VK_TRUE;
    VkPhysicalDeviceAccelerationStructureFeaturesKHR f_as{};
    f_as.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    f_as.pNext = &f_rq;
    f_as.accelerationStructure = VK_TRUE;

    // Streamline enables VK_NV_low_latency2 (Reflex) and uses private data slots, but leaves
    // their requirements to the application: VK_KHR_present_id and the privateData feature.
    const bool present_id = streamline_ &&
        device_has_extension(physical_device_, VK_KHR_PRESENT_ID_EXTENSION_NAME);
    VkPhysicalDevicePresentIdFeaturesKHR f_pid{};
    f_pid.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR;
    f_pid.presentId = VK_TRUE;
    if (ray_query_) f_rq.pNext = present_id ? &f_pid : nullptr;

    VkPhysicalDeviceVulkan13Features f13{};
    f13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    f13.dynamicRendering = VK_TRUE;
    f13.synchronization2 = VK_TRUE;
    f13.privateData = streamline_ ? VK_TRUE : VK_FALSE;  // core in 1.3: always supported
    if (ray_query_) f13.pNext = &f_as;
    else if (present_id) f13.pNext = &f_pid;

    VkPhysicalDeviceVulkan12Features f12{};
    f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    f12.pNext = &f13;
    f12.descriptorIndexing = VK_TRUE;
    f12.runtimeDescriptorArray = VK_TRUE;
    f12.descriptorBindingPartiallyBound = VK_TRUE;
    f12.descriptorBindingVariableDescriptorCount = VK_TRUE;
    f12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
    f12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    f12.bufferDeviceAddress = VK_TRUE;
    f12.timelineSemaphore = VK_TRUE;
    f12.separateDepthStencilLayouts = separate_depth_layouts_ ? VK_TRUE : VK_FALSE;
    if (storage_images_) {
        f12.shaderStorageImageArrayNonUniformIndexing = VK_TRUE;
        f12.descriptorBindingStorageImageUpdateAfterBind = VK_TRUE;
    }

    VkPhysicalDeviceFeatures2 features{};
    features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features.pNext = &f12;
    if (storage_images_) {
        features.features.shaderStorageImageReadWithoutFormat = VK_TRUE;
        features.features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
    }
    if (ray_query_) features.features.shaderInt64 = VK_TRUE;

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info{};
    queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue_info.queueFamilyIndex = queue_family_;
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &priority;

    std::vector<const char*> extensions = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    if (ray_query_) {
        extensions.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
        extensions.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
        extensions.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
    }
    if (present_id) extensions.push_back(VK_KHR_PRESENT_ID_EXTENSION_NAME);

    VkDeviceCreateInfo create{};
    create.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    create.pNext = &features;
    create.queueCreateInfoCount = 1;
    create.pQueueCreateInfos = &queue_info;
    create.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
    create.ppEnabledExtensionNames = extensions.data();

    check(vkCreateDevice(physical_device_, &create, nullptr, &device_), "vkCreateDevice");
    volkLoadDevice(device_);
    vkGetDeviceQueue(device_, queue_family_, 0, &queue_);
    if (streamline_) Streamline::instance().device_created(physical_device_);
}

}  // namespace pvk
