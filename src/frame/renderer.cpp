#include "frame/renderer.hpp"

#include <volk.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

#include "core/error.hpp"
#include "embedded/dlss_motion_comp.hpp"
#include "embedded/dlss_motion3d_comp.hpp"
#include "embedded/fullscreen_vert.hpp"
#include "embedded/present_frag.hpp"
#include "embedded/upscale_frag.hpp"
#include "embedded/sprite_frag.hpp"
#include "embedded/sprite_vert.hpp"
#include "frame/swapchain.hpp"
#include "memory/gpu.hpp"
#include "platform/window.hpp"
#include "raytracing/ray_tracing.hpp"
#include "render2d/sprite_batch.hpp"
#include "shader/shader.hpp"

namespace pvk {
namespace {

using Mat4 = std::array<float, 16>;  // row-major

Mat4 mat_mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k) r[i * 4 + j] += a[i * 4 + k] * b[k * 4 + j];
    return r;
}

/// Inverse of a 4x4 matrix (Gauss-Jordan with partial pivoting, in double); identity if singular.
Mat4 mat_inverse(const Mat4& m) {
    double a[4][8];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 8; ++j) a[i][j] = j < 4 ? m[i * 4 + j] : (j - 4 == i ? 1.0 : 0.0);
    for (int c = 0; c < 4; ++c) {
        int pivot = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[pivot][c])) pivot = r;
        if (std::fabs(a[pivot][c]) < 1e-12) return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        if (pivot != c)
            for (int j = 0; j < 8; ++j) std::swap(a[c][j], a[pivot][j]);
        const double inv = 1.0 / a[c][c];
        for (int j = 0; j < 8; ++j) a[c][j] *= inv;
        for (int r = 0; r < 4; ++r) {
            if (r == c) continue;
            const double f = a[r][c];
            for (int j = 0; j < 8; ++j) a[r][j] -= f * a[c][j];
        }
    }
    Mat4 out{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) out[i * 4 + j] = float(a[i][j + 4]);
    return out;
}


constexpr std::uint64_t kNoTimeout = UINT64_MAX;

void image_barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout old_layout,
                   VkImageLayout new_layout, VkPipelineStageFlags2 src_stage,
                   VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stage,
                   VkAccessFlags2 dst_access,
                   VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT) {
    VkImageMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask = src_stage;
    barrier.srcAccessMask = src_access;
    barrier.dstStageMask = dst_stage;
    barrier.dstAccessMask = dst_access;
    barrier.oldLayout = old_layout;
    barrier.newLayout = new_layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {aspect, 0, 1, 0, 1};
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dep);
}

void memory_barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                    VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
    VkMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    barrier.srcStageMask = src_stage;
    barrier.srcAccessMask = src_access;
    barrier.dstStageMask = dst_stage;
    barrier.dstAccessMask = dst_access;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dep);
}

bool is_srgb(VkFormat format) {
    return format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R8G8B8A8_SRGB ||
           format == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
}

bool is_bgra(VkFormat format) {
    return format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM;
}

std::filesystem::path pipeline_cache_path(const std::filesystem::path& dir, const DeviceInfo& d) {
    if (dir.empty()) return {};
    char name[64];
    std::snprintf(name, sizeof name, "pipelines-%04x-%04x.bin", d.vendor_id, d.device_id);
    return dir / name;
}

template <std::size_t N>
std::vector<std::uint32_t> words(const std::uint32_t (&data)[N]) {
    return {std::begin(data), std::end(data)};
}

VkClearValue clear_value(const Color& c, bool srgb_target) {
    auto enc = [srgb_target](float v) { return srgb_target ? srgb_to_linear(v) : v; };
    VkClearValue v{};
    v.color = {{enc(c.r), enc(c.g), enc(c.b), c.a}};
    return v;
}

double now_seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/// Description of a user pipeline drawing into render targets.
GraphicsPipelineDesc target_pipeline_desc(const ShaderModule* vertex, const ShaderModule* fragment,
                                          const PipelineOptions& o) {
    GraphicsPipelineDesc desc;
    desc.vertex = vertex;
    desc.fragment = fragment;
    desc.color_format = kTargetFormat;
    desc.blend = o.blend;
    desc.topology = o.topology;
    desc.depth_test = o.depth_test;
    desc.depth_write = o.depth_write;
    desc.depth_format = (o.depth_test || o.depth_write) ? kDepthFormat : VK_FORMAT_UNDEFINED;
    desc.depth_compare = o.depth_compare;
    desc.cull = o.cull;
    return desc;
}

void write_member(std::uint8_t* push, std::uint32_t push_size, const PushConstantMember& m,
                  const void* value, std::uint32_t bytes) {
    if (m.offset + bytes <= push_size) std::memcpy(push + m.offset, value, bytes);
}

}  // namespace

