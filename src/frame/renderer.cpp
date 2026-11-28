#include "frame/renderer.hpp"

#include <volk.h>

#include <cmath>

#include "core/error.hpp"
#include "frame/swapchain.hpp"
#include "platform/window.hpp"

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

bool is_srgb(VkFormat format) {
    return format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R8G8B8A8_SRGB ||
           format == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
}

}  // namespace

float srgb_to_linear(float c) noexcept {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

Renderer::Renderer(Window& window, const RendererConfig& config)
    : window_(window), vsync_(config.vsync) {
    context_ = std::make_unique<Context>(window_, config.context);
    try {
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
    context_.reset();
    in_frame_ = false;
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

VkExtent2D Renderer::swapchain_extent() const noexcept {
    return swapchain_ ? swapchain_->extent() : VkExtent2D{0, 0};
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

bool Renderer::begin_frame() {
    if (!context_) throw Error("Renderer is closed");
    if (in_frame_) throw Error("begin_frame() called twice without end_frame()");
    if (!ensure_swapchain()) return false;

    Frame& f = frames_[current_frame_];
    VkDevice device = context_->device();
    check(vkWaitForFences(device, 1, &f.in_flight, VK_TRUE, kNoTimeout), "vkWaitForFences");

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

    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(f.cmd, &begin), "vkBeginCommandBuffer");

    image_barrier(f.cmd, swapchain_->image(image_index_), VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    in_frame_ = true;
    return true;
}

void Renderer::end_frame() {
    if (!in_frame_) throw Error("end_frame() called without a successful begin_frame()");
    in_frame_ = false;
    Frame& f = frames_[current_frame_];

    // Clear in sRGB terms: the swapchain encodes linear values, so convert first.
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
    rendering.renderArea = {{0, 0}, swapchain_->extent()};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    vkCmdBeginRendering(f.cmd, &rendering);
    // Draw passes are recorded here from milestone M3.
    vkCmdEndRendering(f.cmd);

    image_barrier(f.cmd, swapchain_->image(image_index_), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_NONE, 0);
    check(vkEndCommandBuffer(f.cmd), "vkEndCommandBuffer");

    VkSemaphore finished = render_finished_[image_index_];
    VkSemaphoreSubmitInfo wait{};
    wait.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    wait.semaphore = f.image_available;
    wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSemaphoreSubmitInfo signal{};
    signal.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signal.semaphore = finished;
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo cmd_info{};
    cmd_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    cmd_info.commandBuffer = f.cmd;

    VkSubmitInfo2 submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.waitSemaphoreInfoCount = 1;
    submit.pWaitSemaphoreInfos = &wait;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &cmd_info;
    submit.signalSemaphoreInfoCount = 1;
    submit.pSignalSemaphoreInfos = &signal;
    check(vkQueueSubmit2(context_->queue(), 1, &submit, f.in_flight), "vkQueueSubmit2");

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
    } else {
        check(presented, "vkQueuePresentKHR");
    }

    current_frame_ = (current_frame_ + 1) % kFramesInFlight;
    ++frame_count_;
}

}  // namespace pvk
