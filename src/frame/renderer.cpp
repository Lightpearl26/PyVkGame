#include "frame/renderer.hpp"

#include <volk.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "core/error.hpp"
#include "embedded/fullscreen_vert.hpp"
#include "frame/swapchain.hpp"
#include "memory/gpu.hpp"
#include "platform/window.hpp"
#include "resources/resources.hpp"
#include "shader/shader.hpp"

namespace pvk {
namespace {

constexpr std::uint64_t kNoTimeout = UINT64_MAX;

void image_barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout old_layout,
                   VkImageLayout new_layout, VkPipelineStageFlags2 src_stage,
                   VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stage,
                   VkAccessFlags2 dst_access) {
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
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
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

}  // namespace

float srgb_to_linear(float c) noexcept {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

Renderer::Renderer(Window& window, const RendererConfig& config)
    : window_(window), vsync_(config.vsync) {
    context_ = std::make_unique<Context>(window_, config.context);
    try {
        const std::filesystem::path cache_dir =
            config.cache_dir.value_or(ShaderSystem::default_cache_dir());
        gpu_ = std::make_unique<Gpu>(*context_);
        resources_ = std::make_shared<ResourceManager>(
            *gpu_, pipeline_cache_path(cache_dir, context_->device_info()));
        shaders_ = std::make_unique<ShaderSystem>(cache_dir);
        const auto [w, h] = window_.framebuffer_size();
        swapchain_ = std::make_unique<Swapchain>(*context_, static_cast<std::uint32_t>(w),
                                                 static_cast<std::uint32_t>(h), vsync_);
        create_frames();
        create_present_semaphores();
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
    fullscreen_vs_.reset();
    shaders_.reset();
    if (resources_) resources_->shutdown();  // Python objects may still hold the (dead) manager
    resources_.reset();
    gpu_.reset();
    context_.reset();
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
        std::vector<std::uint32_t> words(std::begin(kFullscreenVertSpirv),
                                         std::end(kFullscreenVertSpirv));
        fullscreen_vs_ = std::make_unique<ShaderModule>(
            shaders().from_spirv(std::move(words), "<builtin>/fullscreen.vert"));
    }
    return *fullscreen_vs_;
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
    if (needs_rebuild_) rebuild_swapchain();
    return true;
}

void Renderer::require_frame(const char* what) const {
    if (!context_) throw Error("Renderer is closed");
    if (!in_frame_) throw Error(std::string(what) + " must be called between begin_frame() and end_frame()");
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
    c.compute = compute;
    c.pipeline = pipeline;
    c.push_size = static_cast<std::uint32_t>(push.size());
    if (!push.empty()) std::memcpy(c.push.data(), push.data(), push.size());
    return c;
}

void Renderer::draw(Handle pipeline, std::uint32_t vertex_count, std::uint32_t instance_count,
                    std::uint32_t first_vertex, std::span<const std::uint8_t> push_constants) {
    require_frame("draw()");
    Command c = make_command(pipeline, false, push_constants);
    const Pipeline* p = resources_->pipeline(pipeline);
    if (p->color_format != swapchain_->format()) {
        throw Error("Pipeline '" + p->name + "' targets a different colour format than the window");
    }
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

void Renderer::record_commands(VkCommandBuffer cmd, bool graphics) {
    const VkPipelineBindPoint bind_point =
        graphics ? VK_PIPELINE_BIND_POINT_GRAPHICS : VK_PIPELINE_BIND_POINT_COMPUTE;
    VkPipeline bound = VK_NULL_HANDLE;
    for (const Command& c : commands_) {
        if (c.compute == graphics) continue;
        const Pipeline* p = resources_->pipeline(c.pipeline);
        if (p == nullptr) continue;  // destroyed after being queued: skip
        if (p->handle != bound) {
            vkCmdBindPipeline(cmd, bind_point, p->handle);
            bound = p->handle;
        }
        if (c.push_size > 0) {
            vkCmdPushConstants(cmd, resources_->pipeline_layout(), VK_SHADER_STAGE_ALL, 0,
                               c.push_size, c.push.data());
        }
        if (graphics) vkCmdDraw(cmd, c.counts[0], c.counts[1], c.counts[2], 0);
        else vkCmdDispatch(cmd, c.counts[0], c.counts[1], c.counts[2]);
    }
}

bool Renderer::begin_frame() {
    if (!context_) throw Error("Renderer is closed");
    if (in_frame_) throw Error("begin_frame() called twice without end_frame()");
    if (!ensure_swapchain()) return false;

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
    commands_.clear();
    in_frame_ = true;
    return true;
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

    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(cmd, &begin), "vkBeginCommandBuffer");

    // 1. Pending texture uploads.
    resources_->record_uploads(cmd, submit_value);

    // 2. Compute dispatches, then make their writes visible to everything after them.
    VkDescriptorSet set = resources_->descriptor_set();
    VkPipelineLayout layout = resources_->pipeline_layout();
    const bool has_compute = std::any_of(commands_.begin(), commands_.end(),
                                         [](const Command& c) { return c.compute; });
    if (has_compute) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
        record_commands(cmd, false);
        memory_barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                       VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
    }

    // 3. Render pass: clear, then draws.
    image_barrier(cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);

    const bool srgb = is_srgb(swapchain_->format());
    auto enc = [srgb](float c) { return srgb ? srgb_to_linear(c) : c; };
    VkClearValue clear{};
    clear.color = {{enc(clear_color_.r), enc(clear_color_.g), enc(clear_color_.b), clear_color_.a}};

    VkRenderingAttachmentInfo color{};
    color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    color.imageView = swapchain_->view(image_index_);
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue = clear;

    VkRenderingInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering.renderArea = {{0, 0}, extent};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    vkCmdBeginRendering(cmd, &rendering);
    {
        const VkViewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
        const VkRect2D scissor{{0, 0}, extent};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
        record_commands(cmd, true);
    }
    vkCmdEndRendering(cmd);

    // 4. Optional capture, then hand the image to the presentation engine.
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

    // 5. Submit: wait for the acquired image, signal present + the GPU timeline.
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

    VkSwapchainKHR swapchain = swapchain_->handle();
    VkPresentInfoKHR present{};
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &finished;
    present.swapchainCount = 1;
    present.pSwapchains = &swapchain;
    present.pImageIndices = &image_index_;
    const VkResult presented = vkQueuePresentKHR(context_->queue(), &present);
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
        Capture c;
        c.width = extent.width;
        c.height = extent.height;
        gpu_->invalidate_buffer(readback);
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

}  // namespace pvk