float srgb_to_linear(float c) noexcept {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

// ---------------------------------------------------------------- lifetime

Renderer::Renderer(Window& window, const RendererConfig& config)
    : window_(window),
      logical_size_(config.logical_size),
      scale_mode_(config.scale_mode),
      scale_filter_(config.scale_filter),
      vsync_(config.vsync),
      reflex_mode_(config.reflex_mode) {
    start_time_ = now_seconds();
    if (logical_size_ && (logical_size_->first == 0 || logical_size_->second == 0))
        throw Error("logical_size must be at least 1×1");
    context_ = std::make_unique<Context>(window_, config.context);
    try {
        const std::filesystem::path cache_dir =
            config.cache_dir.value_or(ShaderSystem::default_cache_dir());
        gpu_ = std::make_unique<Gpu>(*context_);
        resources_ = std::make_shared<ResourceManager>(
            *gpu_, pipeline_cache_path(cache_dir, context_->device_info()));
        ray_tracing_ = std::make_shared<RayTracing>(*gpu_, context_->ray_query());
        shaders_ = std::make_unique<ShaderSystem>(cache_dir);
        sprite_buffers_ = std::make_unique<SpriteBuffers<kFramesInFlight>>(*gpu_);
        const auto [w, h] = window_.framebuffer_size();
        swapchain_ = std::make_unique<Swapchain>(*context_, static_cast<std::uint32_t>(w),
                                                 static_cast<std::uint32_t>(h), vsync_);
        create_frames();
        create_present_semaphores();
        ensure_builtin_pipelines();
        ensure_canvas();
        if (streamline_active()) Streamline::instance().set_reflex_options(reflex_mode_, reflex_limit_us_);
    } catch (...) {
        close();
        throw;
    }
}

Renderer::~Renderer() { close(); }

void Renderer::close() {
    if (!context_) return;
    if (context_->device() != VK_NULL_HANDLE) vkDeviceWaitIdle(context_->device());
    destroy_present_semaphores();
    destroy_frames();
    swapchain_.reset();
    commands_.clear();
    effects_.clear();
    sprite_count_ = 0;
    sprite_buffers_.reset();
    fullscreen_vs_.reset();
    shaders_.reset();
    if (ray_tracing_) ray_tracing_->shutdown();  // Python objects may still hold it
    ray_tracing_.reset();
    if (resources_) resources_->shutdown();  // Python objects may still hold the (dead) manager
    resources_.reset();
    gpu_.reset();
    context_.reset();  // shuts Streamline down (DLSS resources included)
    dlss_ = DlssState{};
    dlss_motion_pipeline_ = Handle{};
    simulation_open_ = false;
    render_submit_open_ = false;
    in_frame_ = false;
}

const Context& Renderer::context() const {
    if (!context_) throw Error("Renderer is closed");
    return *context_;
}
Gpu& Renderer::gpu() const {
    if (!gpu_) throw Error("Renderer is closed");
    return *gpu_;
}
const std::shared_ptr<RayTracing>& Renderer::ray_tracing() const {
    if (!ray_tracing_) throw Error("Renderer is closed");
    return ray_tracing_;
}
const std::shared_ptr<ResourceManager>& Renderer::resources() const {
    if (!resources_) throw Error("Renderer is closed");
    return resources_;
}
ShaderSystem& Renderer::shaders() const {
    if (!shaders_) throw Error("Renderer is closed");
    return *shaders_;
}

const ShaderModule& Renderer::fullscreen_vertex_shader() {
    if (!fullscreen_vs_) {
        fullscreen_vs_ = std::make_unique<ShaderModule>(
            shaders().from_spirv(words(kFullscreenVertSpirv), "<builtin>/fullscreen.vert"));
    }
    return *fullscreen_vs_;
}

void Renderer::ensure_sprite_pipelines(bool depth) {
    std::array<Handle, 5>& pipelines = sprite_pipelines_[depth ? 1 : 0];
    if (!pipelines[0].is_null()) return;
    const ShaderModule vs = shaders_->from_spirv(words(kSpriteVertSpirv), "<builtin>/sprite.vert");
    const ShaderModule fs = shaders_->from_spirv(words(kSpriteFragSpirv), "<builtin>/sprite.frag");
    for (BlendMode blend : {BlendMode::None, BlendMode::Alpha, BlendMode::Premultiplied,
                            BlendMode::Additive, BlendMode::Multiply}) {
        GraphicsPipelineDesc desc;
        desc.vertex = &vs;
        desc.fragment = &fs;
        desc.color_format = kTargetFormat;
        desc.blend = blend;
        // In a depth pass the attachment formats must match; depth_test/depth_write stay off.
        desc.depth_format = depth ? kDepthFormat : VK_FORMAT_UNDEFINED;
        pipelines[static_cast<std::size_t>(blend)] = resources_->create_graphics_pipeline(
            desc, depth ? "<builtin>/sprite (depth pass)" : "<builtin>/sprite");
    }
}

void Renderer::ensure_builtin_pipelines() {
    ensure_sprite_pipelines(false);
    if (present_format_ != swapchain_->format()) {
        if (!present_pipeline_.is_null()) resources_->destroy_pipeline(present_pipeline_);
        const ShaderModule fs =
            shaders_->from_spirv(words(kPresentFragSpirv), "<builtin>/present.frag");
        GraphicsPipelineDesc desc;
        desc.vertex = &fullscreen_vertex_shader();
        desc.fragment = &fs;
        desc.color_format = swapchain_->format();
        desc.blend = BlendMode::None;
        present_pipeline_ = resources_->create_graphics_pipeline(desc, "<builtin>/present");
        if (!present_alpha_pipeline_.is_null()) resources_->destroy_pipeline(present_alpha_pipeline_);
        desc.blend = BlendMode::Alpha;
        present_alpha_pipeline_ =
            resources_->create_graphics_pipeline(desc, "<builtin>/present (ui layer)");
        if (!upscale_pipeline_.is_null()) resources_->destroy_pipeline(upscale_pipeline_);
        const ShaderModule up =
            shaders_->from_spirv(words(kUpscaleFragSpirv), "<builtin>/upscale.frag");
        desc.fragment = &up;
        desc.blend = BlendMode::None;
        upscale_pipeline_ = resources_->create_graphics_pipeline(desc, "<builtin>/upscale");
        present_format_ = swapchain_->format();
    }
}

void Renderer::ensure_canvas() {
    const auto [w, h] = logical_size();
    if (w == 0 || h == 0) return;
    if (!canvas_.is_null()) {
        const TextureInfo* info = resources_->texture_info(canvas_);
        if (info && info->width == w && info->height == h) return;
        resources_->destroy_texture(canvas_);
    }
    canvas_ = resources_->create_render_target(w, h);
}

void Renderer::create_frames() {
    VkDevice device = context_->device();
    for (Frame& f : frames_) {
        VkCommandPoolCreateInfo pool{};
        pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pool.queueFamilyIndex = context_->queue_family();
        check(vkCreateCommandPool(device, &pool, nullptr, &f.pool), "vkCreateCommandPool");

        VkCommandBufferAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        alloc.commandPool = f.pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        check(vkAllocateCommandBuffers(device, &alloc, &f.cmd), "vkAllocateCommandBuffers");

        VkSemaphoreCreateInfo sem{};
        sem.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        check(vkCreateSemaphore(device, &sem, nullptr, &f.image_available), "vkCreateSemaphore");

        VkFenceCreateInfo fence{};
        fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        check(vkCreateFence(device, &fence, nullptr, &f.in_flight), "vkCreateFence");
    }
}

void Renderer::destroy_frames() noexcept {
    if (!context_) return;
    VkDevice device = context_->device();
    for (Frame& f : frames_) {
        if (f.in_flight) vkDestroyFence(device, f.in_flight, nullptr);
        if (f.image_available) vkDestroySemaphore(device, f.image_available, nullptr);
        if (f.pool) vkDestroyCommandPool(device, f.pool, nullptr);  // frees f.cmd
        f = Frame{};
    }
}

void Renderer::create_present_semaphores() {
    VkSemaphoreCreateInfo sem{};
    sem.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    render_finished_.resize(swapchain_->image_count(), VK_NULL_HANDLE);
    for (VkSemaphore& s : render_finished_) {
        check(vkCreateSemaphore(context_->device(), &sem, nullptr, &s), "vkCreateSemaphore");
    }
}

void Renderer::destroy_present_semaphores() noexcept {
    if (!context_) return;
    for (VkSemaphore s : render_finished_) {
        if (s) vkDestroySemaphore(context_->device(), s, nullptr);
    }
    render_finished_.clear();
}

// ---------------------------------------------------------------- settings and queries

void Renderer::set_vsync(bool vsync) noexcept {
    if (vsync != vsync_) {
        vsync_ = vsync;
        needs_rebuild_ = true;
    }
}

void Renderer::wait_idle() {
    if (!gpu_) return;
    context_->wait_idle();
    gpu_->collect();
}

std::pair<std::uint32_t, std::uint32_t> Renderer::logical_size() const noexcept {
    if (logical_size_) return *logical_size_;
    if (swapchain_) return {swapchain_->extent().width, swapchain_->extent().height};
    return {0, 0};
}

void Renderer::set_logical_size(std::optional<std::pair<std::uint32_t, std::uint32_t>> size) {
    if (size && (size->first == 0 || size->second == 0))
        throw Error("logical_size must be at least 1×1");
    if (in_frame_) throw Error("Change the logical size outside begin_frame()/end_frame()");
    logical_size_ = size;
    if (resources_) ensure_canvas();
}

Viewport Renderer::viewport() const noexcept {
    const auto [lw, lh] = logical_size();
    const VkExtent2D e = swapchain_extent();
    return compute_viewport(lw, lh, e.width, e.height, scale_mode_);
}

std::pair<float, float> Renderer::window_to_logical(float x, float y) const {
    if (!context_) throw Error("Renderer is closed");
    const auto [ww, wh] = window_.size();
    const auto [fw, fh] = window_.framebuffer_size();
    const float sx = ww > 0 ? float(fw) / float(ww) : 1.0f;  // HiDPI: screen units → pixels
    const float sy = wh > 0 ? float(fh) / float(wh) : 1.0f;
    return framebuffer_to_logical(viewport(), x * sx, y * sy);
}

VkExtent2D Renderer::swapchain_extent() const noexcept {
    return swapchain_ ? swapchain_->extent() : VkExtent2D{0, 0};
}
VkFormat Renderer::swapchain_format() const noexcept {
    return swapchain_ ? swapchain_->format() : VK_FORMAT_UNDEFINED;
}
const char* Renderer::present_mode() const noexcept {
    return swapchain_ ? present_mode_name(swapchain_->present_mode()) : "none";
}
std::uint32_t Renderer::swapchain_image_count() const noexcept {
    return swapchain_ ? swapchain_->image_count() : 0;
}

void Renderer::rebuild_swapchain() {
    context_->wait_idle();
    const auto [w, h] = window_.framebuffer_size();
    destroy_present_semaphores();
    swapchain_->recreate(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), vsync_);
    create_present_semaphores();
    // Fresh acquire semaphores: an unsignalled wait could still be pending on the old ones.
    for (Frame& f : frames_) {
        vkDestroySemaphore(context_->device(), f.image_available, nullptr);
        VkSemaphoreCreateInfo sem{};
        sem.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        check(vkCreateSemaphore(context_->device(), &sem, nullptr, &f.image_available),
              "vkCreateSemaphore");
    }
    ensure_builtin_pipelines();  // the swapchain format may have changed
    needs_rebuild_ = false;
    ++rebuilds_;
}

bool Renderer::ensure_swapchain() {
    if (window_.minimized()) return false;
    if (window_.consume_resized()) needs_rebuild_ = true;
    if (!needs_rebuild_) {
        const auto [w, h] = window_.framebuffer_size();
        const VkExtent2D e = swapchain_->extent();
        if (e.width != static_cast<std::uint32_t>(w) || e.height != static_cast<std::uint32_t>(h))
            needs_rebuild_ = true;
    }
    if (needs_rebuild_) {
        if (!swapchain_->surface_has_area()) return false;  // hidden/minimised: like minimized()
        rebuild_swapchain();
    }
    return true;
}

// ---------------------------------------------------------------- command submission

