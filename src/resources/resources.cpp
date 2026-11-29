#include "resources/resources.hpp"

#include <volk.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>

#include "core/context.hpp"
#include "core/error.hpp"

namespace pvk {
namespace {

constexpr std::uint32_t kMaxTexturesCap = 16384;

void barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
             VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
             VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
    VkImageMemoryBarrier2 b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &dep);
}

}  // namespace

VkFormat to_vk(TextureFormat format) noexcept {
    return format == TextureFormat::Rgba8Srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
}

ResourceManager::ResourceManager(Gpu& gpu, std::filesystem::path pipeline_cache_file)
    : gpu_(&gpu), pipeline_cache_file_(std::move(pipeline_cache_file)) {
    try {
        create_pipeline_cache();
        create_samplers();
        create_descriptors();
        create_default_textures();
    } catch (...) {
        shutdown();
        throw;
    }
}

ResourceManager::~ResourceManager() { shutdown(); }

Gpu& ResourceManager::gpu() const {
    if (gpu_ == nullptr) throw Error("The renderer that owns this resource is closed");
    return *gpu_;
}

void ResourceManager::shutdown() noexcept {
    if (gpu_ == nullptr) return;
    gpu_->flush();  // GPU idle and pending deletions done
    VkDevice device = gpu_->device();
    for (Upload& u : uploads_) gpu_->destroy_buffer(u.staging);
    uploads_.clear();
    textures_.for_each([&](Handle, Texture& t) { destroy_texture_now(t); });
    textures_.clear();
    buffers_.for_each([&](Handle, GpuBuffer& b) { gpu_->destroy_buffer(b); });
    buffers_.clear();
    pipelines_.for_each([&](Handle, Pipeline& p) { vkDestroyPipeline(device, p.handle, nullptr); });
    pipelines_.clear();
    save_pipeline_cache();
    if (pipeline_cache_) vkDestroyPipelineCache(device, pipeline_cache_, nullptr);
    pipeline_cache_ = VK_NULL_HANDLE;
    if (pipeline_layout_) vkDestroyPipelineLayout(device, pipeline_layout_, nullptr);
    if (pool_) vkDestroyDescriptorPool(device, pool_, nullptr);
    if (set_layout_) vkDestroyDescriptorSetLayout(device, set_layout_, nullptr);
    for (VkSampler s : samplers_)
        if (s) vkDestroySampler(device, s, nullptr);
    samplers_ = {};
    pipeline_layout_ = VK_NULL_HANDLE;
    pool_ = VK_NULL_HANDLE;
    set_layout_ = VK_NULL_HANDLE;
    set_ = VK_NULL_HANDLE;
    gpu_ = nullptr;
}

void ResourceManager::create_pipeline_cache() {
    std::vector<char> data;
    if (!pipeline_cache_file_.empty()) {
        std::ifstream in(pipeline_cache_file_, std::ios::binary);
        if (in) data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    VkPipelineCacheCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    info.initialDataSize = data.size();
    info.pInitialData = data.empty() ? nullptr : data.data();
    // The driver checks the header (vendor, device, cache UUID) and ignores foreign data.
    if (vkCreatePipelineCache(gpu_->device(), &info, nullptr, &pipeline_cache_) != VK_SUCCESS) {
        info.initialDataSize = 0;
        info.pInitialData = nullptr;
        check(vkCreatePipelineCache(gpu_->device(), &info, nullptr, &pipeline_cache_),
              "vkCreatePipelineCache");
    }
}

void ResourceManager::save_pipeline_cache() noexcept {
    if (gpu_ == nullptr || pipeline_cache_ == VK_NULL_HANDLE || pipeline_cache_file_.empty()) return;
    std::size_t size = 0;
    if (vkGetPipelineCacheData(gpu_->device(), pipeline_cache_, &size, nullptr) != VK_SUCCESS) return;
    std::vector<char> data(size);
    if (vkGetPipelineCacheData(gpu_->device(), pipeline_cache_, &size, data.data()) != VK_SUCCESS)
        return;
    std::error_code ec;
    std::filesystem::create_directories(pipeline_cache_file_.parent_path(), ec);
    const auto tmp = pipeline_cache_file_.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary);
        if (!out) return;
        out.write(data.data(), static_cast<std::streamsize>(size));
    }
    std::filesystem::rename(tmp, pipeline_cache_file_, ec);
}

