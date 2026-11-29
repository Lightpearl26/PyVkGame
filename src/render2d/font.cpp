#include "render2d/font.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>

#include "core/error.hpp"
#include "resources/resources.hpp"

namespace pvk {
namespace {

constexpr std::uint32_t kInitialAtlas = 512;
constexpr std::uint32_t kMaxAtlas = 4096;
constexpr std::uint32_t kPadding = 1;

std::mutex g_ft_mutex;
FT_Library g_ft = nullptr;
int g_ft_users = 0;

FT_Library acquire_freetype() {
    std::lock_guard lock(g_ft_mutex);
    if (g_ft_users++ == 0 && FT_Init_FreeType(&g_ft) != 0) {
        g_ft_users = 0;
        throw Error("FreeType initialisation failed");
    }
    return g_ft;
}

void release_freetype() {
    std::lock_guard lock(g_ft_mutex);
    if (--g_ft_users == 0) {
        FT_Done_FreeType(g_ft);
        g_ft = nullptr;
    }
}

bool is_space(char32_t c) { return c == U' ' || c == U'\t'; }

}  // namespace

std::u32string decode_utf8(std::string_view s) {
    std::u32string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        char32_t cp = 0;
        std::size_t extra = 0;
        if (c < 0x80) { cp = c; }
        else if ((c >> 5) == 0x6) { cp = c & 0x1F; extra = 1; }
        else if ((c >> 4) == 0xE) { cp = c & 0x0F; extra = 2; }
        else if ((c >> 3) == 0x1E) { cp = c & 0x07; extra = 3; }
        else { out.push_back(0xFFFD); ++i; continue; }
        if (i + extra >= s.size()) {  // truncated sequence at the end
            out.push_back(0xFFFD);
            break;
        }
        bool ok = true;
        for (std::size_t k = 1; k <= extra; ++k) {
            const auto cc = static_cast<unsigned char>(s[i + k]);
            if ((cc >> 6) != 0x2) { ok = false; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (!ok) { out.push_back(0xFFFD); ++i; continue; }
        out.push_back(cp);
        i += extra + 1;
    }
    return out;
}

Font::Font(std::shared_ptr<ResourceManager> resources, const std::filesystem::path& path, int size)
    : resources_(std::move(resources)) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw Error("Cannot open font file: " + path.string());
    data_.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    init(size);
}

Font::Font(std::shared_ptr<ResourceManager> resources, std::vector<std::uint8_t> data, int size)
    : resources_(std::move(resources)), data_(std::move(data)) {
    init(size);
}

void Font::init(int size) {
    if (size <= 0 || size > 1024) throw Error("Font size must be between 1 and 1024 pixels");
    FT_Library ft = acquire_freetype();
    if (FT_New_Memory_Face(ft, data_.data(), static_cast<FT_Long>(data_.size()), 0, &face_) != 0) {
        release_freetype();
        throw Error("Not a font file FreeType can read");
    }
    if (FT_Set_Pixel_Sizes(face_, 0, static_cast<FT_UInt>(size)) != 0) {
        FT_Done_Face(face_);
        release_freetype();
        throw Error("This font has no " + std::to_string(size) + " px size");
    }
    size_ = size;
    ascender_ = std::ceil(face_->size->metrics.ascender / 64.0f);
    descender_ = std::floor(face_->size->metrics.descender / 64.0f);
    line_height_ = std::ceil(face_->size->metrics.height / 64.0f);
    has_kerning_ = FT_HAS_KERNING(face_);

    try {
        add_page();
    } catch (...) {
        FT_Done_Face(face_);
        release_freetype();
        throw;
    }
}

namespace {
std::vector<std::uint8_t> blank_atlas(std::uint32_t w, std::uint32_t h) {
    // White RGB with zero alpha: glyphs only write alpha.
    std::vector<std::uint8_t> atlas(std::size_t(w) * h * 4, 0);
    for (std::size_t i = 0; i < atlas.size(); i += 4) atlas[i] = atlas[i + 1] = atlas[i + 2] = 255;
    return atlas;
}
}  // namespace

void Font::add_page() {
    if (pages_.size() >= kMaxPages)
        throw Error("Font atlas is full (" + family() + ", " + std::to_string(kMaxPages) +
                    " pages of " + std::to_string(kMaxAtlas) + "x" + std::to_string(kMaxAtlas) + ")");
    if (!pages_.empty()) pages_.back().sealed = true;
    Page page;
    page.w = page.h = kInitialAtlas;
    page.atlas = blank_atlas(page.w, page.h);
    page.texture =
        resources_->create_texture(page.w, page.h, TextureFormat::Rgba8Unorm, page.atlas.data());
    pages_.push_back(std::move(page));
    // Earlier pages are complete: upload what's left, then free their CPU copies.
    flush();
}

Font::~Font() {
    if (resources_)
        for (const Page& page : pages_) resources_->destroy_texture(page.texture);
    if (face_ != nullptr) {
        FT_Done_Face(face_);
        release_freetype();
    }
}

std::string Font::family() const {
    std::string name = face_->family_name ? face_->family_name : "";
    if (face_->style_name && *face_->style_name) name += std::string(" ") + face_->style_name;
    return name;
}

void Font::mark_dirty(Page& page, std::uint32_t x, std::uint32_t y, std::uint32_t w,
                      std::uint32_t h) {
    if (!page.dirty) {
        page.dirty_x0 = x; page.dirty_y0 = y; page.dirty_x1 = x + w; page.dirty_y1 = y + h;
        page.dirty = true;
    } else {
        page.dirty_x0 = std::min(page.dirty_x0, x);
        page.dirty_y0 = std::min(page.dirty_y0, y);
        page.dirty_x1 = std::max(page.dirty_x1, x + w);
        page.dirty_y1 = std::max(page.dirty_y1, y + h);
    }
}

bool Font::allocate(Page& page, std::uint32_t w, std::uint32_t h, std::uint32_t& x,
                    std::uint32_t& y) {
    const std::uint32_t pw = w + kPadding, ph = h + kPadding;
    if (page.shelf_x + pw > page.w) {  // next shelf
        page.shelf_y += page.shelf_h;
        page.shelf_x = 0;
        page.shelf_h = 0;
    }
    if (page.shelf_y + ph > page.h || pw > page.w) return false;
    x = page.shelf_x;
    y = page.shelf_y;
    page.shelf_x += pw;
    page.shelf_h = std::max(page.shelf_h, ph);
    return true;
}

void Font::grow_page(Page& page) {
    const std::uint32_t new_w = page.w * 2, new_h = page.h * 2;
    std::vector<std::uint8_t> bigger = blank_atlas(new_w, new_h);
    for (std::uint32_t row = 0; row < page.h; ++row) {
        std::memcpy(&bigger[std::size_t(row) * new_w * 4], &page.atlas[std::size_t(row) * page.w * 4],
                    std::size_t(page.w) * 4);
    }
    const Handle old = page.texture;
    page.texture = resources_->create_texture(new_w, new_h, TextureFormat::Rgba8Unorm, bigger.data());
    resources_->destroy_texture(old);
    page.atlas = std::move(bigger);
    // The existing shelves stay valid; continue packing below them.
    page.shelf_y += page.shelf_h;
    page.shelf_x = 0;
    page.shelf_h = 0;
    page.w = new_w;
    page.h = new_h;
    page.dirty = false;  // the new texture was created with the full CPU copy
}

const Font::Glyph& Font::glyph(char32_t cp) {
    if (auto it = glyphs_.find(cp); it != glyphs_.end()) return it->second;
    Glyph g;
    g.index = FT_Get_Char_Index(face_, cp);
    if (FT_Load_Glyph(face_, g.index, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT) != 0) {
        FT_Load_Glyph(face_, 0, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT);  // .notdef
        g.index = 0;
    }
    const FT_GlyphSlot slot = face_->glyph;
    const FT_Bitmap& bm = slot->bitmap;
    g.w = bm.width;
    g.h = bm.rows;
    g.bearing_x = static_cast<float>(slot->bitmap_left);
    g.bearing_y = static_cast<float>(slot->bitmap_top);
    g.advance = slot->advance.x / 64.0f;
    if (g.w > 0 && g.h > 0) {
        if (g.w + kPadding > kMaxAtlas || g.h + kPadding > kMaxAtlas)
            throw Error("Glyph is larger than a font atlas page (" + family() + ")");
        // Glyph bitmaps are copied out of FreeType's slot before add_page() could run
        // anything else on the face.
        const std::uint32_t pitch = static_cast<std::uint32_t>(std::abs(bm.pitch));
        std::vector<std::uint8_t> bitmap(std::size_t(pitch) * g.h);
        for (std::uint32_t row = 0; row < g.h; ++row)
            std::memcpy(&bitmap[std::size_t(row) * pitch], bm.buffer + std::ptrdiff_t(row) * bm.pitch, g.w);
        for (;;) {
            Page& page = pages_.back();
            if (allocate(page, g.w, g.h, g.x, g.y)) break;
            if (page.w < kMaxAtlas) grow_page(page);
            else add_page();
        }
        g.page = static_cast<std::uint32_t>(pages_.size() - 1);
        Page& page = pages_.back();
        for (std::uint32_t row = 0; row < g.h; ++row) {
            const std::uint8_t* src = &bitmap[std::size_t(row) * pitch];
            std::uint8_t* dst = &page.atlas[(std::size_t(g.y + row) * page.w + g.x) * 4];
            for (std::uint32_t col = 0; col < g.w; ++col) dst[col * 4 + 3] = src[col];
        }
        mark_dirty(page, g.x, g.y, g.w, g.h);
    }
    return glyphs_.emplace(cp, g).first->second;
}

float Font::kerning(std::uint32_t left, std::uint32_t right) const {
    if (!has_kerning_ || left == 0 || right == 0) return 0.0f;
    FT_Vector k{};
    FT_Get_Kerning(face_, left, right, FT_KERNING_DEFAULT, &k);
    return k.x / 64.0f;
}

float Font::line_width(std::u32string_view line) {
    float x = 0.0f;
    std::uint32_t prev = 0;
    for (char32_t c : line) {
        const Glyph& g = glyph(c);
        x += kerning(prev, g.index) + g.advance;
        prev = g.index;
    }
    return x;
}

std::vector<std::u32string> Font::wrap(std::u32string_view text, float max_width) {
    std::vector<std::u32string> lines;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find(U'\n', start);
        if (end == std::u32string_view::npos) end = text.size();
        std::u32string_view paragraph = text.substr(start, end - start);
        if (max_width <= 0.0f || line_width(paragraph) <= max_width) {
            lines.emplace_back(paragraph);
        } else {
            // Greedy word wrap; words wider than the line are split by character.
            std::u32string current;
            std::size_t i = 0;
            while (i < paragraph.size()) {
                std::size_t word_end = i;
                while (word_end < paragraph.size() && !is_space(paragraph[word_end])) ++word_end;
                std::u32string word(paragraph.substr(i, word_end - i));
                std::u32string candidate = current.empty() ? word : current + U' ' + word;
                if (line_width(candidate) <= max_width) {
                    current = std::move(candidate);
                } else if (!current.empty() && line_width(word) <= max_width) {
                    lines.push_back(std::move(current));
                    current = std::move(word);
                } else {
                    // The word alone is wider than a line: start it on a fresh line, then
                    // split it by character.
                    if (!current.empty()) {
                        lines.push_back(std::move(current));
                        current.clear();
                    }
                    for (char32_t c : word) {
                        std::u32string next = current + c;
                        if (!current.empty() && line_width(next) > max_width) {
                            lines.push_back(std::move(current));
                            current = std::u32string(1, c);
                        } else {
                            current = std::move(next);
                        }
                    }
                }
                i = word_end;
                while (i < paragraph.size() && is_space(paragraph[i])) ++i;
            }
            lines.push_back(std::move(current));
        }
        if (end == text.size()) break;
        start = end + 1;
    }
    return lines;
}