void Renderer::require_frame(const char* what) const {
    if (!context_) throw Error("Renderer is closed");
    if (!in_frame_)
        throw Error(std::string(what) + " must be called between begin_frame() and end_frame()");
}

Renderer::Command Renderer::make_command(Handle pipeline, bool compute,
                                         std::span<const std::uint8_t> push) {
    const Pipeline* p = resources_->pipeline(pipeline);
    if (p == nullptr) throw Error("Pipeline was destroyed");
    if (p->compute != compute) {
        throw Error(compute ? "dispatch() needs a compute pipeline"
                            : "draw() needs a graphics pipeline");
    }
    if (push.size() > kPushConstantSize)
        throw Error("Push constants are limited to 128 bytes (got " + std::to_string(push.size()) + ")");
    Command c;
    c.kind = compute ? CommandKind::Dispatch : CommandKind::Draw;
    c.handle = pipeline;
    c.push_size = static_cast<std::uint32_t>(push.size());
    if (!push.empty()) std::memcpy(c.push.data(), push.data(), push.size());
    return c;
}

void Renderer::set_target(Handle target, Handle depth, std::optional<float> clear_depth) {
    require_frame("set_target()");
    const TextureInfo* info = resources_->texture_info(target.is_null() ? canvas_ : target);
    if (info == nullptr) throw Error("Render target was released");
    if (!info->render_target) throw Error("This texture is not a render target");
    if (!depth.is_null()) {
        const TextureInfo* d = resources_->texture_info(depth);
        if (d == nullptr) throw Error("Depth target was released");
        if (!d->depth) throw Error("This texture is not a depth target (create_depth_target)");
        if (d->width != info->width || d->height != info->height) {
            throw Error("The depth target (" + std::to_string(d->width) + "x" +
                        std::to_string(d->height) + ") must have the size of the render target (" +
                        std::to_string(info->width) + "x" + std::to_string(info->height) + ")");
        }
    } else if (clear_depth) {
        throw Error("clear_depth needs a depth target");
    }
    if (clear_depth && !(*clear_depth >= 0.0f && *clear_depth <= 1.0f))
        throw Error("clear_depth must be between 0 and 1");
    if (target == target_ && depth == depth_target_ && !clear_depth) return;
    target_ = target;
    depth_target_ = depth;
    Command c;
    c.kind = CommandKind::SetTarget;
    c.handle = target;
    c.depth = depth;
    c.clear_depth = clear_depth;
    commands_.push_back(c);
}

void Renderer::require_depth_match(const Pipeline& pipeline) const {
    const VkFormat pass = depth_target_.is_null() ? VK_FORMAT_UNDEFINED : kDepthFormat;
    if (pipeline.depth_format == pass) return;
    if (pass == VK_FORMAT_UNDEFINED) {
        throw Error("Pipeline '" + pipeline.name +
                    "' tests or writes depth: it needs a depth target (set_target(target, "
                    "depth=...))");
    }
    throw Error("Pipeline '" + pipeline.name +
                "' has no depth state but the pass has a depth target: build it with "
                "depth_test/depth_write, or call set_target() without depth");
}

void Renderer::clear_target(const Color& color) {
    require_frame("clear()");
    Command c;
    c.kind = CommandKind::Clear;
    c.color = color;
    commands_.push_back(c);
}

void Renderer::draw(Handle pipeline, std::uint32_t vertex_count, std::uint32_t instance_count,
                    std::uint32_t first_vertex, std::span<const std::uint8_t> push_constants) {
    require_frame("draw()");
    Command c = make_command(pipeline, false, push_constants);
    if (resources_->pipeline(pipeline)->color_format != kTargetFormat) {
        throw Error("Pipeline '" + resources_->pipeline(pipeline)->name +
                    "' was not built for render targets");
    }
    require_depth_match(*resources_->pipeline(pipeline));
    c.counts = {vertex_count, instance_count, first_vertex};
    commands_.push_back(c);
}

void Renderer::dispatch(Handle pipeline, std::uint32_t x, std::uint32_t y, std::uint32_t z,
                        std::span<const std::uint8_t> push_constants) {
    require_frame("dispatch()");
    Command c = make_command(pipeline, true, push_constants);
    c.counts = {x, y, z};
    commands_.push_back(c);
}

SpriteInstance* Renderer::push_sprites(std::size_t count) {
    require_frame("Drawing");
    if (!depth_target_.is_null()) ensure_sprite_pipelines(true);
    const std::size_t first = sprite_count_;
    if (first + count > std::numeric_limits<std::uint32_t>::max()) throw Error("Too many sprites");
    if (target_.is_null() && scale_mode_ == ScaleMode::Dlss) {  // DLSS motion camera vote
        auto it = std::find_if(canvas_cameras_.begin(), canvas_cameras_.end(),
                               [&](const auto& e) { return e.first == camera_; });
        if (it == canvas_cameras_.end()) canvas_cameras_.emplace_back(camera_, count);
        else it->second += count;
    }
    // Sprites go straight into the frame's mapped instance buffer.
    SpriteInstance* base = sprite_buffers_->reserve(current_frame_, first + count, first);
    sprite_count_ = first + count;
    // Extend the previous run when nothing changed, so consecutive sprites share a draw call.
    if (!commands_.empty()) {
        Command& last = commands_.back();
        if (last.kind == CommandKind::Sprites && last.sprite_source == 0 &&
            last.blend == sprite_blend_ && last.camera == camera_ &&
            last.first_sprite + last.sprite_count == first) {
            last.sprite_count += static_cast<std::uint32_t>(count);
            return base + first;
        }
    }
    Command c;
    c.kind = CommandKind::Sprites;
    c.first_sprite = static_cast<std::uint32_t>(first);
    c.sprite_count = static_cast<std::uint32_t>(count);
    c.blend = sprite_blend_;
    c.camera = camera_;
    commands_.push_back(c);
    return base + first;
}

void Renderer::draw_sprite_buffer(Handle buffer, std::uint32_t first, std::uint32_t count) {
    require_frame("draw_sprites()");
    if (!depth_target_.is_null()) ensure_sprite_pipelines(true);
    const GpuBuffer* b = resources_->buffer(buffer);
    if (b == nullptr) throw Error("Buffer was released");
    const VkDeviceSize available = b->size / sizeof(SpriteInstance);
    if (first > available || count > available - first)
        throw Error("draw_sprites(): the buffer holds " + std::to_string(available) +
                    " sprites, asked for " + std::to_string(first) + " + " + std::to_string(count));
    if (count == 0) return;
    if (target_.is_null() && scale_mode_ == ScaleMode::Dlss) {
        auto it = std::find_if(canvas_cameras_.begin(), canvas_cameras_.end(),
                               [&](const auto& e) { return e.first == camera_; });
        if (it == canvas_cameras_.end()) canvas_cameras_.emplace_back(camera_, count);
        else it->second += count;
    }
    // A released buffer is destroyed only after the frames that may use it: recording its
    // address now is safe.
    Command c;
    c.kind = CommandKind::Sprites;
    c.sprite_source = b->address;
    c.first_sprite = first;
    c.sprite_count = count;
    c.blend = sprite_blend_;
    c.camera = camera_;
    commands_.push_back(c);
}

double Renderer::time() const noexcept { return now_seconds() - start_time_; }

// ---------------------------------------------------------------- pipelines and hot reload

namespace {
std::filesystem::file_time_type mtime(const std::filesystem::path& path) {
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(path, ec);
    return ec ? std::filesystem::file_time_type::min() : t;
}
}  // namespace

void Renderer::watch(Recipe& recipe) {
    recipe.watched.clear();
    for (const auto& module : {recipe.vertex, recipe.fragment}) {
        if (!module || module->source_path.empty()) continue;
        for (const auto& dep : module->dependencies) recipe.watched[dep] = mtime(dep);
    }
}

Handle Renderer::create_pipeline(std::shared_ptr<const ShaderModule> fragment,
                                 std::shared_ptr<const ShaderModule> vertex,
                                 const PipelineOptions& options, const std::string& name) {
    if (!fragment) throw Error("create_pipeline needs a fragment shader");
    const GraphicsPipelineDesc desc = target_pipeline_desc(
        vertex ? vertex.get() : &fullscreen_vertex_shader(), fragment.get(), options);
    const Handle handle = resources()->create_graphics_pipeline(desc, name);
    Recipe r{handle, false, std::move(vertex), std::move(fragment), options, name, {}, {}};
    watch(r);
    if (!r.watched.empty()) recipes_.push_back(std::move(r));
    return handle;
}

