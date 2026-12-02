#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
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
#include "streamline/streamline.hpp"

namespace pvk {

class Window;
class Swapchain;
class Gpu;
class RayTracing;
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
    /// Reflex mode applied once Streamline is up (needs context.streamline).
    ReflexMode reflex_mode = ReflexMode::Off;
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

/// Fixed-function state of a user graphics pipeline (Renderer::create_pipeline).
struct PipelineOptions {
    BlendMode blend = BlendMode::Alpha;
    Topology topology = Topology::Triangles;
    /// Either one makes the pipeline need a depth target (set_target(target, depth)).
    bool depth_test = false;
    bool depth_write = false;
    CompareOp depth_compare = CompareOp::LessOrEqual;
    CullMode cull = CullMode::None;
};

/// One step of the post-processing chain applied to the canvas before presenting.
struct PostEffect {
    Handle pipeline;  ///< fullscreen effect pipeline
    std::vector<std::uint8_t> push;  ///< user parameters (magic members are filled in)
    Filter filter = Filter::Linear;  ///< how the effect samples its source
};

struct FrameStats {
    std::uint32_t sprites = 0;     ///< sprite instances drawn
    std::uint32_t draw_calls = 0;  ///< vkCmdDraw calls (sprite runs + custom draws + present)
    std::uint32_t passes = 0;      ///< render passes (targets + canvas + post effects + window)
    std::uint32_t dispatches = 0;  ///< compute dispatches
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
    /// Draw into `target` (a render-target texture), or the canvas when null. `depth` (a
    /// depth target of the same size, or null) is attached to the passes that follow;
    /// `clear_depth` clears it right away.
    void set_target(Handle target, Handle depth = {},
                    std::optional<float> clear_depth = std::nullopt);
    [[nodiscard]] Handle target() const noexcept { return target_; }
    [[nodiscard]] Handle depth_target() const noexcept { return depth_target_; }
    /// Clear the current target to `color` (sRGB).
    void clear_target(const Color& color);
    [[nodiscard]] Handle canvas() const noexcept { return canvas_; }

    // ---- drawing ---------------------------------------------------------------
    /// Queue a custom draw on the current target (recorded in submission order).
    void draw(Handle pipeline, std::uint32_t vertex_count, std::uint32_t instance_count,
              std::uint32_t first_vertex, std::span<const std::uint8_t> push_constants);
    /// Queue a compute dispatch; it runs in submission order between draws (with barriers).
    void dispatch(Handle pipeline, std::uint32_t x, std::uint32_t y, std::uint32_t z,
                  std::span<const std::uint8_t> push_constants);
    /// Reserve `count` sprites on the current target with the current camera and blend mode.
    /// The returned pointer is valid until the next push_sprites/draw call.
    SpriteInstance* push_sprites(std::size_t count);
    /// Draw `count` sprites read straight from a user buffer (SpriteInstance records from
    /// index `first`): no per-frame copy. The buffer may be written by compute shaders.
    void draw_sprite_buffer(Handle buffer, std::uint32_t first, std::uint32_t count);
    // ---- pipelines (reloadable) ------------------------------------------------------
    /// Graphics pipeline drawing into render targets. `vertex` null → fullscreen triangle.
    /// Pipelines built from shader files are rebuilt by reload_shaders() when a file changes.
    Handle create_pipeline(std::shared_ptr<const ShaderModule> fragment,
                           std::shared_ptr<const ShaderModule> vertex,
                           const PipelineOptions& options, const std::string& name);
    Handle create_compute_pipeline(std::shared_ptr<const ShaderModule> compute,
                                   const std::string& name);
    /// Fullscreen effect pipeline (fullscreen triangle + `fragment`). Unlike a plain pipeline,
    /// an effect also runs in a pass with a depth target, through a variant built on first use
    /// that neither tests nor writes depth.
    Handle create_effect(std::shared_ptr<const ShaderModule> fragment, BlendMode blend,
                         const std::string& name);
    /// Rebuild pipelines whose shader files (or includes) changed. Returns how many were
    /// rebuilt; failures keep the previous pipeline and are listed in shader_errors().
    std::size_t reload_shaders();
    void set_auto_reload(bool enabled) noexcept { auto_reload_ = enabled; }
    [[nodiscard]] bool auto_reload() const noexcept { return auto_reload_; }
    /// Latest error per failed reload, "name: message" (cleared when the file compiles).
    [[nodiscard]] std::vector<std::string> shader_errors() const;

