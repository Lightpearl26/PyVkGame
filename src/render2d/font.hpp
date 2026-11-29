#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "resources/slot_table.hpp"

struct FT_FaceRec_;

namespace pvk {

class ResourceManager;

enum class TextAlign : std::uint8_t { Left, Center, Right };

struct TextOptions {
    float max_width = 0.0f;     ///< wrap lines longer than this (0 = no wrapping)
    TextAlign align = TextAlign::Left;
    float line_spacing = 1.0f;  ///< multiplier of the font's line height
};

/// A glyph placed by layout(): screen rectangle (pixels) and atlas rectangle (texels).
struct PlacedGlyph {
    float x, y, w, h;
    float u0, v0, u1, v1;
};

struct TextLayout {
    std::vector<PlacedGlyph> glyphs;
    float width = 0.0f;   ///< widest line (or max_width when wrapping with centre/right alignment)
    float height = 0.0f;  ///< number of lines × line height
    std::size_t lines = 0;
};

/// UTF-8 → code points (invalid bytes become U+FFFD).
std::u32string decode_utf8(std::string_view text);

/// A FreeType face at one pixel size, with a glyph atlas texture filled on demand.
class Font {
public:
    Font(std::shared_ptr<ResourceManager> resources, const std::filesystem::path& path, int size);
    Font(std::shared_ptr<ResourceManager> resources, std::vector<std::uint8_t> data, int size);
    ~Font();
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;

    [[nodiscard]] int size() const noexcept { return size_; }
    [[nodiscard]] float line_height() const noexcept { return line_height_; }
    [[nodiscard]] float ascender() const noexcept { return ascender_; }
    [[nodiscard]] float descender() const noexcept { return descender_; }
    [[nodiscard]] std::string family() const;
    [[nodiscard]] Handle texture() const noexcept { return texture_; }
    [[nodiscard]] std::uint32_t atlas_width() const noexcept { return atlas_w_; }
    [[nodiscard]] std::uint32_t atlas_height() const noexcept { return atlas_h_; }
    [[nodiscard]] std::size_t glyph_count() const noexcept { return glyphs_.size(); }

    /// Lines after word wrapping (max_width <= 0: split on '\n' only).
    std::vector<std::u32string> wrap(std::u32string_view text, float max_width);
    /// Width of a single line (no wrapping), including kerning.
    float line_width(std::u32string_view line);
    /// Place glyphs with the top-left of the text box at (0, 0).
    TextLayout layout(std::u32string_view text, const TextOptions& options);
    /// Rasterise every glyph of `text` now (avoids hitches later).
    void preload(std::u32string_view text);
    /// Upload newly rasterised glyphs (called by the renderer before drawing).
    void flush();

private:
    struct Glyph {
        std::uint32_t x = 0, y = 0, w = 0, h = 0;  ///< atlas texels
        float bearing_x = 0, bearing_y = 0, advance = 0;
        std::uint32_t index = 0;  ///< FreeType glyph index
    };

    void init(int size);
    const Glyph& glyph(char32_t cp);
    float kerning(std::uint32_t left_index, std::uint32_t right_index) const;
    bool allocate(std::uint32_t w, std::uint32_t h, std::uint32_t& x, std::uint32_t& y);
    void grow_atlas();
    void mark_dirty(std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h);

    std::shared_ptr<ResourceManager> resources_;
    std::vector<std::uint8_t> data_;  ///< font file bytes when loaded from memory
    FT_FaceRec_* face_ = nullptr;
    int size_ = 0;
    float line_height_ = 0, ascender_ = 0, descender_ = 0;
    bool has_kerning_ = false;

    std::unordered_map<char32_t, Glyph> glyphs_;
    std::vector<std::uint8_t> atlas_;  ///< CPU copy, RGBA8
    std::uint32_t atlas_w_ = 0, atlas_h_ = 0;
    std::uint32_t shelf_x_ = 0, shelf_y_ = 0, shelf_h_ = 0;
    Handle texture_;
    bool dirty_ = false;
    std::uint32_t dirty_x0_ = 0, dirty_y0_ = 0, dirty_x1_ = 0, dirty_y1_ = 0;
    bool full_upload_ = false;
};

}  // namespace pvk