Handle Renderer::create_effect(std::shared_ptr<const ShaderModule> fragment, BlendMode blend,
                               const std::string& name) {
    PipelineOptions options;
    options.blend = blend;
    const Handle handle = create_pipeline(fragment, nullptr, options, name);
    prune_effects();
    effects_.push_back({handle, std::move(fragment), options, name, {}});
    return handle;
}

void Renderer::prune_effects() {
    // Forget effects whose pipeline was released; their depth variant goes with them.
    std::erase_if(effects_, [this](const EffectSource& e) {
        if (resources_->pipeline(e.pipeline) != nullptr) return false;
        if (!e.depth_variant.is_null()) resources_->destroy_pipeline(e.depth_variant);
        return true;
    });
}

Handle Renderer::effect_pipeline_for_pass(Handle pipeline) {
    if (depth_target_.is_null()) return pipeline;
    const Pipeline* p = resources_->pipeline(pipeline);
    if (p == nullptr || p->depth_format != VK_FORMAT_UNDEFINED) return pipeline;
    prune_effects();
    auto it = std::find_if(effects_.begin(), effects_.end(),
                           [&](const EffectSource& e) { return e.pipeline == pipeline; });
    if (it == effects_.end()) return pipeline;  // not an effect: require_depth_match reports it
    if (it->depth_variant.is_null()) {
        GraphicsPipelineDesc desc =
            target_pipeline_desc(&fullscreen_vertex_shader(), it->fragment.get(), it->options);
        desc.depth_format = kDepthFormat;  // matches the pass; depth test and write stay off
        it->depth_variant = resources_->create_graphics_pipeline(desc, it->name);
    }
    return it->depth_variant;
}

void Renderer::reload_effect_variant(Handle pipeline,
                                     const std::shared_ptr<const ShaderModule>& fragment) {
    auto it = std::find_if(effects_.begin(), effects_.end(),
                           [&](const EffectSource& e) { return e.pipeline == pipeline; });
    if (it == effects_.end()) return;
    it->fragment = fragment;
    if (it->depth_variant.is_null() || resources_->pipeline(it->depth_variant) == nullptr) return;
    GraphicsPipelineDesc desc =
        target_pipeline_desc(&fullscreen_vertex_shader(), fragment.get(), it->options);
    desc.depth_format = kDepthFormat;
    resources_->replace_pipeline(it->depth_variant, resources_->build_graphics(desc, it->name));
}

Handle Renderer::create_compute_pipeline(std::shared_ptr<const ShaderModule> compute,
                                         const std::string& name) {
    if (!compute) throw Error("create_compute_pipeline needs a compute shader");
    const Handle handle = resources()->create_compute_pipeline(*compute, name);
    Recipe r{handle, true, nullptr, std::move(compute), {}, name, {}, {}};
    watch(r);
    if (!r.watched.empty()) recipes_.push_back(std::move(r));
    return handle;
}

bool Renderer::rebuild(Recipe& r) {
    auto reload = [this](const std::shared_ptr<const ShaderModule>& m)
        -> std::shared_ptr<const ShaderModule> {
        if (!m || m->source_path.empty()) return m;
        return std::make_shared<ShaderModule>(
            shaders_->load_file(m->source_path, m->forced_stage, m->defines));
    };
    try {
        auto fragment = reload(r.fragment);
        auto vertex = reload(r.vertex);
        Pipeline rebuilt;
        if (r.compute) {
            rebuilt = resources_->build_compute(*fragment, r.name);
        } else {
            const GraphicsPipelineDesc desc = target_pipeline_desc(
                vertex ? vertex.get() : &fullscreen_vertex_shader(), fragment.get(), r.options);
            rebuilt = resources_->build_graphics(desc, r.name);
        }
        resources_->replace_pipeline(r.pipeline, std::move(rebuilt));
        if (!r.compute) reload_effect_variant(r.pipeline, fragment);
        r.fragment = std::move(fragment);
        r.vertex = std::move(vertex);
        r.error.clear();
        watch(r);
        return true;
    } catch (const Error& e) {
        r.error = e.what();
        std::fprintf(stderr, "[pyvkgame] shader reload failed for %s:\n%s\n", r.name.c_str(), e.what());
        for (auto& [path, time] : r.watched) time = mtime(path);  // retry on the next change
        return false;
    }
}

std::size_t Renderer::reload_shaders() {
    if (!resources_) throw Error("Renderer is closed");
    std::size_t rebuilt = 0;
    // Drop recipes of released pipelines.
    std::erase_if(recipes_, [this](const Recipe& r) { return resources_->pipeline(r.pipeline) == nullptr; });
    for (Recipe& r : recipes_) {
        const bool changed = std::any_of(r.watched.begin(), r.watched.end(), [](const auto& entry) {
            return mtime(entry.first) != entry.second;
        });
        if (changed && rebuild(r)) ++rebuilt;
    }
    return rebuilt;
}

std::vector<std::string> Renderer::shader_errors() const {
    std::vector<std::string> out;
    for (const Recipe& r : recipes_)
        if (!r.error.empty()) out.push_back(r.name + ": " + r.error);
    return out;
}

void Renderer::apply_effect(Handle pipeline, Handle source, std::span<const std::uint8_t> push,
                            Filter filter) {
    require_frame("apply()");
    Command c = make_command(pipeline, false, push);
    const TextureInfo* src = resources_->texture_info(source);
    if (src == nullptr) throw Error("Effect source texture was released");
    const Handle current = target_.is_null() ? canvas_ : target_;
    if (source == current) throw Error("An effect can't read the target it draws into");
    if (source == depth_target_) throw Error("An effect can't read the depth target of its pass");
    c.handle = effect_pipeline_for_pass(pipeline);
    require_depth_match(*resources_->pipeline(c.handle));
    c.kind = CommandKind::Effect;
    c.source = source;
    c.filter = filter;
    c.counts = {3, 1, 0};
    // Magic members are filled at record time; make room for the whole block.
    c.push_size = std::max(c.push_size, resources_->pipeline(pipeline)->push_constant_size);
    commands_.push_back(c);
}

void Renderer::push_label(const std::string& name) {
    require_frame("debug_group()");
    Command c;
    c.kind = CommandKind::PushLabel;
    c.label = static_cast<std::uint32_t>(labels_.size());
    labels_.push_back(name);
    commands_.push_back(c);
    ++label_depth_;
}

void Renderer::pop_label_unchecked() {
    Command c;
    c.kind = CommandKind::PopLabel;
    commands_.push_back(c);
    --label_depth_;
}

void Renderer::pop_label() {
    require_frame("debug_group()");
    if (label_depth_ == 0) throw Error("pop_label() without a matching push_label()");
    Command c;
    c.kind = CommandKind::PopLabel;
    commands_.push_back(c);
    --label_depth_;
}

void Renderer::fill_effect_members(const Pipeline& pipeline, std::uint8_t* push,
                                   std::uint32_t push_size, Handle source, VkExtent2D target,
                                   Filter filter) const {
    const TextureInfo* src = resources_->texture_info(source);
    const std::uint32_t source_index = src ? src->index : ResourceManager::kMissingTexture;
    const float source_size[2] = {src ? float(src->width) : 1.0f, src ? float(src->height) : 1.0f};
    const float resolution[2] = {float(target.width), float(target.height)};
    const float t = static_cast<float>(time());
    const auto frame = static_cast<std::uint32_t>(frame_count_);
    const std::uint32_t sampler = sampler_index(filter, Wrap::Clamp);
    for (const PushConstantMember& m : pipeline.push_constants) {
        if (m.name == "source" && m.size == 4) write_member(push, push_size, m, &source_index, 4);
        else if (m.name == "sampler_index" && m.size == 4) write_member(push, push_size, m, &sampler, 4);
        else if (m.name == "source_size" && m.size == 8) write_member(push, push_size, m, source_size, 8);
        else if (m.name == "resolution" && m.size == 8) write_member(push, push_size, m, resolution, 8);
        else if (m.name == "time" && m.size == 4 && m.kind == ScalarKind::Float) write_member(push, push_size, m, &t, 4);
        else if (m.name == "frame" && m.size == 4 && m.kind != ScalarKind::Float) write_member(push, push_size, m, &frame, 4);
    }
}

