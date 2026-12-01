#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include <vulkan/vulkan_core.h>

#include <filesystem>

#include "memory/gpu.hpp"
#include "pipeline/pipeline.hpp"
#include "resources/slot_table.hpp"

namespace pvk {

enum class TextureFormat : std::uint8_t {
    Rgba8Srgb,   ///< Colour images (sampling returns linear values).
    Rgba8Unorm,  ///< Data images (normal maps, lookup tables): no conversion.
    Rgba16Float, ///< HDR / accumulation (storage textures).
    Rgba32Float, ///< Full-precision data (storage textures).
    R32Float,    ///< Single-channel data (storage textures).
};

/// Bytes per texel of a format.
std::uint32_t texel_size(TextureFormat format) noexcept;

enum class Filter : std::uint8_t { Nearest, Linear };
enum class Wrap : std::uint8_t { Clamp, Repeat, Mirror };

constexpr std::uint32_t kSamplerCount = 6;
constexpr std::uint32_t sampler_index(Filter f, Wrap w) noexcept {
    return static_cast<std::uint32_t>(f) * 3u + static_cast<std::uint32_t>(w);
}

/// Bytes available to shaders as push constants (guaranteed minimum on every device).
constexpr std::uint32_t kPushConstantSize = 128;

VkFormat to_vk(TextureFormat format) noexcept;

/// Colour format of every render target (the canvas included), so any pipeline can draw
/// into any target.
constexpr VkFormat kTargetFormat = VK_FORMAT_R8G8B8A8_SRGB;

/// Format of every depth target. Shaders sample it as a single float (pvk_textures[index]).
constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;

struct TextureInfo {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    TextureFormat format = TextureFormat::Rgba8Srgb;  ///< R32Float for depth targets
    std::uint32_t index = 0;  ///< Position in the bindless texture table.
    bool render_target = false;
    bool storage = false;  ///< writable from compute (pvk_images[index]); layout GENERAL
    bool depth = false;    ///< depth target (format kDepthFormat), attached by set_target
};

/// Internal access to a texture's Vulkan objects (renderer only).
struct TextureAccess {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkImageLayout* layout = nullptr;  ///< tracked layout, updated by whoever records barriers
    const TextureInfo* info = nullptr;
};

/// Owns textures, buffers, samplers and the bindless descriptor set.
///
/// Every texture is written once into the global `textures[]` array (set 0, binding 0) at
/// its index; shaders pick a texture by index and a sampler from `samplers[]` (binding 1).
/// Pixel uploads are staged at creation time and recorded at the start of the next frame.
class ResourceManager {
public:
    /// `pipeline_cache_file` empty → no persistent pipeline cache.
    ResourceManager(Gpu& gpu, std::filesystem::path pipeline_cache_file = {});
    ~ResourceManager();
    ResourceManager(const ResourceManager&) = delete;
    ResourceManager& operator=(const ResourceManager&) = delete;

    /// Destroy everything (renderer closing). Handles become invalid; later calls throw.
    void shutdown() noexcept;
    [[nodiscard]] bool alive() const noexcept { return gpu_ != nullptr; }

    // ---- textures -------------------------------------------------------------
    /// `pixels` is RGBA8, `row_stride` bytes per row (0 = tightly packed). Null → transparent.
    Handle create_texture(std::uint32_t width, std::uint32_t height, TextureFormat format,
                          const std::uint8_t* pixels, std::size_t row_stride = 0);
    /// A texture that can also be drawn into (format kTargetFormat), cleared to transparent.
    Handle create_render_target(std::uint32_t width, std::uint32_t height);
    /// A depth buffer (format kDepthFormat) passes attach with a render target; shaders can
    /// sample it afterwards. Cleared to 1.0.
    Handle create_depth_target(std::uint32_t width, std::uint32_t height);
    /// A texture compute shaders can write (pvk_images[index]) and anything can sample.
    /// Cleared to zero. Needs Context::storage_images().
    Handle create_storage_texture(std::uint32_t width, std::uint32_t height, TextureFormat format);
    [[nodiscard]] bool storage_supported() const noexcept { return storage_supported_; }
    void update_texture(Handle texture, const std::uint8_t* pixels, std::size_t row_stride = 0);
    /// Replace a sub-rectangle. `pixels` holds width × height RGBA8 texels.
    void update_texture_region(Handle texture, std::uint32_t x, std::uint32_t y,
                               std::uint32_t width, std::uint32_t height,
                               const std::uint8_t* pixels, std::size_t row_stride = 0);
    [[nodiscard]] std::optional<TextureAccess> texture_access(Handle texture) noexcept;
    void destroy_texture(Handle texture);
    [[nodiscard]] const TextureInfo* texture_info(Handle texture) const noexcept;
    [[nodiscard]] std::size_t texture_count() const noexcept { return textures_.live_count(); }
    [[nodiscard]] std::uint32_t max_textures() const noexcept { return max_textures_; }

    static constexpr std::uint32_t kWhiteTexture = 0;    ///< 1×1 opaque white.
    static constexpr std::uint32_t kMissingTexture = 1;  ///< 8×8 magenta/black checker.

