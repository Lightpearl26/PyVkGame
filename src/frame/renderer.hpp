#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <vulkan/vulkan_core.h>

#include "core/context.hpp"
#include "pipeline/pipeline.hpp"
#include "render2d/font.hpp"
#include "render2d/scaling.hpp"
#include "render2d/sprite_batch.hpp"
#include "resources/resources.hpp"
#include "resources/slot_table.hpp"

namespace pvk {

class Window;
class Swapchain;
class Gpu;
class ShaderSystem;
struct ShaderModule;
template <std::size_t>
class SpriteBuffers;

struct RendererConfig {
    bool vsync = true;
    ContextConfig context;
    /// Shader/pipeline cache directory. nullopt → default location; empty path → disabled.
    std::optional<std::filesystem::path> cache_dir;
    /// Fixed canvas size the game draws into. nullopt → follow the window size (1:1).
    std::optional<std::pair<std::uint32_t, std::uint32_t>> logical_size;
    ScaleMode scale_mode = ScaleMode::Fit;
    Filter scale_filter = Filter::Linear;
};

/// sRGB colour with straight alpha, components in [0, 1].
struct Color {
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f;
};

/// Convert one sRGB-encoded component to linear light.
float srgb_to_linear(float c) noexcept;

/// RGBA8 pixels read back from a frame.
struct Capture {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;
};

struct FrameStats {
    std::uint32_t sprites = 0;     ///< sprite instances drawn
    std::uint32_t draw_calls = 0;  ///< vkCmdDraw calls (sprite runs + custom draws + present)
    std::uint32_t passes = 0;      ///< render passes (targets + canvas + window)
};

/// Owns the Vulkan context, GPU memory, resources, shaders, the swapchain and frames.
///
/// Every frame draws into the *canvas*, an off-screen render target of the logical size,
/// or into user render targets (set_target). end_frame() then scales the canvas into the
/// window (letterboxed according to scale_mode) and presents.
class Renderer {
public:
    static constexpr std::uint32_t kFramesInFlight = 2;

    Renderer(Window& window, const RendererConfig& config);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool begin_frame();
    /// Submit and present. With `capture`, wait for the GPU and return the window's pixels.
    std::optional<Capture> end_frame(bool capture = false);
    [[nodiscard]] bool in_frame() const noexcept { return in_frame_; }

    // ---- targets -------------------------------------------------------------
    /// Draw into `target` (a render-target texture), or the canvas when null.
    void set_target(Handle target);
    [[nodiscard]] Handle target() const noexcept { return target_; }
    /// Clear the current target to `color` (sRGB).
    void clear_target(const Color& color);
    [[nodiscard]] Handle canvas() const noexcept { return canvas_; }

    // ---- drawing ---------------------------------------------------------------
    /// Queue a custom draw on the current target (recorded in submission order).
    void draw(Handle pipeline, std::uint32_t vertex_count, std::uint32_t instance_count,
              std::uint32_t first_vertex, std::span<const std::uint8_t> push_constants);
    /// Queue a compute dispatch; all dispatches run before this frame's draws.
    void dispatch(Handle pipeline, std::uint32_t x, std::uint32_t y, std::uint32_t z,
                  std::span<const std::uint8_t> push_constants);
    /// Reserve `count` sprites on the current target with the current camera and blend mode.
    /// The returned pointer is valid until the next push_sprites/draw call.
    SpriteInstance* push_sprites(std::size_t count);
    /// Lay out and queue text with its top-left at (x, y). Returns the layout size.
    std::pair<float, float> draw_text(Font& font, std::u32string_view text, float x, float y,
                                      const TextOptions& options, std::uint32_t color);

    void set_camera(const Camera& camera) noexcept { camera_ = camera; }
    [[nodiscard]] const Camera& camera() const noexcept { return camera_; }
    void set_sprite_blend(BlendMode blend) noexcept { sprite_blend_ = blend; }
    [[nodiscard]] BlendMode sprite_blend() const noexcept { return sprite_blend_; }

    void set_clear_color(const Color& color) noexcept { clear_color_ = color; }
    [[nodiscard]] Color clear_color() const noexcept { return clear_color_; }
    void set_letterbox_color(const Color& color) noexcept { letterbox_color_ = color; }
    [[nodiscard]] Color letterbox_color() const noexcept { return letterbox_color_; }

    // ---- logical resolution ---------------------------------------------------------
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> logical_size() const noexcept;
    [[nodiscard]] bool fixed_logical_size() const noexcept { return logical_size_.has_value(); }
    void set_logical_size(std::optional<std::pair<std::uint32_t, std::uint32_t>> size);
    [[nodiscard]] ScaleMode scale_mode() const noexcept { return scale_mode_; }
    void set_scale_mode(ScaleMode mode) noexcept { scale_mode_ = mode; }
    [[nodiscard]] Filter scale_filter() const noexcept { return scale_filter_; }
    void set_scale_filter(Filter filter) noexcept { scale_filter_ = filter; }
    /// Where the canvas lands in the window (framebuffer pixels), for the current size.
    [[nodiscard]] Viewport viewport() const noexcept;
    /// Window coordinates (screen units, e.g. mouse position) → logical coordinates.
    [[nodiscard]] std::pair<float, float> window_to_logical(float x, float y) const;