    /// Run a fullscreen effect on the current target, reading `source`. Push-constant members
    /// named source, sampler_index, source_size, resolution, time and frame are filled in.
    void apply_effect(Handle pipeline, Handle source, std::span<const std::uint8_t> push,
                      Filter filter);
    /// Effects applied to the canvas, in order, at end_frame().
    void set_post_effects(std::vector<PostEffect> effects) { post_effects_ = std::move(effects); }
    [[nodiscard]] std::size_t post_effect_count() const noexcept { return post_effects_.size(); }
    /// Debug labels around the commands that follow (RenderDoc, Nsight, validation messages).
    void push_label(const std::string& name);
    void pop_label();
    /// Seconds since the renderer was created (the `time` effect member).
    [[nodiscard]] double time() const noexcept;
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
    /// A render target drawn over the window after the canvas is scaled (and upscaled by
    /// DLSS), with alpha blending: the UI stays out of the upscaler. Null removes it.
    void set_ui_layer(Handle target);
    [[nodiscard]] Handle ui_layer() const noexcept { return ui_layer_; }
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

    // ---- NVIDIA Streamline: Reflex + DLSS Super Resolution ---------------------------
    /// Vulkan goes through Streamline (RendererConfig::context.streamline and runtime found).
    [[nodiscard]] bool streamline_active() const noexcept;
    /// Why Streamline (or a feature) is unavailable, "" when everything works.
    [[nodiscard]] std::string streamline_error() const;
    /// Start the frame's game logic: Reflex sleep, then the simulation-start marker.
    /// Optional: begin_frame() calls it when it was not called. No-op without Streamline.
    void begin_simulation();
    [[nodiscard]] bool reflex_available() const noexcept;
    /// The driver reports Reflex low-latency mode as usable.
    [[nodiscard]] bool reflex_low_latency_available() const;
    [[nodiscard]] ReflexMode reflex_mode() const noexcept { return reflex_mode_; }
    void set_reflex_mode(ReflexMode mode);
    /// Reflex frame limiter in microseconds per frame (0 = off).
    [[nodiscard]] std::uint32_t reflex_frame_limit_us() const noexcept { return reflex_limit_us_; }
    void set_reflex_frame_limit_us(std::uint32_t us);
    [[nodiscard]] LatencyReport latency_report() const;

