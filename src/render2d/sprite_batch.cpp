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
VkDeviceAddress SpriteBuffers<Frames>::upload(std::uint32_t frame, const SpriteInstance* data,
                                              std::size_t count) {
    GpuBuffer& buffer = buffers_[frame];
    const VkDeviceSize needed = std::max<VkDeviceSize>(count, 1) * sizeof(SpriteInstance);
    if (buffer.size < needed) {
        // The old buffer belongs to a frame whose fence was waited: safe to free now.
        gpu_.destroy_buffer(buffer);
        VkDeviceSize size = std::max<VkDeviceSize>(needed, 4096 * sizeof(SpriteInstance));
        size = std::max(size, needed + needed / 2);
        buffer = gpu_.create_buffer(size,
                                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                    MemoryUsage::Upload);
    }
    if (count > 0) {
        std::memcpy(buffer.mapped, data, count * sizeof(SpriteInstance));
        gpu_.flush_buffer(buffer, 0, count * sizeof(SpriteInstance));
    }
    return buffer.address;
}

template class SpriteBuffers<Renderer::kFramesInFlight>;

}  // namespace pvk