Handle ResourceManager::create_graphics_pipeline(const GraphicsPipelineDesc& desc,
                                                 const std::string& name) {
    Gpu& gpu = this->gpu();
    Pipeline p;
    p.name = name;
    p.color_format = desc.color_format;
    p.push_constants =
        merge_push_constants({&desc.vertex->reflection, &desc.fragment->reflection});
    p.push_constant_size = std::max(desc.vertex->reflection.push_constant_size,
                                    desc.fragment->reflection.push_constant_size);
    p.handle = build_graphics_pipeline(gpu.device(), pipeline_cache_, pipeline_layout_, desc);
    return pipelines_.insert(std::move(p));
}

Handle ResourceManager::create_compute_pipeline(const ShaderModule& module,
                                                const std::string& name) {
    Gpu& gpu = this->gpu();
    Pipeline p;
    p.name = name;
    p.compute = true;
    p.push_constants = merge_push_constants({&module.reflection});
    p.push_constant_size = module.reflection.push_constant_size;
    p.workgroup_size = module.reflection.workgroup_size;
    p.handle = build_compute_pipeline(gpu.device(), pipeline_cache_, pipeline_layout_, module);
    return pipelines_.insert(std::move(p));
}

void ResourceManager::destroy_pipeline(Handle pipeline) {
    if (gpu_ == nullptr) return;
    std::optional<Pipeline> p = pipelines_.retire(pipeline);
    if (!p) return;
    const std::uint32_t index = pipeline.index;
    gpu_->defer([this, handle = p->handle, index] {
        vkDestroyPipeline(gpu_->device(), handle, nullptr);
        pipelines_.release(index);
    });
}

const Pipeline* ResourceManager::pipeline(Handle pipeline) const noexcept {
    return pipelines_.get(pipeline);
}

void ResourceManager::create_samplers() {
    for (Filter filter : {Filter::Nearest, Filter::Linear}) {
        for (Wrap wrap : {Wrap::Clamp, Wrap::Repeat, Wrap::Mirror}) {
            const VkFilter f = filter == Filter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
            const VkSamplerAddressMode mode =
                wrap == Wrap::Clamp    ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
                : wrap == Wrap::Repeat ? VK_SAMPLER_ADDRESS_MODE_REPEAT
                                       : VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
            VkSamplerCreateInfo info{};
            info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
            info.magFilter = f;
            info.minFilter = f;
            info.mipmapMode = filter == Filter::Nearest ? VK_SAMPLER_MIPMAP_MODE_NEAREST
                                                        : VK_SAMPLER_MIPMAP_MODE_LINEAR;
            info.addressModeU = info.addressModeV = info.addressModeW = mode;
            info.maxLod = VK_LOD_CLAMP_NONE;
            check(vkCreateSampler(gpu_->device(), &info, nullptr,
                                  &samplers_[sampler_index(filter, wrap)]),
                  "vkCreateSampler");
        }
    }
}

void ResourceManager::create_descriptors() {
    VkPhysicalDeviceVulkan12Properties p12{};
    p12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES;
    VkPhysicalDeviceProperties2 props{};
    props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props.pNext = &p12;
    vkGetPhysicalDeviceProperties2(gpu_->context().physical_device(), &props);
    max_textures_ = std::min({kMaxTexturesCap, p12.maxDescriptorSetUpdateAfterBindSampledImages,
                              p12.maxPerStageDescriptorUpdateAfterBindSampledImages});

    VkDescriptorSetLayoutBinding bindings[2]{};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    bindings[0].descriptorCount = max_textures_;
    bindings[0].stageFlags = VK_SHADER_STAGE_ALL;
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    bindings[1].descriptorCount = kSamplerCount;
    bindings[1].stageFlags = VK_SHADER_STAGE_ALL;
    bindings[1].pImmutableSamplers = samplers_.data();

    const VkDescriptorBindingFlags flags[2] = {
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT, 0};
    VkDescriptorSetLayoutBindingFlagsCreateInfo flag_info{};
    flag_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
    flag_info.bindingCount = 2;
    flag_info.pBindingFlags = flags;

    VkDescriptorSetLayoutCreateInfo layout{};
    layout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layout.pNext = &flag_info;
    layout.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
    layout.bindingCount = 2;
    layout.pBindings = bindings;
    check(vkCreateDescriptorSetLayout(gpu_->device(), &layout, nullptr, &set_layout_),
          "vkCreateDescriptorSetLayout");

    const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, max_textures_},
                                           {VK_DESCRIPTOR_TYPE_SAMPLER, kSamplerCount}};
    VkDescriptorPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    pool.maxSets = 1;
    pool.poolSizeCount = 2;
    pool.pPoolSizes = sizes;
    check(vkCreateDescriptorPool(gpu_->device(), &pool, nullptr, &pool_), "vkCreateDescriptorPool");

    VkDescriptorSetAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    alloc.descriptorPool = pool_;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &set_layout_;
    check(vkAllocateDescriptorSets(gpu_->device(), &alloc, &set_), "vkAllocateDescriptorSets");

    VkPushConstantRange push{};
    push.stageFlags = VK_SHADER_STAGE_ALL;
    push.size = kPushConstantSize;
    VkPipelineLayoutCreateInfo pl{};
    pl.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &set_layout_;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &push;
    check(vkCreatePipelineLayout(gpu_->device(), &pl, nullptr, &pipeline_layout_),
          "vkCreatePipelineLayout");
}