std::pair<float, float> Renderer::draw_text(Font& font, std::u32string_view text, float x, float y,
                                            const TextOptions& options, std::uint32_t color) {
    require_frame("draw_text()");
    const TextLayout layout = font.layout(text, options);
    font.flush();
    if (!layout.glyphs.empty()) {
        // Bindless index of every atlas page (glyphs of several pages share one sprite run).
        std::vector<std::uint32_t> pages(font.page_count());
        for (std::size_t i = 0; i < pages.size(); ++i) {
            const TextureInfo* atlas = resources_->texture_info(font.texture(i));
            if (atlas == nullptr) throw Error("Font was released");
            pages[i] = atlas->index;
        }
        SpriteInstance* out = push_sprites(layout.glyphs.size());
        const std::uint32_t sampler = sampler_shape(sampler_index(Filter::Linear, Wrap::Clamp),
                                                    SpriteShape::Texture);
        const float ox = std::round(x), oy = std::round(y);
        for (const PlacedGlyph& g : layout.glyphs) {
            SpriteInstance& s = *out++;
            s = SpriteInstance{};
            s.pos[0] = ox + g.x;
            s.pos[1] = oy + g.y;
            s.size[0] = g.w;
            s.size[1] = g.h;
            s.uv[0] = g.u0;
            s.uv[1] = g.v0;
            s.uv[2] = g.u1;
            s.uv[3] = g.v1;
            s.color = color;
            s.texture = pages[g.page];
            s.sampler_shape = sampler;
        }
    }
    return {layout.width, layout.height};
}

// ---------------------------------------------------------------- frame

bool Renderer::begin_frame() {
    if (!context_) throw Error("Renderer is closed");
    if (in_frame_) throw Error("begin_frame() called twice without end_frame()");
    begin_simulation();  // no-op when the game already called it (or without Streamline)
    if (streamline_active() && !render_submit_open_) {
        // Game logic is over; waiting for a frame slot and recording count as render submit.
        Streamline::instance().marker(LatencyMarker::SimulationEnd);
        Streamline::instance().marker(LatencyMarker::RenderSubmitStart);
        render_submit_open_ = true;
    }
    if (!ensure_swapchain()) return false;
    if (auto_reload_) {
        const double now = now_seconds();
        if (now - last_reload_check_ >= 0.25) {
            last_reload_check_ = now;
            reload_shaders();
        }
    }

    Frame& f = frames_[current_frame_];
    VkDevice device = context_->device();
    check(vkWaitForFences(device, 1, &f.in_flight, VK_TRUE, kNoTimeout), "vkWaitForFences");
    gpu_->collect();

    VkResult acquired = vkAcquireNextImageKHR(device, swapchain_->handle(), kNoTimeout,
                                              f.image_available, VK_NULL_HANDLE, &image_index_);
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
        needs_rebuild_ = true;
        return false;
    }
    if (acquired == VK_SUBOPTIMAL_KHR) {
        needs_rebuild_ = true;  // still usable this frame
    } else {
        check(acquired, "vkAcquireNextImageKHR");
    }

    check(vkResetFences(device, 1, &f.in_flight), "vkResetFences");
    check(vkResetCommandPool(device, f.pool, 0), "vkResetCommandPool");
    ensure_canvas();
    prepare_dlss();
    commands_.clear();
    sprite_count_ = 0;
    labels_.clear();
    canvas_cameras_.clear();
    label_depth_ = 0;
    target_ = Handle{};
    depth_target_ = Handle{};
    camera_ = Camera{};
    in_frame_ = true;
    return true;
}

void Renderer::record_passes(VkCommandBuffer cmd, VkDeviceAddress sprite_address) {
    VkDescriptorSet set = resources_->descriptor_set();
    VkPipelineLayout layout = resources_->pipeline_layout();

    Handle current = canvas_;  // the target the next pass renders into
    Handle current_depth;      // its depth attachment (null = none)
    std::optional<float> depth_clear;  // clear value for the next pass's depth attachment
    const VkImageLayout depth_layout = context_->separate_depth_layouts()
                                           ? VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL
                                           : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    constexpr VkPipelineStageFlags2 kDepthStages = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                                   VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    bool open = false;
    bool canvas_cleared = false;
    bool compute_set_bound = false;
    VkExtent2D extent{};
    VkPipeline bound = VK_NULL_HANDLE;
    const bool labels = context_->debug_labels() && vkCmdBeginDebugUtilsLabelEXT != nullptr;

    auto end_pass = [&] {
        if (!open) return;
        vkCmdEndRendering(cmd);
        auto access = resources_->texture_access(current);
        image_barrier(cmd, access->image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        *access->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        if (!current_depth.is_null()) {  // later commands may sample it
            if (auto depth = resources_->texture_access(current_depth)) {
                image_barrier(cmd, depth->image, depth_layout,
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, kDepthStages,
                              VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                              VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                              VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
                *depth->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            }
        }
        open = false;
    };
    auto begin_pass = [&](const Color* clear) {
        auto access = resources_->texture_access(current);
        if (!access) throw Error("Render target was released during the frame");
        image_barrier(cmd, access->image, *access->layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);
        *access->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        extent = {access->info->width, access->info->height};

        Color canvas_clear = clear_color_;
        const bool first_canvas_use = current == canvas_ && !canvas_cleared;
        if (current == canvas_) canvas_cleared = true;
        if (!clear && first_canvas_use) clear = &canvas_clear;

        VkRenderingAttachmentInfo color{};
        color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        color.imageView = access->view;
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        if (clear) color.clearValue = clear_value(*clear, true);
        VkRenderingInfo info{};
        info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        info.renderArea = {{0, 0}, extent};
        info.layerCount = 1;
        info.colorAttachmentCount = 1;
        info.pColorAttachments = &color;
        VkRenderingAttachmentInfo depth{};
        if (!current_depth.is_null()) {
            auto d = resources_->texture_access(current_depth);
            if (!d) throw Error("Depth target was released during the frame");
            image_barrier(cmd, d->image, *d->layout, depth_layout,
                          VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                          VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                              VK_ACCESS_2_TRANSFER_WRITE_BIT,
                          kDepthStages,
                          VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                              VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                          VK_IMAGE_ASPECT_DEPTH_BIT);
            *d->layout = depth_layout;
            depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            depth.imageView = d->view;
            depth.imageLayout = depth_layout;
            depth.loadOp = depth_clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
            depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            if (depth_clear) depth.clearValue.depthStencil = {*depth_clear, 0};
            depth_clear.reset();
            info.pDepthAttachment = &depth;
        }
        vkCmdBeginRendering(cmd, &info);

        const VkViewport vp{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
        const VkRect2D scissor{{0, 0}, extent};
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
        bound = VK_NULL_HANDLE;
        open = true;
        ++stats_.passes;
    };

    for (const Command& c : commands_) {
        switch (c.kind) {
            case CommandKind::Dispatch: {
                const Pipeline* p = resources_->pipeline(c.handle);
                if (p == nullptr) break;
                end_pass();  // compute runs outside render passes, in submission order
                // Everything recorded before (draws, other dispatches) → this dispatch.
                memory_barrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                               VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                               VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
                if (!compute_set_bound) {
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set,
                                            0, nullptr);
                    compute_set_bound = true;
                }
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p->handle);
                if (c.push_size > 0)
                    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_ALL, 0, c.push_size, c.push.data());
                vkCmdDispatch(cmd, c.counts[0], c.counts[1], c.counts[2]);
                // This dispatch's writes → everything after it.
                memory_barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                               VK_ACCESS_2_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                               VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
                bound = VK_NULL_HANDLE;
                ++stats_.dispatches;
                break;
            }
            case CommandKind::PushLabel:
                if (labels) {
                    VkDebugUtilsLabelEXT label{};
                    label.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
                    label.pLabelName = labels_[c.label].c_str();
                    vkCmdBeginDebugUtilsLabelEXT(cmd, &label);
                }
                break;
            case CommandKind::PopLabel:
                if (labels) vkCmdEndDebugUtilsLabelEXT(cmd);
                break;
            case CommandKind::Effect: {
                const Pipeline* p = resources_->pipeline(c.handle);
                if (p == nullptr) break;
                if (!open) begin_pass(nullptr);
                if (p->handle != bound) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->handle);
                    bound = p->handle;
                }
                std::array<std::uint8_t, 128> push = c.push;
                fill_effect_members(*p, push.data(), c.push_size, c.source, extent, c.filter);
                if (c.push_size > 0)
                    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_ALL, 0, c.push_size, push.data());
                vkCmdDraw(cmd, 3, 1, 0, 0);
                ++stats_.draw_calls;
                break;
            }
            case CommandKind::SetTarget:
                end_pass();
                current = c.handle.is_null() ? canvas_ : c.handle;
                current_depth = c.depth;
                depth_clear = c.clear_depth;
                if (depth_clear) begin_pass(nullptr);  // clear now, even if nothing is drawn
                break;
            case CommandKind::Clear:
                end_pass();
                begin_pass(&c.color);
                break;
            case CommandKind::Draw: {
                const Pipeline* p = resources_->pipeline(c.handle);
                if (p == nullptr) break;
                if (!open) begin_pass(nullptr);
                if (p->handle != bound) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->handle);
                    bound = p->handle;
                }
                if (c.push_size > 0)
                    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_ALL, 0, c.push_size, c.push.data());
                vkCmdDraw(cmd, c.counts[0], c.counts[1], c.counts[2], 0);
                ++stats_.draw_calls;
                break;
            }
            case CommandKind::Sprites: {
                if (c.sprite_count == 0) break;
                if (!open) begin_pass(nullptr);
                const Pipeline* p = resources_->pipeline(
                    sprite_pipelines_[current_depth.is_null() ? 0 : 1]
                                     [static_cast<std::size_t>(c.blend)]);
                if (p->handle != bound) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->handle);
                    bound = p->handle;
                }
                SpritePush push{};
                push.sprites = c.sprite_source != 0 ? c.sprite_source : sprite_address;
                push.target_size[0] = float(extent.width);
                push.target_size[1] = float(extent.height);
                push.camera_pos[0] = c.camera.x;
                push.camera_pos[1] = c.camera.y;
                push.camera_zoom = c.camera.zoom;
                push.camera_rotation = c.camera.rotation;
                vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_ALL, 0, sizeof push, &push);
                vkCmdDraw(cmd, 6, c.sprite_count, 0, c.first_sprite);
                ++stats_.draw_calls;
                stats_.sprites += c.sprite_count;
                break;
            }
        }
    }
    end_pass();
    if (!canvas_cleared) {  // nothing touched the canvas: still clear it
        current = canvas_;
        current_depth = Handle{};
        begin_pass(nullptr);
        end_pass();
    }
}

