// 2D API: render targets, camera, sprites, shapes, fonts and text.
#include <nanobind/nanobind.h>
#include <nanobind/stl/array.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "frame/renderer.hpp"
#include "py_objects.hpp"
#include "render2d/font.hpp"

namespace pvkpy {

using namespace nb::literals;

namespace {

struct PyFont {
    std::shared_ptr<pvk::Font> font;
    pvk::Font& get() const {
        if (!font) throw pvk::Error("Font was released");
        return *font;
    }
};

/// Colours: (r, g, b[, a]) in 0..1, or 0..255 when they are ints and one exceeds 1, or "#rrggbb[aa]".
pvk::Color parse_color(nb::handle value) {
    if (PyUnicode_Check(value.ptr())) {
        std::string s = nb::cast<std::string>(value);
        if (!s.empty() && s[0] == '#') s.erase(0, 1);
        if (s.size() != 6 && s.size() != 8) throw nb::value_error("colour strings look like '#rrggbb' or '#rrggbbaa'");
        auto byte = [&](std::size_t i) { return float(std::stoi(s.substr(i, 2), nullptr, 16)) / 255.0f; };
        return {byte(0), byte(2), byte(4), s.size() == 8 ? byte(6) : 1.0f};
    }
    const std::size_t n = nb::len(value);
    if (n != 3 && n != 4) throw nb::value_error("a colour needs 3 or 4 components");
    bool all_int = true;
    float c[4] = {0, 0, 0, 1};
    for (std::size_t i = 0; i < n; ++i) {
        nb::handle item = value[i];
        if (!PyLong_Check(item.ptr()) || PyBool_Check(item.ptr())) all_int = false;
        c[i] = nb::cast<float>(item);
    }
    // Ints are 0..255 only when one of them exceeds 1, so (1, 1, 1) stays white.
    const bool bytes = all_int && std::any_of(c, c + n, [](float v) { return v > 1.0f; });
    if (n == 3) c[3] = bytes ? 255.0f : 1.0f;
    if (bytes) for (float& v : c) v /= 255.0f;
    return {c[0], c[1], c[2], c[3]};
}

std::uint32_t packed(nb::handle color) {
    if (color.is_none()) return 0xFFFFFFFFu;
    const pvk::Color c = parse_color(color);
    return pvk::pack_color(c.r, c.g, c.b, c.a);
}

struct ResolvedTexture {
    std::uint32_t index = 0;
    float width = 0, height = 0;  ///< 0 when unknown (raw index)
    std::optional<std::array<float, 4>> src;
};

ResolvedTexture resolve_texture(nb::handle obj) {
    ResolvedTexture r;
    if (nb::isinstance<PyTexture>(obj)) {
        const pvk::TextureInfo& info = nb::cast<PyTexture&>(obj).info();
        r.index = info.index;
        r.width = float(info.width);
        r.height = float(info.height);
    } else if (PyLong_Check(obj.ptr())) {
        r.index = nb::cast<std::uint32_t>(obj);
    } else if (nb::hasattr(obj, "texture") && nb::hasattr(obj, "rect")) {  // atlas Region
        r = resolve_texture(obj.attr("texture"));
        nb::object rect = obj.attr("rect");
        r.src = std::array<float, 4>{nb::cast<float>(rect[0]), nb::cast<float>(rect[1]),
                                     nb::cast<float>(rect[2]), nb::cast<float>(rect[3])};
    } else {
        throw nb::type_error("expected a Texture, a texture index or an atlas Region");
    }
    return r;
}

std::uint32_t current_target_index(pvk::Renderer& r) {
    const pvk::Handle t = r.target().is_null() ? r.canvas() : r.target();
    const pvk::TextureInfo* info = r.resources()->texture_info(t);
    return info ? info->index : UINT32_MAX;
}

void fill_shape(pvk::SpriteInstance& s, float x, float y, float w, float h, std::uint32_t color,
                pvk::SpriteShape shape, float param, float rotation, float ox, float oy) {
    s = pvk::SpriteInstance{};
    s.pos[0] = x;
    s.pos[1] = y;
    s.size[0] = w;
    s.size[1] = h;
    s.uv[2] = s.uv[3] = 1.0f;
    s.origin[0] = ox;
    s.origin[1] = oy;
    s.rotation = rotation;
    s.color = color;
    s.texture = pvk::ResourceManager::kWhiteTexture;
    s.sampler_shape = pvk::sampler_shape(pvk::sampler_index(pvk::Filter::Linear, pvk::Wrap::Clamp), shape);
    s.param = param;
}

}  // namespace

void bind_2d(nb::module_& m) {
    nb::enum_<pvk::ScaleMode>(m, "ScaleMode", "How the logical canvas is scaled into the window.")
        .value("FIT", pvk::ScaleMode::Fit, "Keep the aspect ratio, letterbox the rest.")
        .value("INTEGER", pvk::ScaleMode::Integer, "Whole-number scales only (crisp pixel art).")
        .value("STRETCH", pvk::ScaleMode::Stretch, "Fill the window, ignoring the aspect ratio.")
        .value("UPSCALE", pvk::ScaleMode::Upscale,
               "Like FIT, drawn by PyVkGame's edge-adaptive upscaler with sharpening (its own, "
               "in the spirit of AMD FSR 1).")
        .value("DLSS", pvk::ScaleMode::Dlss,
               "Like FIT, upscaled by NVIDIA DLSS when available (Renderer(streamline=True)).");

    nb::enum_<pvk::TextAlign>(m, "TextAlign")
        .value("LEFT", pvk::TextAlign::Left)
        .value("CENTER", pvk::TextAlign::Center)
        .value("RIGHT", pvk::TextAlign::Right);

    nb::class_<pvk::Camera>(m, "Camera",
                            "2D camera: (x, y) scrolls the view (world point at the top-left at "
                            "zoom 1); zoom and rotation apply around the target centre.")
        .def(nb::init<>())
        .def("__init__", [](pvk::Camera* c, float x, float y, float zoom, float rotation) {
                 new (c) pvk::Camera{x, y, zoom, rotation};
             }, "x"_a = 0.0f, "y"_a = 0.0f, "zoom"_a = 1.0f, "rotation"_a = 0.0f)
        .def_rw("x", &pvk::Camera::x)
        .def_rw("y", &pvk::Camera::y)
        .def_rw("zoom", &pvk::Camera::zoom)
        .def_rw("rotation", &pvk::Camera::rotation)
        .def("__eq__", [](const pvk::Camera& a, nb::handle b) -> nb::object {
            if (!nb::isinstance<pvk::Camera>(b)) return nb::borrow(Py_NotImplemented);
            return nb::bool_(a == nb::cast<const pvk::Camera&>(b));
        }, nb::sig("def __eq__(self, other: object) -> bool"))
        .def("__repr__", [](const pvk::Camera& c) {
            char buf[128];
            std::snprintf(buf, sizeof buf, "Camera(x=%g, y=%g, zoom=%g, rotation=%g)", c.x, c.y, c.zoom, c.rotation);
            return std::string(buf);
        });

    nb::class_<PyFont>(m, "Font", "A font at one pixel size; glyphs are rasterised on demand.")
        .def_prop_ro("size", [](const PyFont& f) { return f.get().size(); })
        .def_prop_ro("line_height", [](const PyFont& f) { return f.get().line_height(); })
        .def_prop_ro("ascender", [](const PyFont& f) { return f.get().ascender(); })
        .def_prop_ro("descender", [](const PyFont& f) { return f.get().descender(); })
        .def_prop_ro("family", [](const PyFont& f) { return f.get().family(); })
        .def_prop_ro("glyph_count", [](const PyFont& f) { return f.get().glyph_count(); })
        .def_prop_ro("atlas_size", [](const PyFont& f) {
            return std::make_pair(f.get().atlas_width(), f.get().atlas_height());
        }, "Size of the newest atlas page (pages grow from 512² to 4096²).")
        .def_prop_ro("page_count", [](const PyFont& f) { return f.get().page_count(); },
                     "Atlas pages in use (a new 4096² page starts when the last one is full).")
        .def(
            "measure",
            [](PyFont& f, const std::string& text, float max_width, float line_spacing) {
                pvk::TextOptions o;
                o.max_width = max_width;
                o.line_spacing = line_spacing;
                const pvk::TextLayout l = f.get().layout(pvk::decode_utf8(text), o);
                return std::make_pair(l.width, l.height);
            },
            "text"_a, "max_width"_a = 0.0f, "line_spacing"_a = 1.0f,
            "Size (width, height) of the text box in pixels.")
        .def(
            "wrap",
            [](PyFont& f, const std::string& text, float max_width) {
                std::vector<std::string> out;
                for (const auto& line : f.get().wrap(pvk::decode_utf8(text), max_width))
                    out.push_back(encode_utf8(line));
                return out;
            },
            "text"_a, "max_width"_a, "Split text into lines no wider than max_width.")
        .def("preload", [](PyFont& f, const std::string& text) { f.get().preload(pvk::decode_utf8(text)); },
             "text"_a, "Rasterise these characters now (avoids a hitch the first time they are drawn).")
        .def("release", [](PyFont& f) { f.font.reset(); })
        .def("__repr__", [](const PyFont& f) {
            if (!f.font) return std::string("<Font (released)>");
            return "<Font '" + f.font->family() + "' " + std::to_string(f.font->size()) + "px>";
        });
}

void bind_renderer_2d(nb::class_<pvk::Renderer>& cls) {
    cls.def(
           "create_render_target",
           [](pvk::Renderer& r, std::uint32_t width, std::uint32_t height) {
               auto& rm = r.resources();
               return new PyTexture{rm, rm->create_render_target(width, height)};
           },
           "width"_a, "height"_a, nb::rv_policy::take_ownership,
           "A texture you can draw into with set_target() and then draw like any texture.")
        .def(
            "create_depth_target",
            [](pvk::Renderer& r, std::uint32_t width, std::uint32_t height) {
                auto& rm = r.resources();
                return new PyTexture{rm, rm->create_depth_target(width, height)};
            },
            "width"_a, "height"_a, nb::rv_policy::take_ownership,
            "A depth buffer (D32_SFLOAT, cleared to 1.0) for set_target(target, depth=...). "
            "Shaders can sample it afterwards through pvk_textures[texture.index] (one float): "
            "use texelFetch or Filter.NEAREST (Vulkan does not guarantee linear filtering of "
            "D32 float), and never while it is attached to the current pass (undefined "
            "behaviour).")
        .def(
            "set_target",
            [](pvk::Renderer& r, nb::handle target, nb::handle depth, std::optional<float> clear_depth) {
                pvk::Handle color, depth_handle;
                if (!target.is_none()) {
                    PyTexture& t = nb::cast<PyTexture&>(target);
                    (void)t.info();
                    color = t.handle;
                }
                if (!depth.is_none()) {
                    PyTexture& d = nb::cast<PyTexture&>(depth);
                    (void)d.info();
                    depth_handle = d.handle;
                }
                r.set_target(color, depth_handle, clear_depth);
            },
            "target"_a.none(), "depth"_a.none() = nb::none(), "clear_depth"_a = nb::none(),
            nb::sig("def set_target(self, target: Texture | None, depth: Texture | None = None, "
                    "clear_depth: float | None = None) -> None"),
            "Draw into a render target, or back into the canvas with None. depth: a depth "
            "target of the same size, attached to the passes that follow (pipelines built "
            "with depth_test or depth_write need one; sprites, shapes, text and effects draw "
            "there too, without testing or writing depth). clear_depth (0..1) clears it right "
            "away. Sampling a depth target while it is attached to the current pass is "
            "undefined behaviour; sample it with texelFetch or Filter.NEAREST.")
        .def(
            "clear",
            [](pvk::Renderer& r, nb::handle color) { r.clear_target(parse_color(color)); },
            "color"_a = nb::make_tuple(0.0f, 0.0f, 0.0f, 0.0f), "Clear the current target.")
        .def_prop_rw(
            "camera", [](const pvk::Renderer& r) { return r.camera(); },
            [](pvk::Renderer& r, std::optional<pvk::Camera> c) { r.set_camera(c.value_or(pvk::Camera{})); },
            "Camera for the sprites drawn next (None resets it). Reset at every begin_frame().")
        .def_prop_rw("sprite_blend", &pvk::Renderer::sprite_blend, &pvk::Renderer::set_sprite_blend,
                     "Blend mode for the sprites drawn next.")
        .def(
            "draw_sprite",
            [](pvk::Renderer& r, nb::handle texture, float x, float y, std::optional<float> width,
               std::optional<float> height, std::optional<std::array<float, 4>> src, nb::handle color,
               float rotation, std::array<float, 2> origin, bool flip_x, bool flip_y,
               pvk::Filter filter, pvk::Wrap wrap) {
                ResolvedTexture t = resolve_texture(texture);
                if (src) t.src = src;
                if (t.index == current_target_index(r))
                    throw pvk::Error("Cannot draw a render target into itself");
                float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
                float w = width.value_or(t.width), h = height.value_or(t.height);
                if (t.src) {
                    if (t.width <= 0) throw nb::value_error("src needs a Texture (its size is unknown for a raw index)");
                    const auto& s = *t.src;
                    u0 = s[0] / t.width;
                    v0 = s[1] / t.height;
                    u1 = (s[0] + s[2]) / t.width;
                    v1 = (s[1] + s[3]) / t.height;
                    if (!width) w = s[2];
                    if (!height) h = s[3];
                }
                if (w <= 0 || h <= 0) throw nb::value_error("width and height are needed for a raw texture index");
                if (flip_x) std::swap(u0, u1);
                if (flip_y) std::swap(v0, v1);
                pvk::SpriteInstance& s = *r.push_sprites(1);
                s = pvk::SpriteInstance{};
                s.pos[0] = x + origin[0] * w;  // (x, y) is the unrotated top-left corner
                s.pos[1] = y + origin[1] * h;
                s.size[0] = w;
                s.size[1] = h;
                s.uv[0] = u0;
                s.uv[1] = v0;
                s.uv[2] = u1;
                s.uv[3] = v1;
                s.origin[0] = origin[0];
                s.origin[1] = origin[1];
                s.rotation = rotation;
                s.color = packed(color);
                s.texture = t.index;
                s.sampler_shape = pvk::sampler_shape(pvk::sampler_index(filter, wrap), pvk::SpriteShape::Texture);
            },
            "texture"_a, "x"_a, "y"_a, "width"_a = nb::none(), "height"_a = nb::none(), nb::kw_only(),
            "src"_a = nb::none(), "color"_a = nb::none(), "rotation"_a = 0.0f,
            "origin"_a = std::array<float, 2>{0.0f, 0.0f}, "flip_x"_a = false, "flip_y"_a = false,
            "filter"_a = pvk::Filter::Linear, "wrap"_a = pvk::Wrap::Clamp,
            "Draw a texture (or an atlas Region) with its top-left at (x, y).\n\n"
            "src: (x, y, w, h) texels to draw. width/height default to the src or texture size.\n"
            "origin: pivot for rotation, 0..1 inside the sprite ((0.5, 0.5) = centre).\n"
            "color: tint as (r, g, b[, a]) in 0..1, ints in 0..255 (when one exceeds 1), or '#rrggbb[aa]'.")
        .def(
            "draw_sprites",
            [](pvk::Renderer& r, nb::handle data, std::optional<std::uint32_t> count,
               std::uint32_t first) -> std::size_t {
                if (nb::isinstance<PyBuffer>(data)) {  // sprites already in GPU memory
                    const PyBuffer& b = nb::cast<const PyBuffer&>(data);
                    const std::uint64_t available = b.get().size / sizeof(pvk::SpriteInstance);
                    const std::uint64_t n = count ? *count : (first < available ? available - first : 0);
                    r.draw_sprite_buffer(b.handle, first, static_cast<std::uint32_t>(n));
                    return static_cast<std::size_t>(n);
                }
                if (count || first != 0)
                    throw nb::type_error("count and first only apply when drawing from a Buffer");
                Py_buffer view{};
                if (PyObject_GetBuffer(data.ptr(), &view, PyBUF_C_CONTIGUOUS) != 0) throw nb::python_error();
                const std::size_t bytes = static_cast<std::size_t>(view.len);
                if (bytes % sizeof(pvk::SpriteInstance) != 0) {
                    PyBuffer_Release(&view);
                    throw nb::value_error("sprite data must be a multiple of 64 bytes (use pyvkgame.SPRITE_DTYPE)");
                }
                const std::size_t n = bytes / sizeof(pvk::SpriteInstance);
                try {
                    if (n > 0) std::memcpy(r.push_sprites(n), view.buf, bytes);
                } catch (...) {
                    PyBuffer_Release(&view);
                    throw;
                }
                PyBuffer_Release(&view);
                return n;
            },
            "sprites"_a, "count"_a = nb::none(), "first"_a = 0,
            "Queue many sprites at once from a numpy array of pyvkgame.SPRITE_DTYPE (or raw "
            "64-byte records), copied once into the frame's GPU buffer. Or draw `count` "
            "sprites (default: all) starting at record `first` straight from a Buffer, with "
            "no copy: static scenery, or sprites written by a compute shader. Returns how "
            "many were queued.")
        .def(
            "draw_rect",
            [](pvk::Renderer& r, float x, float y, float w, float h, nb::handle color, float thickness) {
                const std::uint32_t c = packed(color);
                if (thickness <= 0.0f) {
                    fill_shape(*r.push_sprites(1), x, y, w, h, c, pvk::SpriteShape::Texture, 0, 0, 0, 0);
                    return;
                }
                const float t = std::min({thickness, w * 0.5f, h * 0.5f});
                pvk::SpriteInstance* s = r.push_sprites(4);
                fill_shape(s[0], x, y, w, t, c, pvk::SpriteShape::Texture, 0, 0, 0, 0);
                fill_shape(s[1], x, y + h - t, w, t, c, pvk::SpriteShape::Texture, 0, 0, 0, 0);
                fill_shape(s[2], x, y + t, t, h - 2 * t, c, pvk::SpriteShape::Texture, 0, 0, 0, 0);
                fill_shape(s[3], x + w - t, y + t, t, h - 2 * t, c, pvk::SpriteShape::Texture, 0, 0, 0, 0);
            },
            "x"_a, "y"_a, "width"_a, "height"_a, "color"_a, "thickness"_a = 0.0f,
            "Filled rectangle, or an outline when thickness > 0.")
        .def(
            "draw_line",
            [](pvk::Renderer& r, float x1, float y1, float x2, float y2, nb::handle color, float thickness) {
                const float dx = x2 - x1, dy = y2 - y1;
                const float length = std::sqrt(dx * dx + dy * dy);
                if (length <= 0.0f) return;
                fill_shape(*r.push_sprites(1), x1, y1, length, thickness, packed(color),
                           pvk::SpriteShape::Texture, 0, std::atan2(dy, dx), 0.0f, 0.5f);
            },
            "x1"_a, "y1"_a, "x2"_a, "y2"_a, "color"_a, "thickness"_a = 1.0f)
        .def(
            "draw_circle",
            [](pvk::Renderer& r, float cx, float cy, float radius, nb::handle color, float thickness) {
                const auto shape = thickness > 0.0f ? pvk::SpriteShape::Ring : pvk::SpriteShape::Ellipse;
                fill_shape(*r.push_sprites(1), cx, cy, radius * 2, radius * 2, packed(color), shape,
                           thickness, 0, 0.5f, 0.5f);
            },
            "x"_a, "y"_a, "radius"_a, "color"_a, "thickness"_a = 0.0f,
            "Anti-aliased disc centred on (x, y), or a ring when thickness > 0.")
        .def(
            "draw_ellipse",
            [](pvk::Renderer& r, float x, float y, float w, float h, nb::handle color, float thickness) {
                const auto shape = thickness > 0.0f ? pvk::SpriteShape::Ring : pvk::SpriteShape::Ellipse;
                fill_shape(*r.push_sprites(1), x, y, w, h, packed(color), shape, thickness, 0, 0, 0);
            },
            "x"_a, "y"_a, "width"_a, "height"_a, "color"_a, "thickness"_a = 0.0f,
            "Ellipse inscribed in the rectangle (x, y, width, height).")
        .def(
            "load_font",
            [](pvk::Renderer& r, nb::handle path, int size) {
                return PyFont{std::make_shared<pvk::Font>(r.resources(), to_path(path), size)};
            },
            "path"_a, "size"_a, "Load a TTF/OTF font at a pixel size.")
        .def(
            "font_from_bytes",
            [](pvk::Renderer& r, nb::bytes data, int size) {
                std::vector<std::uint8_t> bytes(static_cast<const std::uint8_t*>(data.data()),
                                                static_cast<const std::uint8_t*>(data.data()) + data.size());
                return PyFont{std::make_shared<pvk::Font>(r.resources(), std::move(bytes), size)};
            },
            "data"_a, "size"_a)
        .def(
            "draw_text",
            [](pvk::Renderer& r, PyFont& font, const std::string& text, float x, float y,
               nb::handle color, float max_width, pvk::TextAlign align, float line_spacing) {
                pvk::TextOptions o;
                o.max_width = max_width;
                o.align = align;
                o.line_spacing = line_spacing;
                return r.draw_text(font.get(), pvk::decode_utf8(text), x, y, o, packed(color));
            },
            "font"_a, "text"_a, "x"_a, "y"_a, "color"_a = nb::none(), "max_width"_a = 0.0f,
            "align"_a = pvk::TextAlign::Left, "line_spacing"_a = 1.0f,
            "Draw text with the top-left of its box at (x, y); wraps at max_width when > 0. "
            "Returns (width, height).")
        // ---- logical resolution
        .def_prop_rw(
            "logical_size", [](const pvk::Renderer& r) { return r.logical_size(); },
            [](pvk::Renderer& r, std::optional<std::pair<std::uint32_t, std::uint32_t>> size) {
                r.set_logical_size(size);
            },
            "Canvas size the game draws in. Set None to follow the window size.")
        .def_prop_ro("fixed_logical_size", &pvk::Renderer::fixed_logical_size)
        .def_prop_rw("scale_mode", &pvk::Renderer::scale_mode, &pvk::Renderer::set_scale_mode)
        .def(
            "set_ui_layer",
            [](pvk::Renderer& r, nb::handle target) {
                pvk::Handle handle;
                if (!target.is_none()) {
                    PyTexture& t = nb::cast<PyTexture&>(target);
                    (void)t.info();
                    handle = t.handle;
                }
                r.set_ui_layer(handle);
                nb::find(&r).attr("_ui_layer") = target.is_none() ? nb::none() : nb::borrow(target);
            },
            "target"_a.none(),
            "Draw this render target over the window after the canvas is scaled (and upscaled "
            "by DLSS or UPSCALE), with alpha blending and scale_filter: the UI never goes "
            "through the upscaler. It is not cleared for you. None removes it.")
        .def_prop_ro(
            "ui_layer",
            [](pvk::Renderer& r) -> nb::object {
                nb::object self = nb::find(&r);
                if (r.ui_layer().is_null() || !nb::hasattr(self, "_ui_layer")) return nb::none();
                return self.attr("_ui_layer");
            },
            "The render target given to set_ui_layer(), or None.")
        .def_prop_rw("scale_filter", &pvk::Renderer::scale_filter, &pvk::Renderer::set_scale_filter,
                     "Filter used when scaling the canvas into the window.")
        .def_prop_rw(
            "letterbox_color",
            [](const pvk::Renderer& r) {
                const pvk::Color c = r.letterbox_color();
                return nb::make_tuple(c.r, c.g, c.b, c.a);
            },
            [](pvk::Renderer& r, nb::handle c) { r.set_letterbox_color(parse_color(c)); })
        .def_prop_ro("viewport", [](const pvk::Renderer& r) {
            const pvk::Viewport v = r.viewport();
            return nb::make_tuple(v.x, v.y, v.width, v.height);
        }, "(x, y, width, height) of the canvas inside the window, in framebuffer pixels.")
        .def("window_to_logical", &pvk::Renderer::window_to_logical, "x"_a, "y"_a,
             "Convert window coordinates (e.g. the mouse position) to logical coordinates.")
        .def_prop_ro("frame_stats", [](const pvk::Renderer& r) {
            const pvk::FrameStats& s = r.last_frame_stats();
            nb::dict d;
            d["sprites"] = s.sprites;
            d["draw_calls"] = s.draw_calls;
            d["passes"] = s.passes;
            d["dispatches"] = s.dispatches;
            return d;
        }, "Counts from the last submitted frame: sprites, draw_calls, passes, dispatches.");

    cls.def_prop_rw(
        "clear_color",
        [](const pvk::Renderer& r) {
            const pvk::Color c = r.clear_color();
            return nb::make_tuple(c.r, c.g, c.b, c.a);
        },
        [](pvk::Renderer& r, nb::handle c) { r.set_clear_color(parse_color(c)); },
        "Canvas background, cleared at the start of every frame.");
}

void bind_color_helpers(nb::module_& m) {
    m.def("pack_color", [](nb::handle c) { return packed(c); }, "color"_a,
          "Pack a colour to the uint32 used in SPRITE_DTYPE['color'].");
    m.def("sprite_sampler", [](pvk::Filter f, pvk::Wrap w, int shape) {
              return pvk::sampler_shape(pvk::sampler_index(f, w), static_cast<pvk::SpriteShape>(shape));
          }, "filter"_a = pvk::Filter::Linear, "wrap"_a = pvk::Wrap::Clamp, "shape"_a = 0,
          "Value for SPRITE_DTYPE['sampler'] (shape: 0 texture, 1 ellipse, 2 ring).");
}

}  // namespace pvkpy