TextLayout Font::layout(std::u32string_view text, const TextOptions& options) {
    TextLayout out;
    const std::vector<std::u32string> lines = wrap(text, options.max_width);
    std::vector<float> widths;
    widths.reserve(lines.size());
    for (const auto& l : lines) {
        widths.push_back(line_width(l));
        out.width = std::max(out.width, widths.back());
    }
    const float box = (options.max_width > 0.0f && options.align != TextAlign::Left)
                          ? options.max_width
                          : out.width;
    if (options.align != TextAlign::Left) out.width = std::max(out.width, box);
    const float step = std::round(line_height_ * options.line_spacing);

    for (std::size_t li = 0; li < lines.size(); ++li) {
        float x = 0.0f;
        if (options.align == TextAlign::Center) x = std::floor((box - widths[li]) * 0.5f);
        else if (options.align == TextAlign::Right) x = box - widths[li];
        const float baseline = float(li) * step + ascender_;
        std::uint32_t prev = 0;
        for (char32_t c : lines[li]) {
            const Glyph& g = glyph(c);
            x += kerning(prev, g.index);
            if (g.w > 0 && g.h > 0) {
                PlacedGlyph p;
                p.x = std::round(x + g.bearing_x);
                p.y = baseline - g.bearing_y;
                p.w = float(g.w);
                p.h = float(g.h);
                p.u0 = float(g.x);  // texels for now, normalised below
                p.v0 = float(g.y);
                p.u1 = float(g.x + g.w);
                p.v1 = float(g.y + g.h);
                p.page = g.page;
                out.glyphs.push_back(p);
            }
            x += g.advance;
            prev = g.index;
        }
    }
    // Normalise once at the end: a page may have grown while rasterising.
    for (PlacedGlyph& p : out.glyphs) {
        const Page& page = pages_[p.page];
        p.u0 /= float(page.w);
        p.u1 /= float(page.w);
        p.v0 /= float(page.h);
        p.v1 /= float(page.h);
    }
    out.lines = lines.size();
    out.height = lines.empty() ? 0.0f : float(lines.size() - 1) * step + line_height_;
    return out;
}

void Font::preload(std::u32string_view text) {
    for (char32_t c : text) glyph(c);
}

void Font::flush() {
    for (Page& page : pages_) {
        if (page.dirty) {
            const std::uint32_t w = page.dirty_x1 - page.dirty_x0, h = page.dirty_y1 - page.dirty_y0;
            resources_->update_texture_region(
                page.texture, page.dirty_x0, page.dirty_y0, w, h,
                &page.atlas[(std::size_t(page.dirty_y0) * page.w + page.dirty_x0) * 4],
                std::size_t(page.w) * 4);
            page.dirty = false;
        }
        if (page.sealed && !page.atlas.empty()) {  // full and uploaded: free the CPU copy
            page.atlas.clear();
            page.atlas.shrink_to_fit();
        }
    }
}

}  // namespace pvk