void Renderer::ensure_post_targets() {
    const auto [w, h] = logical_size();
    for (Handle& t : post_targets_) {
        if (!t.is_null()) {
            const TextureInfo* info = resources_->texture_info(t);
            if (info && info->width == w && info->height == h) continue;
            resources_->destroy_texture(t);
        }
        t = resources_->create_render_target(w, h);
    }
}

Handle Renderer::record_post_effects(VkCommandBuffer cmd) {
    if (post_effects_.empty()) return canvas_;
    ensure_post_targets();
    VkDescriptorSet set = resources_->descriptor_set();
    VkPipelineLayout layout = resources_->pipeline_layout();
    Handle source = canvas_;
    std::size_t i = 0;
    for (const PostEffect& effect : post_effects_) {
        const Pipeline* p = resources_->pipeline(effect.pipeline);
        if (p == nullptr) continue;
        if (p->color_format != kTargetFormat || p->compute ||
            p->depth_format != VK_FORMAT_UNDEFINED)
            throw Error("Post effect '" + p->name + "' is not a fullscreen effect pipeline");
        const Handle dst = post_targets_[i++ % 2];
        auto access = resources_->texture_access(dst);
        const VkExtent2D extent{access->info->width, access->info->height};
        image_barrier(cmd, access->image, *access->layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        VkRenderingAttachmentInfo color{};
        color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        color.imageView = access->view;
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;  // the effect covers every pixel
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo info{};
        info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        info.renderArea = {{0, 0}, extent};
        info.layerCount = 1;
        info.colorAttachmentCount = 1;
        info.pColorAttachments = &color;
        vkCmdBeginRendering(cmd, &info);
        const VkViewport vp{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
        const VkRect2D scissor{{0, 0}, extent};
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->handle);
        std::array<std::uint8_t, 128> push{};
        const std::uint32_t size =
            std::max<std::uint32_t>(p->push_constant_size, std::uint32_t(effect.push.size()));
        if (size > kPushConstantSize) throw Error("Post effect push constants exceed 128 bytes");
        if (!effect.push.empty()) std::memcpy(push.data(), effect.push.data(), effect.push.size());
        fill_effect_members(*p, push.data(), size, source, extent, effect.filter);
        if (size > 0) vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_ALL, 0, size, push.data());
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);
        image_barrier(cmd, access->image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        *access->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        ++stats_.passes;
        ++stats_.draw_calls;
        source = dst;
    }
    return source;
}

void Renderer::set_motion_depth(Handle depth) {
    if (!context_) throw Error("Renderer is closed");
    if (!depth.is_null()) {
        const TextureInfo* info = resources_->texture_info(depth);
        if (info == nullptr) throw Error("Depth target was released");
        if (!info->depth) throw Error("motion_depth must be a depth target (create_depth_target)");
    }
    motion_depth_ = depth;
}

void Renderer::set_ui_layer(Handle target) {
    if (!context_) throw Error("Renderer is closed");
    if (!target.is_null()) {
        const TextureInfo* info = resources_->texture_info(target);
        if (info == nullptr) throw Error("UI layer texture was released");
        if (!info->render_target)
            throw Error("The UI layer must be a render target (create_render_target)");
    }
    ui_layer_ = target;
}

void Renderer::record_present(VkCommandBuffer cmd, VkImage image, VkImageView view,
                              VkExtent2D extent, Handle shown, Filter filter) {
    // The UI layer is sampled by the window pass: it must be readable (a target never drawn
    // into this frame may still be in its initial layout).
    std::optional<TextureAccess> ui;
    if (!ui_layer_.is_null()) ui = resources_->texture_access(ui_layer_);
    if (ui && *ui->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        image_barrier(cmd, ui->image, *ui->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        *ui->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    image_barrier(cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);

    VkRenderingAttachmentInfo color{};
    color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    color.imageView = view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;  // letterbox bars
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue = clear_value(letterbox_color_, is_srgb(swapchain_->format()));
    VkRenderingInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.renderArea = {{0, 0}, extent};
    info.layerCount = 1;
    info.colorAttachmentCount = 1;
    info.pColorAttachments = &color;
    vkCmdBeginRendering(cmd, &info);

    const Viewport v = viewport();
    const TextureInfo* canvas = resources_->texture_info(shown);
    if (v.width > 0 && v.height > 0 && canvas != nullptr) {
        const VkViewport vp{float(v.x), float(v.y), float(v.width), float(v.height), 0.0f, 1.0f};
        const VkRect2D scissor{{v.x, v.y}, {v.width, v.height}};
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        VkDescriptorSet set = resources_->descriptor_set();
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, resources_->pipeline_layout(),
                                0, 1, &set, 0, nullptr);
        // UPSCALE: the edge-adaptive upscaler when the canvas is enlarged (and DLSS did not
        // already produce a window-sized image).
        const bool upscale = scale_mode_ == ScaleMode::Upscale &&
                             (v.width > canvas->width || v.height > canvas->height);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          resources_->pipeline(upscale ? upscale_pipeline_ : present_pipeline_)->handle);
        const std::uint32_t push[3] = {canvas->index, sampler_index(filter, Wrap::Clamp), 0};
        vkCmdPushConstants(cmd, resources_->pipeline_layout(), VK_SHADER_STAGE_ALL, 0, sizeof push,
                           push);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        ++stats_.draw_calls;
        if (ui) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              resources_->pipeline(present_alpha_pipeline_)->handle);
            const std::uint32_t ui_push[3] = {ui->info->index,
                                              sampler_index(scale_filter_, Wrap::Clamp), 1};
            vkCmdPushConstants(cmd, resources_->pipeline_layout(), VK_SHADER_STAGE_ALL, 0,
                               sizeof ui_push, ui_push);
            vkCmdDraw(cmd, 3, 1, 0, 0);
            ++stats_.draw_calls;
        }
    }
    vkCmdEndRendering(cmd);
    ++stats_.passes;
}

