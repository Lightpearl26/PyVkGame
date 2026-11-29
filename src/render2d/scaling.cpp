#include "render2d/scaling.hpp"

#include <algorithm>
#include <cmath>

namespace pvk {

Viewport compute_viewport(std::uint32_t lw, std::uint32_t lh, std::uint32_t fw, std::uint32_t fh,
                          ScaleMode mode) noexcept {
    Viewport v;
    if (lw == 0 || lh == 0 || fw == 0 || fh == 0) return v;
    if (mode == ScaleMode::Stretch) {
        v.width = fw;
        v.height = fh;
        v.scale_x = float(fw) / float(lw);
        v.scale_y = float(fh) / float(lh);
        return v;
    }
    double scale = std::min(double(fw) / lw, double(fh) / lh);
    if (mode == ScaleMode::Integer && scale >= 1.0) scale = std::floor(scale);
    v.width = std::max<std::uint32_t>(1, std::uint32_t(std::lround(lw * scale)));
    v.height = std::max<std::uint32_t>(1, std::uint32_t(std::lround(lh * scale)));
    v.width = std::min(v.width, fw);
    v.height = std::min(v.height, fh);
    v.x = std::int32_t((fw - v.width) / 2);
    v.y = std::int32_t((fh - v.height) / 2);
    v.scale_x = float(v.width) / float(lw);
    v.scale_y = float(v.height) / float(lh);
    return v;
}

std::pair<float, float> framebuffer_to_logical(const Viewport& v, float x, float y) noexcept {
    if (v.scale_x <= 0.0f || v.scale_y <= 0.0f) return {x, y};
    return {(x - float(v.x)) / v.scale_x, (y - float(v.y)) / v.scale_y};
}

}  // namespace pvk