    // ---- buffers --------------------------------------------------------------
    /// Storage buffer with a device address. Shared and Dynamic buffers are host-mapped;
    /// GpuOnly buffers live in device-local memory, start zeroed, and are written through
    /// staging copies recorded at the start of the next frame.
    Handle create_buffer(VkDeviceSize size, MemoryUsage memory = MemoryUsage::Shared);
    void destroy_buffer(Handle buffer);
    [[nodiscard]] const GpuBuffer* buffer(Handle buffer) const noexcept;
    [[nodiscard]] std::size_t buffer_count() const noexcept { return buffers_.live_count(); }
    /// Copy bytes into a buffer: directly when it is mapped, else through a staging copy
    /// that runs before the next frame's commands.
    void write_buffer(Handle buffer, const void* data, VkDeviceSize size, VkDeviceSize offset);
    /// Copy bytes out. Mapped buffers are read directly (wait for the GPU first to see its
    /// latest writes); GpuOnly buffers wait for the GPU, apply pending writes and copy
    /// through a readback buffer.
    void read_buffer(Handle buffer, void* out, VkDeviceSize size, VkDeviceSize offset);
    /// Textures released whose bindless slot still waits for the GPU.
    [[nodiscard]] std::size_t retired_textures() const noexcept { return retired_textures_; }

    // ---- pipelines ----------------------------------------------------------------
    Handle create_graphics_pipeline(const GraphicsPipelineDesc& desc, const std::string& name);
    /// Build without registering (used for hot reload).
    Pipeline build_graphics(const GraphicsPipelineDesc& desc, const std::string& name);
    Pipeline build_compute(const ShaderModule& module, const std::string& name);
    Handle create_compute_pipeline(const ShaderModule& module, const std::string& name);
    void destroy_pipeline(Handle pipeline);
    /// Swap in a rebuilt pipeline under the same handle (hot reload). The old VkPipeline is
    /// destroyed once frames using it are done.
    void replace_pipeline(Handle pipeline, Pipeline rebuilt);
    [[nodiscard]] const Pipeline* pipeline(Handle pipeline) const noexcept;
    [[nodiscard]] std::size_t pipeline_count() const noexcept { return pipelines_.live_count(); }
    /// Write the driver pipeline cache to disk (also done at shutdown).
    void save_pipeline_cache() noexcept;

    // ---- frame integration -------------------------------------------------------
    /// Record pending uploads into `cmd`; staging memory is freed after `submit_value`.
    void record_uploads(VkCommandBuffer cmd, std::uint64_t submit_value);
    [[nodiscard]] std::size_t pending_uploads() const noexcept {
        return uploads_.size() + buffer_uploads_.size();
    }

    [[nodiscard]] VkDescriptorSetLayout set_layout() const noexcept { return set_layout_; }
    [[nodiscard]] VkDescriptorSet descriptor_set() const noexcept { return set_; }
    [[nodiscard]] VkPipelineLayout pipeline_layout() const noexcept { return pipeline_layout_; }
    [[nodiscard]] Gpu& gpu() const;

private:
    struct Texture {
        TextureInfo info;
        GpuImage image;
        VkImageView view = VK_NULL_HANDLE;
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    };
    struct Upload {
        Handle texture;
        GpuBuffer staging;  ///< Empty → clear to transparent (depth targets: to 1.0).
        VkOffset2D offset{0, 0};
        VkExtent2D extent{0, 0};  ///< {0,0} → whole texture
    };
    struct BufferUpload {
        Handle buffer;
        GpuBuffer staging;  ///< Empty → fill the range with zeros.
        VkDeviceSize offset = 0;
        VkDeviceSize size = 0;
    };
    Handle create_texture_impl(std::uint32_t width, std::uint32_t height, TextureFormat format,
                               const std::uint8_t* pixels, std::size_t row_stride,
                               bool render_target, bool storage, bool depth = false);
    /// Make room in the texture table: free slots the GPU is done with, waiting for it if
    /// released textures still hold slots. Throws when the table is really full.
    void reserve_texture_slot();
    /// Record pending buffer writes (with barriers on both sides). Staging buffers are
    /// freed after `submit_value`, or right away when `submit_value` is 0 (the caller waits).
    void record_buffer_uploads(VkCommandBuffer cmd, std::uint64_t submit_value,
                               std::vector<GpuBuffer>* staging_out);

    void create_samplers();
    void create_pipeline_cache();
    void create_descriptors();
    void create_default_textures();
    GpuBuffer stage_pixels(std::uint32_t width, std::uint32_t height, const std::uint8_t* pixels,
                           std::size_t row_stride);
    void destroy_texture_now(Texture& texture) noexcept;

    Gpu* gpu_ = nullptr;
    std::uint32_t max_textures_ = 0;
    std::uint32_t max_storage_ = 0;
    bool storage_supported_ = false;
    std::array<VkSampler, kSamplerCount> samplers_{};
    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet set_ = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
    std::filesystem::path pipeline_cache_file_;
    VkPipelineCache pipeline_cache_ = VK_NULL_HANDLE;
    SlotTable<Pipeline> pipelines_;
    SlotTable<Texture> textures_;
    SlotTable<GpuBuffer> buffers_;
    std::vector<Upload> uploads_;
    std::vector<BufferUpload> buffer_uploads_;
    std::size_t retired_textures_ = 0;
};

}  // namespace pvk