    [[nodiscard]] bool dlss_available() const noexcept;
    /// DLSS upscaled the last presented frame.
    [[nodiscard]] bool dlss_active() const noexcept { return dlss_.active; }
    /// Mode picked for the current canvas/window ratio (nullopt when DLSS is not in use).
    [[nodiscard]] std::optional<DlssQuality> dlss_quality() const noexcept { return dlss_.quality; }
    /// Why DLSS did not run on the last frame ("" when it did).
    [[nodiscard]] const std::string& dlss_status() const noexcept { return dlss_.status; }
    /// Canvas size DLSS recommends for `quality` at the current window size.
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> dlss_render_size(DlssQuality quality) const;
    /// Drop DLSS history on the next frame (scene cut, teleport).
    void dlss_reset() noexcept { dlss_.reset = true; }
    /// Camera used for DLSS motion vectors. nullopt (default): the camera that drew the most
    /// sprites on the canvas this frame.
    void set_motion_camera(std::optional<Camera> camera) noexcept { motion_camera_ = camera; }
    /// A 3D view-projection (row-major, clip = M * (x, y, z, 1), depth 0..1) for DLSS motion
    /// vectors, used with motion_depth() instead of the 2D camera. Set it every frame.
    void set_motion_view_proj(std::optional<std::array<float, 16>> m) noexcept {
        motion_view_proj_ = m;
    }
    [[nodiscard]] std::optional<std::array<float, 16>> motion_view_proj() const noexcept {
        return motion_view_proj_;
    }
    /// The depth target the scene was drawn with (canvas size), for motion_view_proj().
    void set_motion_depth(Handle depth);
    [[nodiscard]] Handle motion_depth() const noexcept { return motion_depth_; }
    /// Moving sprites for the 3D motion vectors: `count` records of 8 floats in a buffer
    /// (x0 y0 x1 y1 canvas pixels, depth, unused, mx my = previous - current pixels).
    void set_motion_sprites(VkDeviceAddress address, std::uint32_t count) noexcept {
        motion_sprites_ = address;
        motion_sprite_count_ = address ? count : 0;
    }
    [[nodiscard]] std::uint32_t motion_sprite_count() const noexcept { return motion_sprite_count_; }
    /// What the last DLSS motion vectors came from: "camera" or "view_proj".
    [[nodiscard]] const char* dlss_motion_source() const noexcept {
        return dlss_.source_3d ? "view_proj" : "camera";
    }
    [[nodiscard]] std::optional<Camera> motion_camera() const noexcept { return motion_camera_; }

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
    /// Acceleration structures (check ray_tracing()->supported()).
    [[nodiscard]] const std::shared_ptr<RayTracing>& ray_tracing() const;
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
    enum class CommandKind : std::uint8_t {
        Draw, Dispatch, Sprites, SetTarget, Clear, Effect, PushLabel, PopLabel
    };
    struct Command {
        CommandKind kind = CommandKind::Draw;
        Handle handle;                          ///< pipeline, or target for SetTarget
        Handle depth;                           ///< SetTarget: depth target (null = none)
        std::optional<float> clear_depth;       ///< SetTarget: clear the depth target
        std::array<std::uint32_t, 3> counts{};  ///< draw: vertices, instances, first vertex
        std::array<std::uint8_t, 128> push{};
        std::uint32_t push_size = 0;
        std::uint32_t first_sprite = 0, sprite_count = 0;
        VkDeviceAddress sprite_source = 0;  ///< Sprites: user buffer (0 = frame's buffer)
        BlendMode blend = BlendMode::Alpha;
        Camera camera;
        Color color;
        Handle source;  ///< Effect: texture read
        Filter filter = Filter::Linear;
        std::uint32_t label = 0;  ///< PushLabel: index into labels_
    };
    struct PassState;
    /// An effect pipeline and its depth-pass variant (null until first needed).
    struct EffectSource {
        Handle pipeline;
        std::shared_ptr<const ShaderModule> fragment;
        PipelineOptions options;
        std::string name;
        Handle depth_variant;
    };
    struct Recipe {
        Handle pipeline;
        bool compute = false;
        std::shared_ptr<const ShaderModule> vertex, fragment;  ///< fragment = compute shader
        PipelineOptions options;
        std::string name;
        std::map<std::filesystem::path, std::filesystem::file_time_type> watched;
        std::string error;
    };
    void watch(Recipe& recipe);
    bool rebuild(Recipe& recipe);

    void create_frames();
    void destroy_frames() noexcept;
    void create_present_semaphores();
    void destroy_present_semaphores() noexcept;
    bool ensure_swapchain();
    void rebuild_swapchain();
    void ensure_canvas();
    void ensure_builtin_pipelines();
    /// Build the sprite pipelines (one per blend mode) for passes with or without depth.
    void ensure_sprite_pipelines(bool depth);
    /// The pipeline an effect draws with in the current pass (its depth variant in a depth pass).
    Handle effect_pipeline_for_pass(Handle pipeline);
    void prune_effects();
    /// Rebuild an effect's depth variant after its pipeline was hot-reloaded.
    void reload_effect_variant(Handle pipeline, const std::shared_ptr<const ShaderModule>& fragment);
    Command make_command(Handle pipeline, bool compute, std::span<const std::uint8_t> push);
    /// The pipeline's depth format must match the current pass (depth target or none).
    void require_depth_match(const Pipeline& pipeline) const;
    void require_frame(const char* what) const;
    void record_passes(VkCommandBuffer cmd, VkDeviceAddress sprite_address);
    /// Apply post effects to the canvas; returns the texture the present pass should show.
    Handle record_post_effects(VkCommandBuffer cmd);
    void record_present(VkCommandBuffer cmd, VkImage image, VkImageView view, VkExtent2D extent,
                        Handle shown, Filter filter);
    /// Pick the DLSS mode and (re)create its images before the frame records uploads.
    void prepare_dlss();
    /// Motion vectors + DLSS; returns the texture to present (`shown` when DLSS is off).
    Handle record_dlss(VkCommandBuffer cmd, Handle shown, Filter& filter);
    void release_dlss() noexcept;
    [[nodiscard]] Camera frame_motion_camera() const noexcept;
    void fill_effect_members(const Pipeline& pipeline, std::uint8_t* push, std::uint32_t push_size,
                             Handle source, VkExtent2D target, Filter filter) const;
    void ensure_post_targets();
    void pop_label_unchecked();

