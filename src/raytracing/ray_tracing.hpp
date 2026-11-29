#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include <vulkan/vulkan_core.h>

#include "memory/gpu.hpp"
#include "resources/slot_table.hpp"

namespace pvk {

/// Row-major 3×4 affine transform (VkTransformMatrixKHR layout): identity by default.
using Transform3x4 = std::array<float, 12>;
constexpr Transform3x4 kIdentityTransform{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};

/// One placement of a geometry in a scene.
struct RayInstance {
    Handle geometry;
    Transform3x4 transform = kIdentityTransform;
    std::uint32_t custom_index = 0;  ///< 24 bits, read with rayQueryGet...InstanceCustomIndexEXT
    std::uint8_t mask = 0xFF;        ///< ANDed with the ray's cull mask
};

/// Pack an instance for the GPU. Throws if custom_index does not fit in 24 bits.
VkAccelerationStructureInstanceKHR pack_instance(const RayInstance& instance,
                                                 VkDeviceAddress geometry_address);

/// Round `value` up to a multiple of `alignment` (a power of two, or 0 / 1 for none).
constexpr VkDeviceSize align_up(VkDeviceSize value, VkDeviceSize alignment) noexcept {
    return alignment > 1 ? (value + alignment - 1) & ~(alignment - 1) : value;
}

/// Acceleration structures for ray queries (VK_KHR_acceleration_structure + VK_KHR_ray_query).
///
/// A *geometry* is a bottom-level structure built once from triangles. A *scene* is a
/// top-level structure over instances of geometries; shaders reach it through its device
/// address (a uint64_t push constant). Builds are recorded at the start of the next frame's
/// command buffer, before any draw or dispatch, with coarse barriers: every command of a
/// frame sees the instances set last before end_frame().
class RayTracing {
public:
    static constexpr std::uint32_t kFramesInFlight = 2;

    RayTracing(Gpu& gpu, bool supported);
    ~RayTracing();
    RayTracing(const RayTracing&) = delete;
    RayTracing& operator=(const RayTracing&) = delete;

    /// Destroy everything (renderer closing). Later calls throw.
    void shutdown() noexcept;
    [[nodiscard]] bool alive() const noexcept { return gpu_ != nullptr; }
    [[nodiscard]] bool supported() const noexcept { return supported_; }

    /// `vertices`: xyz triplets. `indices`: triangle list (empty → vertices are a triangle
    /// list). `opaque` geometries skip any-hit handling (candidates are always committed).
    Handle create_geometry(std::span<const float> vertices, std::span<const std::uint32_t> indices,
                           bool opaque = true);
    void destroy_geometry(Handle geometry);
    [[nodiscard]] std::uint32_t triangle_count(Handle geometry) const;
    [[nodiscard]] bool geometry_alive(Handle geometry) const noexcept;

    Handle create_scene(std::uint32_t max_instances);
    void destroy_scene(Handle scene);
    /// Replace the scene's instances; the scene is rebuilt at the next frame.
    void set_instances(Handle scene, std::vector<RayInstance> instances);
    [[nodiscard]] std::uint32_t instance_count(Handle scene) const;
    [[nodiscard]] std::uint32_t max_instances(Handle scene) const;
    [[nodiscard]] VkDeviceAddress scene_address(Handle scene) const;

    /// Record pending geometry and scene builds. `frame_slot` < kFramesInFlight picks the
    /// instance upload buffer that is free for the frame being recorded.
    void record_builds(VkCommandBuffer cmd, std::uint32_t frame_slot);
    [[nodiscard]] std::size_t pending_builds() const noexcept;

    [[nodiscard]] std::size_t geometry_count() const noexcept { return geometries_.live_count(); }
    [[nodiscard]] std::size_t scene_count() const noexcept { return scenes_.live_count(); }

private:
    struct Structure {
        VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
        GpuBuffer storage;
        VkDeviceAddress address = 0;
    };
    struct Geometry {
        Structure as;
        GpuBuffer vertices, indices;  ///< build inputs, freed after the build
        std::uint32_t vertex_count = 0;
        std::uint32_t triangle_count = 0;
        bool indexed = false;
        bool opaque = true;
        bool built = false;
    };
    struct Scene {
        Structure as;
        std::array<GpuBuffer, kFramesInFlight> instance_buffers;
        VkDeviceSize scratch_size = 0;
        std::uint32_t max_instances = 0;
        std::vector<RayInstance> instances;
        bool dirty = true;  ///< rebuilt at the next frame (also: built once when created)
    };

    Gpu& gpu() const;
    void require_supported() const;
    Structure create_structure(VkAccelerationStructureTypeKHR type, VkDeviceSize size);
    void destroy_structure(Structure& s) noexcept;
    void destroy_geometry_now(Geometry& g) noexcept;
    void destroy_scene_now(Scene& s) noexcept;
    GpuBuffer& scratch(VkDeviceSize size);

    Gpu* gpu_ = nullptr;
    bool supported_ = false;
    VkDeviceSize scratch_alignment_ = 1;
    SlotTable<Geometry> geometries_;
    SlotTable<Scene> scenes_;
    std::vector<Handle> pending_geometries_;
    GpuBuffer scratch_;  ///< shared by every build of a frame (builds are serialised)
    bool geometry_destroyed_ = false;  ///< scenes referencing it must drop the instance
};

}  // namespace pvk