std::optional<Capture> Renderer::end_frame(bool capture) {
    if (!context_) throw Error("Renderer is closed");
    if (!in_frame_) throw Error("end_frame() called without a successful begin_frame()");
    in_frame_ = false;
    if (capture && !swapchain_->can_capture())
        throw Error("This surface does not allow reading back swapchain images");

    Frame& f = frames_[current_frame_];
    VkCommandBuffer cmd = f.cmd;
    VkImage image = swapchain_->image(image_index_);
    const VkExtent2D extent = swapchain_->extent();
    const std::uint64_t submit_value = gpu_->next_value();
    stats_ = FrameStats{};

    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(cmd, &begin), "vkBeginCommandBuffer");

    // 1. Uploads and ray tracing builds, 2. sprite data, 3. passes and dispatches in submission order,
    // 4. post-processing of the canvas, 5. window pass.
    while (label_depth_ > 0) pop_label_unchecked();
    resources_->record_uploads(cmd, submit_value);
    ray_tracing_->record_builds(cmd, current_frame_);  // acceleration structures, then passes
    const VkDeviceAddress sprite_address = sprite_buffers_->finish(current_frame_, sprite_count_);
    record_passes(cmd, sprite_address);
    const Handle post = record_post_effects(cmd);
    Filter present_filter = scale_filter_;
    const Handle shown = record_dlss(cmd, post, present_filter);
    record_present(cmd, image, swapchain_->view(image_index_), extent, shown, present_filter);

    GpuBuffer readback;
    if (capture) {
        readback = gpu_->create_buffer(VkDeviceSize{extent.width} * extent.height * 4,
                                       VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUsage::Readback);
        image_barrier(cmd, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                      VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {extent.width, extent.height, 1};
        vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1,
                               &region);
        image_barrier(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, 0,
                      VK_PIPELINE_STAGE_2_NONE, 0);
    } else {
        image_barrier(cmd, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_NONE, 0);
    }
    // Make shader/transfer writes visible to the host (buffer.read(), captures).
    memory_barrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");
    commands_.clear();
    sprite_count_ = 0;

    // Submit: wait for the acquired image, signal present + the GPU timeline.
    VkSemaphore finished = render_finished_[image_index_];
    VkSemaphoreSubmitInfo wait{};
    wait.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    wait.semaphore = f.image_available;
    wait.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkSemaphoreSubmitInfo signals[2]{};
    signals[0].sType = signals[1].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signals[0].semaphore = finished;
    signals[0].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    signals[1].semaphore = gpu_->timeline();
    signals[1].value = submit_value;
    signals[1].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo cmd_info{};
    cmd_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    cmd_info.commandBuffer = cmd;

    VkSubmitInfo2 submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.waitSemaphoreInfoCount = 1;
    submit.pWaitSemaphoreInfos = &wait;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &cmd_info;
    submit.signalSemaphoreInfoCount = 2;
    submit.pSignalSemaphoreInfos = signals;
    if (VkResult r = vkQueueSubmit2(context_->queue(), 1, &submit, f.in_flight); r != VK_SUCCESS) {
        gpu_->destroy_buffer(readback);
        throw VulkanError("vkQueueSubmit2", r);
    }
    gpu_->mark_submitted();
    Streamline& sl = Streamline::instance();
    const bool markers = streamline_active();
    if (markers) {
        sl.marker(LatencyMarker::RenderSubmitEnd);
        sl.marker(LatencyMarker::PresentStart);
    }

    VkSwapchainKHR swapchain = swapchain_->handle();
    VkPresentInfoKHR present{};
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &finished;
    present.swapchainCount = 1;
    present.pSwapchains = &swapchain;
    present.pImageIndices = &image_index_;
    const VkResult presented = vkQueuePresentKHR(context_->queue(), &present);
    if (markers) sl.marker(LatencyMarker::PresentEnd);
    simulation_open_ = false;
    render_submit_open_ = false;
    if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR) {
        needs_rebuild_ = true;
    } else if (presented != VK_SUCCESS) {
        gpu_->destroy_buffer(readback);
        throw VulkanError("vkQueuePresentKHR", presented);
    }

    std::optional<Capture> result;
    if (capture) {
        check(vkWaitForFences(context_->device(), 1, &f.in_flight, VK_TRUE, kNoTimeout),
              "vkWaitForFences");
        gpu_->invalidate_buffer(readback);
        Capture c;
        c.width = extent.width;
        c.height = extent.height;
        const auto* src = static_cast<const std::uint8_t*>(readback.mapped);
        c.rgba.assign(src, src + std::size_t(extent.width) * extent.height * 4);
        if (is_bgra(swapchain_->format())) {
            for (std::size_t i = 0; i < c.rgba.size(); i += 4) std::swap(c.rgba[i], c.rgba[i + 2]);
        }
        gpu_->destroy_buffer(readback);
        result = std::move(c);
    }

    current_frame_ = (current_frame_ + 1) % kFramesInFlight;
    ++frame_count_;
    return result;
}

// ---------------------------------------------------------------- Streamline: Reflex + DLSS

bool Renderer::streamline_active() const noexcept { return context_ && context_->streamline(); }

std::string Renderer::streamline_error() const {
    const Streamline& sl = Streamline::instance();
    if (!streamline_active()) {
        if (!sl.last_error().empty()) return sl.last_error();
        return "Streamline is off (create the Renderer with streamline=True)";
    }
    if (sl.reflex_supported() && sl.dlss_supported()) return {};
    if (!sl.last_error().empty()) return sl.last_error();
    std::string why;
    if (!sl.reflex_supported())
        why = "Reflex is not supported here (sl.reflex.dll/sl.pcl.dll missing or driver too old)";
    if (!sl.dlss_supported()) {
        if (!why.empty()) why += "; ";
        why += "DLSS is not supported here (sl.dlss.dll/nvngx_dlss.dll missing or not an RTX GPU)";
    }
    return why;
}

void Renderer::begin_simulation() {
    if (!context_) throw Error("Renderer is closed");
    if (in_frame_) throw Error("begin_simulation() must be called before begin_frame()");
    if (simulation_open_ || !streamline_active()) return;
    Streamline& sl = Streamline::instance();
    sl.new_frame(frame_count_);
    sl.reflex_sleep();
    sl.marker(LatencyMarker::SimulationStart);
    simulation_open_ = true;
}

bool Renderer::reflex_available() const noexcept {
    return streamline_active() && Streamline::instance().reflex_supported();
}

bool Renderer::reflex_low_latency_available() const {
    return reflex_available() && Streamline::instance().reflex_low_latency_available();
}

void Renderer::set_reflex_mode(ReflexMode mode) {
    reflex_mode_ = mode;
    if (streamline_active()) Streamline::instance().set_reflex_options(reflex_mode_, reflex_limit_us_);
}

void Renderer::set_reflex_frame_limit_us(std::uint32_t us) {
    reflex_limit_us_ = us;
    if (streamline_active()) Streamline::instance().set_reflex_options(reflex_mode_, reflex_limit_us_);
}

LatencyReport Renderer::latency_report() const {
    if (!reflex_available()) return {};
    return Streamline::instance().latency_report();
}

bool Renderer::dlss_available() const noexcept {
    return streamline_active() && Streamline::instance().dlss_supported() && resources_ &&
           resources_->storage_supported();
}

std::pair<std::uint32_t, std::uint32_t> Renderer::dlss_render_size(DlssQuality quality) const {
    if (!context_) throw Error("Renderer is closed");
    const VkExtent2D e = swapchain_extent();
    Streamline::RenderSize rs;
    if (dlss_available() && Streamline::instance().dlss_render_size(quality, e.width, e.height, rs))
        return {rs.width, rs.height};
    const float scale = dlss_scale_factor(quality);
    return {std::max<std::uint32_t>(1, std::uint32_t(std::lround(float(e.width) / scale))),
            std::max<std::uint32_t>(1, std::uint32_t(std::lround(float(e.height) / scale)))};
}

Camera Renderer::frame_motion_camera() const noexcept {
    if (motion_camera_) return *motion_camera_;
    const auto best = std::max_element(
        canvas_cameras_.begin(), canvas_cameras_.end(),
        [](const auto& a, const auto& b) { return a.second < b.second; });
    return best != canvas_cameras_.end() ? best->first : Camera{};
}

void Renderer::release_dlss() noexcept {
    if (resources_ && resources_->alive()) {
        for (Handle* h : {&dlss_.depth, &dlss_.motion, &dlss_.output}) {
            if (!h->is_null()) resources_->destroy_texture(*h);  // freed once the GPU is done
        }
    }
    dlss_.depth = dlss_.motion = dlss_.output = Handle{};
    dlss_.in_w = dlss_.in_h = dlss_.out_w = dlss_.out_h = 0;
}