    Window& window_;
    std::unique_ptr<Context> context_;
    std::unique_ptr<Gpu> gpu_;
    std::shared_ptr<ResourceManager> resources_;
    std::shared_ptr<RayTracing> ray_tracing_;
    std::unique_ptr<ShaderSystem> shaders_;
    std::unique_ptr<ShaderModule> fullscreen_vs_;
    std::unique_ptr<Swapchain> swapchain_;
    std::unique_ptr<SpriteBuffers<kFramesInFlight>> sprite_buffers_;
    std::array<Frame, kFramesInFlight> frames_{};
    std::vector<VkSemaphore> render_finished_;  // one per swapchain image
    std::vector<Command> commands_;
    std::size_t sprite_count_ = 0;  ///< sprites written into this frame's instance buffer

    // Built-in pipelines: sprites (one per blend mode, for passes without [0] and with [1] a
    // depth target; the depth ones neither test nor write depth) and the present pass.
    std::array<std::array<Handle, 5>, 2> sprite_pipelines_{};
    Handle present_pipeline_;
    Handle present_alpha_pipeline_;
    Handle upscale_pipeline_;  ///< ScaleMode::Upscale  ///< the UI layer, alpha-blended over the scaled canvas
    Handle ui_layer_;                ///< composited after scaling and DLSS (null = none)
    VkFormat present_format_ = VK_FORMAT_UNDEFINED;

    Handle canvas_;
    std::array<Handle, 2> post_targets_{};  ///< ping-pong targets for the post chain
    std::vector<PostEffect> post_effects_;
    std::vector<std::string> labels_;
    std::vector<Recipe> recipes_;
    std::vector<EffectSource> effects_;
    bool auto_reload_ = false;
    double last_reload_check_ = 0.0;
    int label_depth_ = 0;
    double start_time_ = 0.0;
    std::optional<std::pair<std::uint32_t, std::uint32_t>> logical_size_;
    ScaleMode scale_mode_ = ScaleMode::Fit;
    Filter scale_filter_ = Filter::Linear;

    Handle target_;  ///< null → canvas
    Handle depth_target_;  ///< null → passes have no depth attachment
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

    // Streamline
    ReflexMode reflex_mode_ = ReflexMode::Off;
    std::uint32_t reflex_limit_us_ = 0;
    bool simulation_open_ = false;  ///< begin_simulation() ran for the coming frame
    bool render_submit_open_ = false;  ///< simulation-end marker sent for the coming frame
    struct DlssState {
        Handle depth, motion, output;  ///< storage textures (render, render, output size)
        std::uint32_t in_w = 0, in_h = 0, out_w = 0, out_h = 0;
        std::optional<DlssQuality> quality;
        bool ready = false;   ///< images match this frame's sizes
        bool reset = true;    ///< drop history on the next evaluation
        bool active = false;  ///< last frame was upscaled
        Camera prev_camera;
        bool has_prev = false;
        std::array<float, 16> prev_view_proj{};
        bool source_3d = false;  ///< the last motion vectors came from motion_view_proj
        std::string status = "scale_mode is not DLSS";
    } dlss_;
    Handle dlss_motion_pipeline_;
    Handle dlss_motion3d_pipeline_;
    std::optional<Camera> motion_camera_;
    std::optional<std::array<float, 16>> motion_view_proj_;
    Handle motion_depth_;
    VkDeviceAddress motion_sprites_ = 0;
    std::uint32_t motion_sprite_count_ = 0;
    std::vector<std::pair<Camera, std::uint64_t>> canvas_cameras_;  ///< sprites per camera
};

}  // namespace pvk
