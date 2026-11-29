#include "render2d/sprite_batch.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "frame/renderer.hpp"

namespace pvk {

std::uint32_t pack_color(float r, float g, float b, float a) noexcept {
    auto q = [](float v) {
        return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
    };
    return q(r) | (q(g) << 8) | (q(b) << 16) | (q(a) << 24);
}

template <std::size_t Frames>
SpriteInstance* SpriteBuffers<Frames>::reserve(std::uint32_t frame, std::size_t count,
                                               std::size_t keep) {
    GpuBuffer& buffer = buffers_[frame];
    const VkDeviceSize needed = std::max<VkDeviceSize>(count, 1) * sizeof(SpriteInstance);
    if (buffer.size < needed) {
        VkDeviceSize size = std::max<VkDeviceSize>(needed, 4096 * sizeof(SpriteInstance));
        size = std::max(size, needed * 2);  // few regrowths: each one copies what's there
        // Dynamic: host-visible VRAM when the GPU has resizable BAR, written once per
        // frame and read by the vertex shader.
        GpuBuffer bigger = gpu_.create_buffer(
            size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            MemoryUsage::Dynamic);
        if (keep > 0 && buffer.mapped != nullptr)  // rare: only while the buffer grows
            std::memcpy(bigger.mapped, buffer.mapped, keep * sizeof(SpriteInstance));
        // The old buffer belongs to a frame whose fence was waited: safe to free now.
        gpu_.destroy_buffer(buffer);
        buffer = bigger;
    }
    return static_cast<SpriteInstance*>(buffer.mapped);
}

template <std::size_t Frames>
VkDeviceAddress SpriteBuffers<Frames>::finish(std::uint32_t frame, std::size_t count) {
    GpuBuffer& buffer = buffers_[frame];
    if (count > 0) gpu_.flush_buffer(buffer, 0, count * sizeof(SpriteInstance));
    return buffer.address;
}

template class SpriteBuffers<Renderer::kFramesInFlight>;

}  // namespace pvk