    [[nodiscard]] bool vsync() const noexcept { return vsync_; }
    void set_vsync(bool vsync) noexcept;

    /// Wait until the GPU is idle and free retired resources.
    void wait_idle();

    [[nodiscard]] VkExtent2D swapchain_extent() const noexcept;
    [[nodiscard]] VkFormat swapchain_format() const noexcept;
    [[nodiscard]] const char* present_mode() const noexcept;
    [[nodiscard]] std::uint32_t swapchain_image_count() const noexcept;
    [[nodiscard]] std::uint64_t frame_count() const noexcept { return frame_count_; }
    [[nodiscard]] std::uint32_t swapchain_rebuilds() const noexcept { return rebuilds_; }
    [[nodiscard]] const FrameStats& last_frame_stats() const noexcept { return stats_; }
    [[nodiscard]] const Context& context() const;
    [[nodiscard]] Gpu& gpu() const;
    [[nodiscard]] const std::shared_ptr<ResourceManager>& resources() const;
    [[nodiscard]] ShaderSystem& shaders() const;
    /// Built-in fullscreen-triangle vertex shader (outputs v_uv at location 0).
    [[nodiscard]] const ShaderModule& fullscreen_vertex_shader();
    [[nodiscard]] bool closed() const noexcept { return !context_; }

    /// Wait for the GPU and release everything. Safe to call twice.
    void close();

private:
    struct Frame {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkSemaphore image_available = VK_NULL_HANDLE;
        VkFence in_flight = VK_NULL_HANDLE;
    };
    enum class CommandKind : std::uint8_t { Draw, Dispatch, Sprites, SetTarget, Clear };
    struct Command {
        CommandKind kind = CommandKind::Draw;
        Handle handle;                          ///< pipeline, or target for SetTarget
        std::array<std::uint32_t, 3> counts{};  ///< draw: vertices, instances, first vertex
        std::array<std::uint8_t, 128> push{};
        std::uint32_t push_size = 0;
        std::uint32_t first_sprite = 0, sprite_count = 0;
        BlendMode blend = BlendMode::Alpha;
        Camera camera;
        Color color;
    };
    struct PassState;

    void create_frames();
    void destroy_frames() noexcept;
    void create_present_semaphores();
    void destroy_present_semaphores() noexcept;
    bool ensure_swapchain();
    void rebuild_swapchain();
    void ensure_canvas();
    void ensure_builtin_pipelines();
    Command make_command(Handle pipeline, bool compute, std::span<const std::uint8_t> push);
    void require_frame(const char* what) const;
    void record_compute(VkCommandBuffer cmd);
    void record_passes(VkCommandBuffer cmd, VkDeviceAddress sprite_address);
    void record_present(VkCommandBuffer cmd, VkImage image, VkImageView view, VkExtent2D extent);

    Window& window_;
    std::unique_ptr<Context> context_;
    std::unique_ptr<Gpu> gpu_;
    std::shared_ptr<ResourceManager> resources_;
    std::unique_ptr<ShaderSystem> shaders_;
    std::unique_ptr<ShaderModule> fullscreen_vs_;
    std::unique_ptr<Swapchain> swapchain_;
    std::unique_ptr<SpriteBuffers<kFramesInFlight>> sprite_buffers_;
    std::array<Frame, kFramesInFlight> frames_{};
    std::vector<VkSemaphore> render_finished_;  // one per swapchain image
    std::vector<Command> commands_;
    std::vector<SpriteInstance> sprites_;

    // Built-in pipelines: sprites (one per blend mode) and the present pass.
    std::array<Handle, 5> sprite_pipelines_{};
    Handle present_pipeline_;
    VkFormat present_format_ = VK_FORMAT_UNDEFINED;

    Handle canvas_;
    std::optional<std::pair<std::uint32_t, std::uint32_t>> logical_size_;
    ScaleMode scale_mode_ = ScaleMode::Fit;
    Filter scale_filter_ = Filter::Linear;

    Handle target_;  ///< null → canvas
    Camera camera_;
    BlendMode sprite_blend_ = BlendMode::Alpha;
    FrameStats stats_;

    std::uint32_t current_frame_ = 0;
    std::uint32_t image_index_ = 0;
    std::uint64_t frame_count_ = 0;
    std::uint32_t rebuilds_ = 0;
    bool vsync_ = true;
    bool needs_rebuild_ = false;
    bool in_frame_ = false;
    Color clear_color_{0.08f, 0.09f, 0.12f, 1.0f};
    Color letterbox_color_{0.0f, 0.0f, 0.0f, 1.0f};
};

}  // namespace pvk
