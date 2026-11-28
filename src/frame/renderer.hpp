#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <vulkan/vulkan_core.h>

#include "core/context.hpp"
#include "resources/slot_table.hpp"

namespace pvk {

class Window;
class Swapchain;
class Gpu;
class ResourceManager;
class ShaderSystem;
struct ShaderModule;

struct RendererConfig {
    bool vsync = true;
    ContextConfig context;
    /// Shader/pipeline cache directory. nullopt → default location; empty path → disabled.
    std::optional<std::filesystem::path> cache_dir;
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

/// Owns the Vulkan context, GPU memory, resources, shaders, the swapchain and frames.
/// Frame loop: begin_frame() → draw()/dispatch() → end_frame(). begin_frame() returns false
/// when nothing can be presented (minimised window, swapchain rebuilt); skip drawing then.
class Renderer {
public:
    static constexpr std::uint32_t kFramesInFlight = 2;

    Renderer(Window& window, const RendererConfig& config);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool begin_frame();
    /// Submit and present. With `capture`, wait for the GPU and return the frame's pixels.
    std::optional<Capture> end_frame(bool capture = false);
    [[nodiscard]] bool in_frame() const noexcept { return in_frame_; }

    /// Queue a draw for this frame (recorded in end_frame, in submission order).
    void draw(Handle pipeline, std::uint32_t vertex_count, std::uint32_t instance_count,
              std::uint32_t first_vertex, std::span<const std::uint8_t> push_constants);
    /// Queue a compute dispatch; all dispatches run before this frame's draws.
    void dispatch(Handle pipeline, std::uint32_t x, std::uint32_t y, std::uint32_t z,
                  std::span<const std::uint8_t> push_constants);

    void set_clear_color(const Color& color) noexcept { clear_color_ = color; }
    [[nodiscard]] Color clear_color() const noexcept { return clear_color_; }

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
    struct Command {
        bool compute = false;
        Handle pipeline;
        std::array<std::uint32_t, 3> counts{};  ///< draw: vertices, instances, first vertex
        std::array<std::uint8_t, 128> push{};
        std::uint32_t push_size = 0;
    };

    void create_frames();
    void destroy_frames() noexcept;
    void create_present_semaphores();
    void destroy_present_semaphores() noexcept;
    bool ensure_swapchain();
    void rebuild_swapchain();
    Command make_command(Handle pipeline, bool compute, std::span<const std::uint8_t> push);
    void record_commands(VkCommandBuffer cmd, bool graphics);
    void require_frame(const char* what) const;

    Window& window_;
    std::unique_ptr<Context> context_;
    std::unique_ptr<Gpu> gpu_;
    std::shared_ptr<ResourceManager> resources_;
    std::unique_ptr<ShaderSystem> shaders_;
    std::unique_ptr<ShaderModule> fullscreen_vs_;
    std::unique_ptr<Swapchain> swapchain_;
    std::array<Frame, kFramesInFlight> frames_{};
    std::vector<VkSemaphore> render_finished_;  // one per swapchain image
    std::vector<Command> commands_;
    std::uint32_t current_frame_ = 0;
    std::uint32_t image_index_ = 0;
    std::uint64_t frame_count_ = 0;
    std::uint32_t rebuilds_ = 0;
    bool vsync_ = true;
    bool needs_rebuild_ = false;
    bool in_frame_ = false;
    Color clear_color_{0.08f, 0.09f, 0.12f, 1.0f};
};

}  // namespace pvk
