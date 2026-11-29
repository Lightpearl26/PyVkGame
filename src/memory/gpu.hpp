#pragma once

#include <cstddef>
#include <cstdint>

#include <vulkan/vulkan_core.h>

#include "memory/deletion_queue.hpp"

struct VmaAllocator_T;
struct VmaAllocation_T;
using VmaAllocator = VmaAllocator_T*;
using VmaAllocation = VmaAllocation_T*;

namespace pvk {

class Context;

enum class MemoryUsage : std::uint8_t {
    GpuOnly,   ///< Device-local, not mappable.
    Upload,    ///< Host-visible, written sequentially by the CPU (staging, per-frame data).
    Readback,  ///< Host-visible and cached, read by the CPU.
    Shared,    ///< Host-visible and cached (CPU reads are fast); usually system RAM, so
               ///< the GPU reaches it over PCIe.
    Dynamic,   ///< Host-visible, written sequentially by the CPU, preferably device-local
               ///< (resizable BAR): fast GPU reads, slow CPU reads.
};

struct GpuBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    void* mapped = nullptr;  ///< Persistently mapped pointer (host-visible usages only).
    VkDeviceSize size = 0;
    VkDeviceAddress address = 0;  ///< Valid when created with SHADER_DEVICE_ADDRESS usage.
    MemoryUsage memory = MemoryUsage::GpuOnly;  ///< what it was created with
    bool device_local = false;  ///< the allocation landed in device-local memory
};

struct GpuImage {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
};

/// Allocator, GPU timeline and deferred deletion shared by every resource.
///
/// Timeline: every queue submission made by the renderer signals the next value.
/// A resource destroyed by the user is retired at `retire_value()`: it is freed only after
/// the GPU has finished every submission that may reference it.
class Gpu {
public:
    explicit Gpu(const Context& context);
    ~Gpu();
    Gpu(const Gpu&) = delete;
    Gpu& operator=(const Gpu&) = delete;

    [[nodiscard]] const Context& context() const noexcept { return context_; }
    [[nodiscard]] VkDevice device() const noexcept;
    [[nodiscard]] VmaAllocator allocator() const noexcept { return allocator_; }

    GpuBuffer create_buffer(VkDeviceSize size, VkBufferUsageFlags usage, MemoryUsage memory);
    void destroy_buffer(GpuBuffer& buffer) noexcept;
    /// Make CPU writes to a mapped buffer visible to the GPU (no-op on coherent memory).
    void flush_buffer(const GpuBuffer& buffer, VkDeviceSize offset = 0, VkDeviceSize size = VK_WHOLE_SIZE);
    /// Make GPU writes visible to the CPU before reading a mapped buffer.
    void invalidate_buffer(const GpuBuffer& buffer, VkDeviceSize offset = 0,
                    VkDeviceSize size = VK_WHOLE_SIZE);
    GpuImage create_image(const VkImageCreateInfo& info);
    void destroy_image(GpuImage& image) noexcept;

    // ---- timeline ----------------------------------------------------------
    [[nodiscard]] VkSemaphore timeline() const noexcept { return timeline_; }
    /// Value the next submission will signal.
    [[nodiscard]] std::uint64_t next_value() const noexcept { return submitted_ + 1; }
    /// Call after a submission that signalled next_value().
    void mark_submitted() noexcept { ++submitted_; }
    [[nodiscard]] std::uint64_t submitted() const noexcept { return submitted_; }
    [[nodiscard]] std::uint64_t completed() const;
    /// Block until the timeline reaches `value` (at most the submitted value).
    void wait(std::uint64_t value) const;
    /// Safe value for retiring a resource that the current/previous frames may use.
    [[nodiscard]] std::uint64_t retire_value() const noexcept { return submitted_ + 1; }

    // ---- deferred deletion -------------------------------------------------
    void defer(std::function<void()> destroy) { deletions_.push(retire_value(), std::move(destroy)); }
    void defer_at(std::uint64_t value, std::function<void()> destroy) {
        deletions_.push(value, std::move(destroy));
    }
    /// Destroy everything the GPU has finished with.
    void collect();
    /// Wait for the GPU, then destroy every pending resource.
    void flush();
    [[nodiscard]] std::size_t pending_deletions() const noexcept { return deletions_.size(); }

private:
    const Context& context_;
    VmaAllocator allocator_ = nullptr;
    VkSemaphore timeline_ = VK_NULL_HANDLE;
    std::uint64_t submitted_ = 0;
    DeletionQueue deletions_;
};

}  // namespace pvk