void ResourceManager::create_default_textures() {
    const std::uint8_t white[4] = {255, 255, 255, 255};
    const Handle w = create_texture(1, 1, TextureFormat::Rgba8Srgb, white);

    std::uint8_t checker[8 * 8 * 4];
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            const bool magenta = ((x / 2) + (y / 2)) % 2 == 0;
            std::uint8_t* p = checker + (y * 8 + x) * 4;
            p[0] = magenta ? 255 : 0;
            p[1] = 0;
            p[2] = magenta ? 255 : 0;
            p[3] = 255;
        }
    }
    const Handle m = create_texture(8, 8, TextureFormat::Rgba8Srgb, checker);
    if (w.index != kWhiteTexture || m.index != kMissingTexture)
        throw Error("Internal error: default textures got unexpected indices");
}

GpuBuffer ResourceManager::stage_pixels(std::uint32_t width, std::uint32_t height,
                                        const std::uint8_t* pixels, std::size_t row_stride) {
    const std::size_t row = std::size_t{width} * 4;
    if (row_stride == 0) row_stride = row;
    if (row_stride < row) throw Error("row_stride is smaller than width * 4");
    GpuBuffer staging = gpu_->create_buffer(row * height, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                            MemoryUsage::Upload);
    auto* dst = static_cast<std::uint8_t*>(staging.mapped);
    if (row_stride == row) {
        std::memcpy(dst, pixels, row * height);
    } else {
        for (std::uint32_t y = 0; y < height; ++y)
            std::memcpy(dst + y * row, pixels + y * row_stride, row);
    }
    gpu_->flush_buffer(staging);
    return staging;
}

Handle ResourceManager::create_texture(std::uint32_t width, std::uint32_t height,
                                       TextureFormat format, const std::uint8_t* pixels,
                                       std::size_t row_stride) {
    return create_texture_impl(width, height, format, pixels, row_stride, false);
}

Handle ResourceManager::create_render_target(std::uint32_t width, std::uint32_t height) {
    return create_texture_impl(width, height, TextureFormat::Rgba8Srgb, nullptr, 0, true);
}

Handle ResourceManager::create_texture_impl(std::uint32_t width, std::uint32_t height,
                                            TextureFormat format, const std::uint8_t* pixels,
                                            std::size_t row_stride, bool render_target) {
    Gpu& gpu = this->gpu();
    if (width == 0 || height == 0) throw Error("Texture size must be at least 1×1");
    if (textures_.next_index() >= max_textures_)
        throw Error("Too many textures (limit " + std::to_string(max_textures_) + ")");

    Texture tex;
    tex.info = {width, height, format, 0, render_target};

    VkImageCreateInfo image{};
    image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = to_vk(format);
    image.extent = {width, height, 1};
    image.mipLevels = 1;
    image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                  VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (render_target) image.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    tex.image = gpu.create_image(image);

    GpuBuffer staging;
    try {
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = tex.image.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = image.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        check(vkCreateImageView(gpu.device(), &view, nullptr, &tex.view), "vkCreateImageView");
        if (pixels != nullptr) staging = stage_pixels(width, height, pixels, row_stride);
    } catch (...) {
        destroy_texture_now(tex);
        throw;
    }

    const Handle handle = textures_.insert(std::move(tex));
    Texture& stored = *textures_.get(handle);
    stored.info.index = handle.index;

    VkDescriptorImageInfo image_info{};
    image_info.imageView = stored.view;
    image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set_;
    write.dstBinding = 0;
    write.dstArrayElement = handle.index;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = &image_info;
    vkUpdateDescriptorSets(gpu.device(), 1, &write, 0, nullptr);

    uploads_.push_back({handle, staging});
    return handle;
}

