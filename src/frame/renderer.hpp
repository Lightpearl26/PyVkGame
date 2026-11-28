#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include <vulkan/vulkan_core.h>

#include "core/context.hpp"

namespace pvk {

class Window;
class Swapchain;

struct RendererConfig {
    bool vsync = true;
    ContextConfig context;
};

/// sRGB colour with straight alpha, components in [0, 1].
struct Color {
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f;
};

/// Convert one sRGB-encoded component to linear light.
float srgb_to_linear(float c) noexcept;

/// Owns the Vulkan context, the swapchain and the per-frame resources.
/// Frame loop: begin_frame() → (draw) → end_frame(). begin_frame() returns false when
/// nothing can be presented (minimised window, swapchain rebuilt); skip drawing then.
class Renderer {
public:
    static constexpr std::uint32_t kFramesInFlight = 2;

    Renderer(Window& window, const RendererConfig& config);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool begin_frame();
    void end_frame();
    [[nodiscard]] bool in_frame() const noexcept { return in_frame_; }

    void set_clear_color(const Color& color) noexcept { clear_color_ = color; }
    [[nodiscard]] Color clear_color() const noexcept { return clear_color_; }

    [[nodiscard]] bool vsync() const noexcept { return vsync_; }
    void set_vsync(bool vsync) noexcept;

    [[nodiscard]] VkExtent2D swapchain_extent() const noexcept;
    [[nodiscard]] const char* present_mode() const noexcept;
    [[nodiscard]] std::uint32_t swapchain_image_count() const noexcept;
    [[nodiscard]] std::uint64_t frame_count() const noexcept { return frame_count_; }
    [[nodiscard]] std::uint32_t swapchain_rebuilds() const noexcept { return rebuilds_; }
    [[nodiscard]] const Context& context() const noexcept { return *context_; }

    /// Wait for the GPU and release everything. Safe to call twice.
    void close();

private:
    struct Frame {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkSemaphore image_available = VK_NULL_HANDLE;
        VkFence in_flight = VK_NULL_HANDLE;
    };

    void create_frames();
    void destroy_frames() noexcept;
    void create_present_semaphores();
    void destroy_present_semaphores() noexcept;
    /// Rebuild the swapchain if the window or settings changed. Returns false if minimised.
    bool ensure_swapchain();
    void rebuild_swapchain();

    Window& window_;
    std::unique_ptr<Context> context_;
    std::unique_ptr<Swapchain> swapchain_;
    std::array<Frame, kFramesInFlight> frames_{};
    std::vector<VkSemaphore> render_finished_;  // one per swapchain image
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
