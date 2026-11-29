#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace pvk {

struct ImageData {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;  ///< tightly packed RGBA8
};

/// Load PNG, JPEG, BMP, TGA, GIF (first frame), PSD, HDR (tonemapped) or PNM as RGBA8.
ImageData load_image(const std::filesystem::path& path);
/// Decode an encoded image held in memory.
ImageData decode_image(const std::uint8_t* data, std::size_t size);

}  // namespace pvk