void ResourceManager::update_texture(Handle texture, const std::uint8_t* pixels,
                                     std::size_t row_stride) {
    (void)gpu();  // throws if the renderer is closed
    const Texture* tex = textures_.get(texture);
    if (tex == nullptr) throw Error("Texture was destroyed");
    if (pixels == nullptr) throw Error("update_texture needs pixel data");
    uploads_.push_back({texture, stage_pixels(tex->info.width, tex->info.height, pixels, row_stride)});
}

void ResourceManager::update_texture_region(Handle texture, std::uint32_t x, std::uint32_t y,
                                            std::uint32_t width, std::uint32_t height,
                                            const std::uint8_t* pixels, std::size_t row_stride) {
    (void)gpu();
    const Texture* tex = textures_.get(texture);
    if (tex == nullptr) throw Error("Texture was destroyed");
    if (pixels == nullptr) throw Error("update_texture_region needs pixel data");
    if (width == 0 || height == 0) return;
    if (x + width > tex->info.width || y + height > tex->info.height)
        throw Error("Region is outside the texture");
    Upload u{texture, stage_pixels(width, height, pixels, row_stride),
             {static_cast<std::int32_t>(x), static_cast<std::int32_t>(y)}, {width, height}};
    uploads_.push_back(u);
}

std::optional<TextureAccess> ResourceManager::texture_access(Handle texture) noexcept {
    Texture* t = textures_.get(texture);
    if (t == nullptr) return std::nullopt;
    return TextureAccess{t->image.image, t->view, &t->layout, &t->info};
}

void ResourceManager::destroy_texture(Handle texture) {
    if (gpu_ == nullptr) return;  // already freed by shutdown()
    if (texture.index == kWhiteTexture || texture.index == kMissingTexture) return;
    std::optional<Texture> tex = textures_.retire(texture);
    if (!tex) return;
    const std::uint32_t index = texture.index;
    auto owned = std::make_shared<Texture>(std::move(*tex));
    gpu_->defer([this, owned, index] {
        destroy_texture_now(*owned);
        textures_.release(index);
    });
}

void ResourceManager::destroy_texture_now(Texture& texture) noexcept {
    if (texture.view) vkDestroyImageView(gpu_->device(), texture.view, nullptr);
    texture.view = VK_NULL_HANDLE;
    gpu_->destroy_image(texture.image);
}

const TextureInfo* ResourceManager::texture_info(Handle texture) const noexcept {
    const Texture* t = textures_.get(texture);
    return t ? &t->info : nullptr;
}

Handle ResourceManager::create_buffer(VkDeviceSize size, MemoryUsage memory) {
    GpuBuffer b = gpu().create_buffer(
        size,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        memory);
    return buffers_.insert(b);
}

void ResourceManager::destroy_buffer(Handle buffer) {
    if (gpu_ == nullptr) return;
    std::optional<GpuBuffer> b = buffers_.retire(buffer);
    if (!b) return;
    const std::uint32_t index = buffer.index;
    gpu_->defer([this, b = *b, index]() mutable {
        gpu_->destroy_buffer(b);
        buffers_.release(index);
    });
}

const GpuBuffer* ResourceManager::buffer(Handle buffer) const noexcept {
    return buffers_.get(buffer);
}

void ResourceManager::record_uploads(VkCommandBuffer cmd, std::uint64_t submit_value) {
    Gpu& gpu = this->gpu();
    for (Upload& u : uploads_) {
        Texture* tex = textures_.get(u.texture);
        if (tex == nullptr) {  // destroyed before upload: the GPU never saw the staging buffer
            gpu.destroy_buffer(u.staging);
            continue;
        }
        // Previous frames may still be sampling this image: wait for them (execution
        // dependency on earlier submissions) before overwriting it.
        barrier(cmd, tex->image.image, tex->layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                VK_ACCESS_2_TRANSFER_WRITE_BIT);
        if (u.staging.buffer != VK_NULL_HANDLE) {
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageOffset = {u.offset.x, u.offset.y, 0};
            region.imageExtent = u.extent.width == 0
                                     ? VkExtent3D{tex->info.width, tex->info.height, 1}
                                     : VkExtent3D{u.extent.width, u.extent.height, 1};
            vkCmdCopyBufferToImage(cmd, u.staging.buffer, tex->image.image,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            gpu.defer_at(submit_value, [&gpu, staging = u.staging]() mutable {
                gpu.destroy_buffer(staging);
            });
        } else {
            const VkClearColorValue transparent{};
            const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdClearColorImage(cmd, tex->image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 &transparent, 1, &range);
        }
        barrier(cmd, tex->image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        tex->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    uploads_.clear();
}

}  // namespace pvk
