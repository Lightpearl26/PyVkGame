#pragma once

#include <cstdint>
#include <utility>

namespace pvk {

enum class ScaleMode : std::uint8_t {
    Fit,      ///< Largest size that keeps the aspect ratio; letterbox the rest.
    Integer,  ///< Largest whole-number scale (crisp pixel art); falls back to Fit when < 1.
    Stretch,  ///< Fill the window, ignoring the aspect ratio.
    Dlss,     ///< Like Fit, upscaled by NVIDIA DLSS when available (else a plain Fit).
    Upscale,  ///< Like Fit, drawn by PyVkGame's edge-adaptive upscaler with sharpening.
};

/// Where the logical canvas lands in the framebuffer, in framebuffer pixels.
struct Viewport {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    float scale_x = 1.0f;  ///< framebuffer pixels per logical pixel
    float scale_y = 1.0f;
};

Viewport compute_viewport(std::uint32_t logical_w, std::uint32_t logical_h, std::uint32_t fb_w,
                          std::uint32_t fb_h, ScaleMode mode) noexcept;

/// Map a framebuffer position to logical coordinates (may fall outside the canvas).
std::pair<float, float> framebuffer_to_logical(const Viewport& v, float x, float y) noexcept;

}  // namespace pvk