void Renderer::prepare_dlss() {
    dlss_.ready = false;
    if (scale_mode_ != ScaleMode::Dlss) {
        dlss_.status = "scale_mode is not DLSS";
        dlss_.quality.reset();
        dlss_.has_prev = false;
        return;
    }
    if (!dlss_available()) {
        dlss_.status = streamline_error();
        if (dlss_.status.empty()) dlss_.status = "DLSS is unavailable";
        dlss_.quality.reset();
        return;
    }
    const auto [in_w, in_h] = logical_size();
    const Viewport v = viewport();
    if (v.width < in_w || v.height < in_h || in_w == 0 || in_h == 0) {
        dlss_.status = "the window viewport is smaller than the canvas (DLSS only upscales)";
        dlss_.quality.reset();
        return;
    }
    // The mode closest to the actual ratio, as long as it accepts this render size
    // (DLSS takes any render size within the range of a mode).
    Streamline& sl = Streamline::instance();
    const float ratio = std::min(float(v.width) / float(in_w), float(v.height) / float(in_h));
    std::vector<DlssQuality> order = {DlssQuality::Dlaa, DlssQuality::Quality,
                                      DlssQuality::Balanced, DlssQuality::Performance,
                                      DlssQuality::UltraPerformance};
    std::stable_sort(order.begin(), order.end(), [ratio](DlssQuality a, DlssQuality b) {
        return std::fabs(std::log(ratio / dlss_scale_factor(a))) <
               std::fabs(std::log(ratio / dlss_scale_factor(b)));
    });
    std::optional<DlssQuality> chosen;
    for (DlssQuality q : order) {
        Streamline::RenderSize rs;
        if (!sl.dlss_render_size(q, v.width, v.height, rs)) continue;
        const bool ranged = rs.max_width > 0 && rs.max_height > 0;
        const bool fits = ranged ? (in_w >= rs.min_width && in_w <= rs.max_width &&
                                    in_h >= rs.min_height && in_h <= rs.max_height)
                                 : (in_w == rs.width && in_h == rs.height);
        if (fits) {
            chosen = q;
            break;
        }
    }
    if (!chosen) {
        dlss_.status = "the canvas size is outside the range of every DLSS mode for this window";
        dlss_.quality.reset();
        return;
    }
    if (dlss_.depth.is_null() || in_w != dlss_.in_w || in_h != dlss_.in_h ||
        v.width != dlss_.out_w || v.height != dlss_.out_h) {
        if (!dlss_.depth.is_null()) {
            context_->wait_idle();  // frames in flight may still use the internal DLSS images
            sl.dlss_free();
        }
        release_dlss();
        dlss_.depth = resources_->create_storage_texture(in_w, in_h, TextureFormat::R32Float);
        dlss_.motion = resources_->create_storage_texture(in_w, in_h, TextureFormat::Rgba16Float);
        dlss_.output =
            resources_->create_storage_texture(v.width, v.height, TextureFormat::Rgba16Float);
        dlss_.in_w = in_w;
        dlss_.in_h = in_h;
        dlss_.out_w = v.width;
        dlss_.out_h = v.height;
        dlss_.reset = true;
    }
    if (chosen != dlss_.quality) dlss_.reset = true;
    dlss_.quality = chosen;
    dlss_.ready = true;
    dlss_.status.clear();
}

Handle Renderer::record_dlss(VkCommandBuffer cmd, Handle shown, Filter& filter) {
    dlss_.active = false;
    if (!dlss_.ready) return shown;
    auto color = resources_->texture_access(shown);
    auto depth = resources_->texture_access(dlss_.depth);
    auto motion = resources_->texture_access(dlss_.motion);
    auto output = resources_->texture_access(dlss_.output);
    if (!color || !depth || !motion || !output || color->info->width != dlss_.in_w ||
        color->info->height != dlss_.in_h) {
        dlss_.status = "DLSS images do not match the canvas";
        return shown;
    }
    if (dlss_motion_pipeline_.is_null()) {
        const ShaderModule cs =
            shaders_->from_spirv(words(kDlssMotionCompSpirv), "<builtin>/dlss_motion.comp");
        dlss_motion_pipeline_ = resources_->create_compute_pipeline(cs, "<builtin>/dlss_motion");
    }
    // Storage textures stay in GENERAL once their initial clear ran (start of this frame).
    for (TextureAccess* a : {&*depth, &*motion, &*output}) {
        if (*a->layout != VK_IMAGE_LAYOUT_GENERAL) {
            image_barrier(cmd, a->image, *a->layout, VK_IMAGE_LAYOUT_GENERAL,
                          VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                          VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
            *a->layout = VK_IMAGE_LAYOUT_GENERAL;
        }
    }

    // 1. Motion vectors (the previous DLSS pass read them: barrier): from the 3D
    //    view-projection and the depth when the game gives them, else from the 2D camera.
    std::optional<TextureAccess> depth_in;
    if (motion_view_proj_ && !motion_depth_.is_null()) {
        depth_in = resources_->texture_access(motion_depth_);
        if (depth_in && (depth_in->info->width != dlss_.in_w || depth_in->info->height != dlss_.in_h))
            depth_in.reset();
    }
    const bool use_3d = depth_in.has_value();
    if (use_3d != dlss_.source_3d) dlss_.reset = true;  // other vectors: drop the history
    memory_barrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                   VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    VkDescriptorSet set = resources_->descriptor_set();
    const Camera cam = frame_motion_camera();
    if (use_3d) {
        if (dlss_motion3d_pipeline_.is_null()) {
            const ShaderModule cs = shaders_->from_spirv(words(kDlssMotion3dCompSpirv),
                                                         "<builtin>/dlss_motion3d.comp");
            dlss_motion3d_pipeline_ =
                resources_->create_compute_pipeline(cs, "<builtin>/dlss_motion3d");
        }
        if (*depth_in->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
            image_barrier(cmd, depth_in->image, *depth_in->layout,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
            *depth_in->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
        const Mat4& current = *motion_view_proj_;
        const Mat4& previous = (dlss_.has_prev && dlss_.source_3d) ? dlss_.prev_view_proj : current;
        const Mat4 reproject = mat_mul(previous, mat_inverse(current));
        struct Motion3dPush {
            float reproject[16];  // column-major for GLSL
            std::uint32_t motion, depth_out, depth_in, sprite_count;
            float size[2];
            VkDeviceAddress sprites;
        } push{};
        push.sprite_count = motion_sprite_count_;
        push.sprites = motion_sprites_;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) push.reproject[j * 4 + i] = reproject[i * 4 + j];
        push.motion = motion->info->index;
        push.depth_out = depth->info->index;
        push.depth_in = depth_in->info->index;
        push.size[0] = float(dlss_.in_w);
        push.size[1] = float(dlss_.in_h);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                          resources_->pipeline(dlss_motion3d_pipeline_)->handle);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, resources_->pipeline_layout(),
                                0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cmd, resources_->pipeline_layout(), VK_SHADER_STAGE_ALL, 0, sizeof push,
                           &push);
    } else {
        const Camera prev = dlss_.has_prev && !dlss_.source_3d ? dlss_.prev_camera : cam;
        struct MotionPush {
            std::uint32_t dst, pad;
            float size[2], pos[2], zoom, rotation, prev_pos[2], prev_zoom, prev_rotation;
        } push{motion->info->index, 0,          {float(dlss_.in_w), float(dlss_.in_h)},
               {cam.x, cam.y},      cam.zoom,   cam.rotation,
               {prev.x, prev.y},    prev.zoom,  prev.rotation};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                          resources_->pipeline(dlss_motion_pipeline_)->handle);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, resources_->pipeline_layout(),
                                0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cmd, resources_->pipeline_layout(), VK_SHADER_STAGE_ALL, 0, sizeof push,
                           &push);
    }
    vkCmdDispatch(cmd, (dlss_.in_w + 7) / 8, (dlss_.in_h + 7) / 8, 1);
    ++stats_.dispatches;
    memory_barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                   VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);

    // 2. The input colour is read by DLSS.
    if (*color->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        image_barrier(cmd, color->image, *color->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
        *color->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }

    // 3. DLSS records its own compute work (and rebinds pipelines and descriptor sets).
    auto image = [](const TextureAccess& a) {
        DlssImage img;
        img.image = a.image;
        img.view = a.view;
        img.layout = *a.layout;
        img.format = to_vk(a.info->format);
        img.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (a.info->render_target) img.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        if (a.info->storage) img.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
        img.width = a.info->width;
        img.height = a.info->height;
        return img;
    };
    DlssInputs in;
    in.color = image(*color);
    in.depth = image(*depth);
    in.motion = image(*motion);
    in.output = image(*output);
    in.quality = *dlss_.quality;
    in.reset = dlss_.reset || !dlss_.has_prev;
    Streamline& sl = Streamline::instance();
    if (!sl.dlss_evaluate(cmd, in)) {
        dlss_.status = "DLSS evaluation failed: " + sl.last_error();
        return shown;
    }
    memory_barrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                   VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    dlss_.prev_camera = cam;
    if (use_3d) dlss_.prev_view_proj = *motion_view_proj_;
    dlss_.source_3d = use_3d;
    dlss_.has_prev = true;
    dlss_.reset = false;
    dlss_.active = true;
    filter = Filter::Nearest;  // the output already has the size of the viewport
    return dlss_.output;
}

}  // namespace pvk
