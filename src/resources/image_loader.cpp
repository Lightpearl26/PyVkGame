#define STB_IMAGE_IMPLEMENTATION
#define STBI_FAILURE_USERMSG
#include <stb_image.h>

#include <fstream>
#include <iterator>

#include "core/error.hpp"
#include "resources/image_loader.hpp"

namespace pvk {
namespace {

ImageData finish(stbi_uc* pixels, int w, int h, const std::string& what) {
    if (pixels == nullptr) throw Error("Cannot decode image " + what + ": " + stbi_failure_reason());
    ImageData out;
    out.width = static_cast<std::uint32_t>(w);
    out.height = static_cast<std::uint32_t>(h);
    out.rgba.assign(pixels, pixels + std::size_t(w) * std::size_t(h) * 4);
    stbi_image_free(pixels);
    return out;
}

}  // namespace

ImageData load_image(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw Error("Cannot open image file: " + path.string());
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
    int w = 0, h = 0, channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h,
                                            &channels, 4);
    return finish(pixels, w, h, path.string());
}

ImageData decode_image(const std::uint8_t* data, std::size_t size) {
    int w = 0, h = 0, channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &channels, 4);
    return finish(pixels, w, h, "<memory>");
}

}  // namespace pvk
