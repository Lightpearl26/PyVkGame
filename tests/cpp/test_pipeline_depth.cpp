#include <catch2/catch_test_macros.hpp>

#include <volk.h>

#include <vector>

#include "core/vulkan_probe.hpp"
#include "pipeline/pipeline.hpp"
#include "resources/resources.hpp"
#include "shader/shader.hpp"

using namespace pvk;

namespace {

const char* kVertex = R"(
#version 460
layout(push_constant) uniform P { float depth; } pc;
void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0 - 1.0, pc.depth, 1.0);
}
)";

const char* kFragment = R"(
#version 460
layout(location = 0) out vec4 o;
void main() { o = vec4(1.0); }
)";

/// A Vulkan 1.3 device without a window (enough to build pipelines).
struct HeadlessDevice {
    VkInstance instance = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    std::string skip_reason;

    HeadlessDevice() {
        if (!load_vulkan_loader()) {
            skip_reason = "No Vulkan loader on this machine";
            return;
        }
        VkApplicationInfo app{};
        app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.pApplicationName = "pyvkgame-tests";
        app.apiVersion = VK_API_VERSION_1_3;
        VkInstanceCreateInfo create{};
        create.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        create.pApplicationInfo = &app;
        if (vkCreateInstance(&create, nullptr, &instance) != VK_SUCCESS) {
            skip_reason = "vkCreateInstance failed";
            return;
        }
        volkLoadInstanceOnly(instance);

        std::uint32_t count = 0;
        vkEnumeratePhysicalDevices(instance, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        vkEnumeratePhysicalDevices(instance, &count, devices.data());
        VkPhysicalDevice physical = VK_NULL_HANDLE;
        std::uint32_t family = 0;
        for (VkPhysicalDevice d : devices) {
            if (!describe_device(d).meets_baseline()) continue;
            std::uint32_t n = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(d, &n, nullptr);
            std::vector<VkQueueFamilyProperties> families(n);
            vkGetPhysicalDeviceQueueFamilyProperties(d, &n, families.data());
            for (std::uint32_t i = 0; i < n; ++i) {
                if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                    physical = d;
                    family = i;
                    break;
                }
            }
            if (physical != VK_NULL_HANDLE) break;
        }
        if (physical == VK_NULL_HANDLE) {
            skip_reason = "No Vulkan device meets the baseline";
            return;
        }

        const float priority = 1.0f;
        VkDeviceQueueCreateInfo queue{};
        queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queue.queueFamilyIndex = family;
        queue.queueCount = 1;
        queue.pQueuePriorities = &priority;
        VkPhysicalDeviceVulkan13Features f13{};
        f13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        f13.dynamicRendering = VK_TRUE;
        VkDeviceCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        info.pNext = &f13;
        info.queueCreateInfoCount = 1;
        info.pQueueCreateInfos = &queue;
        if (vkCreateDevice(physical, &info, nullptr, &device) != VK_SUCCESS) {
            skip_reason = "vkCreateDevice failed";
            return;
        }
        volkLoadDevice(device);

        VkPushConstantRange push{};
        push.stageFlags = VK_SHADER_STAGE_ALL;
        push.size = kPushConstantSize;
        VkPipelineLayoutCreateInfo pl{};
        pl.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pl.pushConstantRangeCount = 1;
        pl.pPushConstantRanges = &push;
        if (vkCreatePipelineLayout(device, &pl, nullptr, &layout) != VK_SUCCESS)
            skip_reason = "vkCreatePipelineLayout failed";
    }
    ~HeadlessDevice() {
        if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
        if (device) vkDestroyDevice(device, nullptr);
        if (instance) vkDestroyInstance(instance, nullptr);
    }
    HeadlessDevice(const HeadlessDevice&) = delete;
    HeadlessDevice& operator=(const HeadlessDevice&) = delete;
};

}  // namespace

TEST_CASE("graphics pipeline descriptions default to no depth and no culling") {
    const GraphicsPipelineDesc desc;
    CHECK(desc.depth_format == VK_FORMAT_UNDEFINED);
    CHECK_FALSE(desc.depth_test);
    CHECK_FALSE(desc.depth_write);
    CHECK(desc.depth_compare == CompareOp::LessOrEqual);
    CHECK(desc.cull == CullMode::None);
}

TEST_CASE("graphics pipelines build with a depth attachment, depth test and culling") {
    HeadlessDevice gpu;
    if (!gpu.skip_reason.empty()) SKIP(gpu.skip_reason);

    ShaderSystem shaders{{}};
    const ShaderModule vs = shaders.compile_source(kVertex, ShaderStage::Vertex, "depth.vert");
    const ShaderModule fs = shaders.compile_source(kFragment, ShaderStage::Fragment, "depth.frag");

    GraphicsPipelineDesc desc;
    desc.vertex = &vs;
    desc.fragment = &fs;
    desc.color_format = kTargetFormat;
    desc.depth_format = kDepthFormat;
    desc.depth_test = true;
    desc.depth_write = true;
    CHECK(kDepthFormat == VK_FORMAT_D32_SFLOAT);

    VkPipeline pipeline = VK_NULL_HANDLE;
    REQUIRE_NOTHROW(pipeline = build_graphics_pipeline(gpu.device, VK_NULL_HANDLE, gpu.layout, desc));
    CHECK(pipeline != VK_NULL_HANDLE);
    vkDestroyPipeline(gpu.device, pipeline, nullptr);

    desc.cull = CullMode::Back;
    desc.depth_compare = CompareOp::Greater;
    REQUIRE_NOTHROW(pipeline = build_graphics_pipeline(gpu.device, VK_NULL_HANDLE, gpu.layout, desc));
    CHECK(pipeline != VK_NULL_HANDLE);
    vkDestroyPipeline(gpu.device, pipeline, nullptr);
}
