#include "memory/gpu.hpp"

#include <volk.h>

#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#include <vk_mem_alloc.h>

#include <algorithm>

#include "core/context.hpp"
#include "core/error.hpp"

namespace pvk {

Gpu::Gpu(const Context& context) : context_(context) {
    VmaVulkanFunctions functions{};
    functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    functions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;

    VmaAllocatorCreateInfo info{};
    info.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    info.vulkanApiVersion = VK_API_VERSION_1_3;
    info.physicalDevice = context.physical_device();
    info.device = context.device();
    info.instance = context.instance();
    info.pVulkanFunctions = &functions;
    check(vmaCreateAllocator(&info, &allocator_), "vmaCreateAllocator");

    VkSemaphoreTypeCreateInfo type{};
    type.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    type.initialValue = 0;
    VkSemaphoreCreateInfo sem{};
    sem.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    sem.pNext = &type;
    if (VkResult r = vkCreateSemaphore(device(), &sem, nullptr, &timeline_); r != VK_SUCCESS) {
        vmaDestroyAllocator(allocator_);
        throw VulkanError("vkCreateSemaphore(timeline)", r);
    }
}

Gpu::~Gpu() {
    flush();
    vkDestroySemaphore(device(), timeline_, nullptr);
    vmaDestroyAllocator(allocator_);
}

VkDevice Gpu::device() const noexcept { return context_.device(); }

GpuBuffer Gpu::create_buffer(VkDeviceSize size, VkBufferUsageFlags usage, MemoryUsage memory) {
    if (size == 0) throw Error("Cannot create an empty buffer");
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO;
    switch (memory) {
        case MemoryUsage::GpuOnly:
            alloc.preferredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            break;
        case MemoryUsage::Upload:
            alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                          VMA_ALLOCATION_CREATE_MAPPED_BIT;
            break;
        case MemoryUsage::Readback:
            alloc.flags =
                VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
            break;
        case MemoryUsage::Shared:
            alloc.flags =
                VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
            alloc.preferredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            break;
        case MemoryUsage::Dynamic:
            // Sequential writes + preferred DEVICE_LOCAL: VMA picks host-visible VRAM
            // (resizable BAR) when the GPU exposes it, write-combined system RAM otherwise.
            alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                          VMA_ALLOCATION_CREATE_MAPPED_BIT;
            alloc.preferredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            break;
    }

    GpuBuffer buffer;
    VmaAllocationInfo result{};
    check(vmaCreateBuffer(allocator_, &info, &alloc, &buffer.buffer, &buffer.allocation, &result),
          "vmaCreateBuffer");
    buffer.mapped = result.pMappedData;
    buffer.size = size;
    buffer.memory = memory;
    VkMemoryPropertyFlags props = 0;
    vmaGetAllocationMemoryProperties(allocator_, buffer.allocation, &props);
    buffer.device_local = (props & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0;
    if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {
        VkBufferDeviceAddressInfo address{};
        address.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        address.buffer = buffer.buffer;
        buffer.address = vkGetBufferDeviceAddress(device(), &address);
    }
    return buffer;
}

void Gpu::destroy_buffer(GpuBuffer& buffer) noexcept {
    if (buffer.buffer != VK_NULL_HANDLE) vmaDestroyBuffer(allocator_, buffer.buffer, buffer.allocation);
    buffer = GpuBuffer{};
}

void Gpu::flush_buffer(const GpuBuffer& buffer, VkDeviceSize offset, VkDeviceSize size) {
    check(vmaFlushAllocation(allocator_, buffer.allocation, offset, size), "vmaFlushAllocation");
}

void Gpu::invalidate_buffer(const GpuBuffer& buffer, VkDeviceSize offset, VkDeviceSize size) {
    check(vmaInvalidateAllocation(allocator_, buffer.allocation, offset, size),
          "vmaInvalidateAllocation");
}

GpuImage Gpu::create_image(const VkImageCreateInfo& info) {
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO;
    alloc.preferredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    GpuImage image;
    check(vmaCreateImage(allocator_, &info, &alloc, &image.image, &image.allocation, nullptr),
          "vmaCreateImage");
    return image;
}

void Gpu::destroy_image(GpuImage& image) noexcept {
    if (image.image != VK_NULL_HANDLE) vmaDestroyImage(allocator_, image.image, image.allocation);
    image = GpuImage{};
}

std::uint64_t Gpu::completed() const {
    std::uint64_t value = 0;
    check(vkGetSemaphoreCounterValue(device(), timeline_, &value), "vkGetSemaphoreCounterValue");
    return value;
}

void Gpu::wait(std::uint64_t value) const {
    value = std::min(value, submitted_);
    if (value == 0) return;
    VkSemaphoreWaitInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
    info.semaphoreCount = 1;
    info.pSemaphores = &timeline_;
    info.pValues = &value;
    check(vkWaitSemaphores(device(), &info, UINT64_MAX), "vkWaitSemaphores");
}

void Gpu::collect() { deletions_.collect(completed()); }

void Gpu::flush() {
    vkDeviceWaitIdle(device());
    deletions_.flush();
}

}  // namespace pvk
