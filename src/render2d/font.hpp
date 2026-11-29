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
    std::uint32_t page = 0;  ///< atlas page holding the glyph (Font::texture(page))
};

struct TextLayout {
    std::vector<PlacedGlyph> glyphs;
    float width = 0.0f;   ///< widest line (or max_width when wrapping with centre/right alignment)
    float height = 0.0f;  ///< number of lines × line height
    std::size_t lines = 0;
};

/// UTF-8 → code points (invalid bytes become U+FFFD).
std::u32string decode_utf8(std::string_view text);

/// A FreeType face at one pixel size, with glyph atlas textures filled on demand.
///
/// Glyphs are packed into pages. The newest page grows from 512² up to 4096²; when it is
/// full a new page starts, and the CPU copy of the full page is dropped once uploaded.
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
    /// Texture of atlas page `page` (0 = the first one).
    [[nodiscard]] Handle texture(std::size_t page = 0) const noexcept {
        return page < pages_.size() ? pages_[page].texture : Handle{};
    }
    [[nodiscard]] std::size_t page_count() const noexcept { return pages_.size(); }
    /// Size of the newest page.
    [[nodiscard]] std::uint32_t atlas_width() const noexcept { return pages_.back().w; }
    [[nodiscard]] std::uint32_t atlas_height() const noexcept { return pages_.back().h; }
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

    static constexpr std::size_t kMaxPages = 32;

private:
    struct Glyph {
        std::uint32_t x = 0, y = 0, w = 0, h = 0;  ///< atlas texels
        float bearing_x = 0, bearing_y = 0, advance = 0;
        std::uint32_t index = 0;  ///< FreeType glyph index
        std::uint32_t page = 0;
    };
    struct Page {
        std::vector<std::uint8_t> atlas;  ///< CPU copy, RGBA8 (dropped once the page is full)
        std::uint32_t w = 0, h = 0;
        std::uint32_t shelf_x = 0, shelf_y = 0, shelf_h = 0;
        Handle texture;
        bool dirty = false;
        bool sealed = false;  ///< full: no more glyphs, free the CPU copy after upload
        std::uint32_t dirty_x0 = 0, dirty_y0 = 0, dirty_x1 = 0, dirty_y1 = 0;
    };

    void init(int size);
    const Glyph& glyph(char32_t cp);
    float kerning(std::uint32_t left_index, std::uint32_t right_index) const;
    void add_page();
    bool allocate(Page& page, std::uint32_t w, std::uint32_t h, std::uint32_t& x, std::uint32_t& y);
    void grow_page(Page& page);
    static void mark_dirty(Page& page, std::uint32_t x, std::uint32_t y, std::uint32_t w,
                           std::uint32_t h);

    std::shared_ptr<ResourceManager> resources_;
    std::vector<std::uint8_t> data_;  ///< font file bytes when loaded from memory
    FT_FaceRec_* face_ = nullptr;
    int size_ = 0;
    float line_height_ = 0, ascender_ = 0, descender_ = 0;
    bool has_kerning_ = false;

    std::unordered_map<char32_t, Glyph> glyphs_;
    std::vector<Page> pages_;
};

}  // namespace pvk
