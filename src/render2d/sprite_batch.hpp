#pragma once

#include <array>
#include <cstdint>

#include <vulkan/vulkan_core.h>

#include "memory/gpu.hpp"

namespace pvk {

enum class SpriteShape : std::uint8_t { Texture = 0, Ellipse = 1, Ring = 2 };

/// One sprite as the GPU reads it. Must match `Sprite` in shaders/builtin/sprite_common.glsl.
struct SpriteInstance {
    float pos[2];       ///< world position of the pivot
    float size[2];      ///< pixels
    float uv[4];        ///< u0, v0, u1, v1
    float origin[2];    ///< pivot inside the sprite (0..1)
    float rotation;     ///< radians
    std::uint32_t color;          ///< RGBA8 sRGB (r in the low byte)
    std::uint32_t texture;        ///< bindless index
    std::uint32_t sampler_shape;  ///< sampler | shape << 8
    float param;        ///< ring thickness (pixels)
    float reserved;
};
static_assert(sizeof(SpriteInstance) == 64, "SpriteInstance must stay 64 bytes");

struct Camera {
    float x = 0.0f;  ///< scroll: world position shown at the target's top-left (zoom 1, no rotation)
    float y = 0.0f;
    float zoom = 1.0f;
    float rotation = 0.0f;  ///< radians, around the target centre
    friend bool operator==(const Camera&, const Camera&) = default;
};

/// Push constants of the built-in sprite shaders (std430, 32 bytes).
struct SpritePush {
    VkDeviceAddress sprites;
    float target_size[2];
    float camera_pos[2];
    float camera_zoom;
    float camera_rotation;
};
static_assert(sizeof(SpritePush) == 32);

/// Pack a straight-alpha sRGB colour (components 0..1) to RGBA8.
std::uint32_t pack_color(float r, float g, float b, float a) noexcept;
constexpr std::uint32_t sampler_shape(std::uint32_t sampler, SpriteShape shape) noexcept {
    return (sampler & 0xFFu) | (static_cast<std::uint32_t>(shape) << 8);
}

/// Per-frame-in-flight instance buffers, host-mapped and grown on demand.
///
/// Sprites are written straight into the mapped buffer of the frame being built (one copy
/// from the caller's data, none at submit time). The buffer for `frame` must no longer be
/// in use by the GPU (its fence was waited in begin_frame).
template <std::size_t Frames>
class SpriteBuffers {
public:
    explicit SpriteBuffers(Gpu& gpu) : gpu_(gpu) {}
    ~SpriteBuffers() {
        for (auto& b : buffers_) gpu_.destroy_buffer(b);
    }
    SpriteBuffers(const SpriteBuffers&) = delete;
    SpriteBuffers& operator=(const SpriteBuffers&) = delete;

    /// Make frame `frame`'s buffer hold at least `count` sprites, keeping the first `keep`
    /// (copied over when the buffer grows). Returns the mapped base pointer, valid until
    /// the next reserve().
    SpriteInstance* reserve(std::uint32_t frame, std::size_t count, std::size_t keep);
    /// Make the first `count` sprites of the frame visible to the GPU; returns the buffer's
    /// device address (0 when nothing was ever reserved).
    VkDeviceAddress finish(std::uint32_t frame, std::size_t count);
    [[nodiscard]] std::size_t capacity(std::uint32_t frame) const noexcept {
        return buffers_[frame].size / sizeof(SpriteInstance);
    }

private:
    Gpu& gpu_;
    std::array<GpuBuffer, Frames> buffers_{};
};

}  // namespace pvk
