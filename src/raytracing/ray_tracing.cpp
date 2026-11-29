#include "raytracing/ray_tracing.hpp"

#include <volk.h>

#include <algorithm>
#include <cstring>
#include <string>

#include "core/context.hpp"
#include "core/error.hpp"

namespace pvk {
namespace {

constexpr VkBufferUsageFlags kBuildInput =
    VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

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

GpuBuffer upload_input(Gpu& gpu, const void* data, VkDeviceSize size) {
    GpuBuffer b = gpu.create_buffer(size, kBuildInput, MemoryUsage::Upload);
    std::memcpy(b.mapped, data, static_cast<std::size_t>(size));
    gpu.flush_buffer(b);
    return b;
}

}  // namespace

VkAccelerationStructureInstanceKHR pack_instance(const RayInstance& instance,
                                                 VkDeviceAddress geometry_address) {
    if (instance.custom_index > 0xFFFFFFu)
        throw Error("Ray instance custom_index must fit in 24 bits (< 16777216)");
    VkAccelerationStructureInstanceKHR out{};
    std::memcpy(&out.transform, instance.transform.data(), sizeof(out.transform));
    out.instanceCustomIndex = instance.custom_index;
    out.mask = instance.mask;
    out.instanceShaderBindingTableRecordOffset = 0;
    out.flags = 0;
    out.accelerationStructureReference = geometry_address;
    return out;
}

RayTracing::RayTracing(Gpu& gpu, bool supported) : gpu_(&gpu), supported_(supported) {
    if (!supported_) return;
    VkPhysicalDeviceAccelerationStructurePropertiesKHR props{};
    props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
    VkPhysicalDeviceProperties2 p2{};
    p2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    p2.pNext = &props;
    vkGetPhysicalDeviceProperties2(gpu.context().physical_device(), &p2);
    scratch_alignment_ = std::max<VkDeviceSize>(props.minAccelerationStructureScratchOffsetAlignment, 1);
}

RayTracing::~RayTracing() { shutdown(); }

Gpu& RayTracing::gpu() const {
    if (gpu_ == nullptr) throw Error("The renderer that owns this ray tracing object is closed");
    return *gpu_;
}

void RayTracing::require_supported() const {
    gpu();
    if (!supported_)
        throw Error("Ray queries are not available on this device (needs VK_KHR_acceleration_structure "
                    "and VK_KHR_ray_query; check Renderer.ray_query_supported)");
}

void RayTracing::shutdown() noexcept {
    if (gpu_ == nullptr) return;
    gpu_->flush();
    geometries_.for_each([&](Handle, Geometry& g) { destroy_geometry_now(g); });
    geometries_.clear();
    scenes_.for_each([&](Handle, Scene& s) { destroy_scene_now(s); });
    scenes_.clear();
    pending_geometries_.clear();
    if (scratch_.buffer) gpu_->destroy_buffer(scratch_);
    scratch_ = {};
    gpu_ = nullptr;
}

RayTracing::Structure RayTracing::create_structure(VkAccelerationStructureTypeKHR type,
                                                   VkDeviceSize size) {
    Gpu& g = gpu();
    Structure s;
    s.storage = g.create_buffer(size,
                                VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                MemoryUsage::GpuOnly);
    VkAccelerationStructureCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    info.buffer = s.storage.buffer;
    info.size = size;
    info.type = type;
    if (VkResult r = vkCreateAccelerationStructureKHR(g.device(), &info, nullptr, &s.handle);
        r != VK_SUCCESS) {
        g.destroy_buffer(s.storage);
        throw VulkanError("vkCreateAccelerationStructureKHR", r);
    }
    VkAccelerationStructureDeviceAddressInfoKHR address{};
    address.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
    address.accelerationStructure = s.handle;
    s.address = vkGetAccelerationStructureDeviceAddressKHR(g.device(), &address);
    return s;
}

void RayTracing::destroy_structure(Structure& s) noexcept {
    if (s.handle) vkDestroyAccelerationStructureKHR(gpu_->device(), s.handle, nullptr);
    if (s.storage.buffer) gpu_->destroy_buffer(s.storage);
    s = {};
}

void RayTracing::destroy_geometry_now(Geometry& g) noexcept {
    destroy_structure(g.as);
    if (g.vertices.buffer) gpu_->destroy_buffer(g.vertices);
    if (g.indices.buffer) gpu_->destroy_buffer(g.indices);
}

void RayTracing::destroy_scene_now(Scene& s) noexcept {
    destroy_structure(s.as);
    for (GpuBuffer& b : s.instance_buffers)
        if (b.buffer) gpu_->destroy_buffer(b);
}

// ---------------------------------------------------------------- geometries

namespace {

VkAccelerationStructureGeometryKHR triangles_geometry(VkDeviceAddress vertices,
                                                      std::uint32_t vertex_count,
                                                      VkDeviceAddress indices, bool opaque) {
    VkAccelerationStructureGeometryKHR geometry{};
    geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geometry.flags = opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : 0;
    auto& t = geometry.geometry.triangles;
    t.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    t.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    t.vertexData.deviceAddress = vertices;
    t.vertexStride = 12;
    t.maxVertex = vertex_count > 0 ? vertex_count - 1 : 0;
    t.indexType = indices ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_NONE_KHR;
    t.indexData.deviceAddress = indices;
    return geometry;
}

}  // namespace

Handle RayTracing::create_geometry(std::span<const float> vertices,
                                   std::span<const std::uint32_t> indices, bool opaque) {
    require_supported();
    if (vertices.size() % 3 != 0) throw Error("Ray geometry vertices must be xyz triplets");
    const auto vertex_count = static_cast<std::uint32_t>(vertices.size() / 3);
    const bool indexed = !indices.empty();
    const std::size_t corner_count = indexed ? indices.size() : vertex_count;
    if (corner_count == 0 || corner_count % 3 != 0)
        throw Error("Ray geometry needs a whole number of triangles (indices or vertices % 3 == 0)");
    for (std::uint32_t i : indices)
        if (i >= vertex_count)
            throw Error("Ray geometry index " + std::to_string(i) + " is out of range (" +
                        std::to_string(vertex_count) + " vertices)");

    Gpu& g = gpu();
    Geometry geo;
    geo.vertex_count = vertex_count;
    geo.triangle_count = static_cast<std::uint32_t>(corner_count / 3);
    geo.indexed = indexed;
    geo.opaque = opaque;
    geo.vertices = upload_input(g, vertices.data(), vertices.size_bytes());
    try {
        if (indexed) geo.indices = upload_input(g, indices.data(), indices.size_bytes());

        const VkAccelerationStructureGeometryKHR geometry = triangles_geometry(
            geo.vertices.address, vertex_count, indexed ? geo.indices.address : 0, opaque);
        VkAccelerationStructureBuildGeometryInfoKHR build{};
        build.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        build.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        build.geometryCount = 1;
        build.pGeometries = &geometry;
        VkAccelerationStructureBuildSizesInfoKHR sizes{};
        sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
        vkGetAccelerationStructureBuildSizesKHR(g.device(),
                                                VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                                &build, &geo.triangle_count, &sizes);
        geo.as = create_structure(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                                  sizes.accelerationStructureSize);
    } catch (...) {
        if (gpu_) {
            g.destroy_buffer(geo.vertices);
            if (geo.indices.buffer) g.destroy_buffer(geo.indices);
        }
        throw;
    }
    const Handle h = geometries_.insert(std::move(geo));
    pending_geometries_.push_back(h);
    return h;
}

void RayTracing::destroy_geometry(Handle geometry) {
    if (gpu_ == nullptr) return;
    std::optional<Geometry> g = geometries_.retire(geometry);
    if (!g) return;
    const std::uint32_t index = geometry.index;
    geometry_destroyed_ = true;
    gpu_->defer([this, g = std::move(*g), index]() mutable {
        destroy_geometry_now(g);
        geometries_.release(index);
    });
}

std::uint32_t RayTracing::triangle_count(Handle geometry) const {
    gpu();
    const Geometry* g = geometries_.get(geometry);
    if (g == nullptr) throw Error("Ray geometry was released");
    return g->triangle_count;
}

bool RayTracing::geometry_alive(Handle geometry) const noexcept {
    return gpu_ != nullptr && geometries_.get(geometry) != nullptr;
}

// ---------------------------------------------------------------- scenes

namespace {

VkAccelerationStructureGeometryKHR instances_geometry(VkDeviceAddress instances) {
    VkAccelerationStructureGeometryKHR geometry{};
    geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    auto& i = geometry.geometry.instances;
    i.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    i.arrayOfPointers = VK_FALSE;
    i.data.deviceAddress = instances;
    return geometry;
}

}  // namespace

Handle RayTracing::create_scene(std::uint32_t max_instances) {
    require_supported();
    if (max_instances == 0) throw Error("A ray scene needs room for at least one instance");
    Gpu& g = gpu();
    Scene scene;
    scene.max_instances = max_instances;

    const VkAccelerationStructureGeometryKHR geometry = instances_geometry(0);
    VkAccelerationStructureBuildGeometryInfoKHR build{};
    build.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    build.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build.geometryCount = 1;
    build.pGeometries = &geometry;
    VkAccelerationStructureBuildSizesInfoKHR sizes{};
    sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    vkGetAccelerationStructureBuildSizesKHR(g.device(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                            &build, &max_instances, &sizes);
    scene.scratch_size = sizes.buildScratchSize;

    const VkDeviceSize instance_bytes =
        VkDeviceSize{max_instances} * sizeof(VkAccelerationStructureInstanceKHR);
    try {
        for (GpuBuffer& b : scene.instance_buffers)
            b = g.create_buffer(instance_bytes, kBuildInput, MemoryUsage::Upload);
        scene.as = create_structure(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
                                    sizes.accelerationStructureSize);
    } catch (...) {
        for (GpuBuffer& b : scene.instance_buffers)
            if (b.buffer) g.destroy_buffer(b);
        throw;
    }
    return scenes_.insert(std::move(scene));
}

void RayTracing::destroy_scene(Handle scene) {
    if (gpu_ == nullptr) return;
    std::optional<Scene> s = scenes_.retire(scene);
    if (!s) return;
    const std::uint32_t index = scene.index;
    gpu_->defer([this, s = std::move(*s), index]() mutable {
        destroy_scene_now(s);
        scenes_.release(index);
    });
}

void RayTracing::set_instances(Handle scene, std::vector<RayInstance> instances) {
    gpu();
    Scene* s = scenes_.get(scene);
    if (s == nullptr) throw Error("Ray scene was released");
    if (instances.size() > s->max_instances)
        throw Error("Ray scene holds at most " + std::to_string(s->max_instances) +
                    " instances, got " + std::to_string(instances.size()));
    for (const RayInstance& i : instances) {
        if (geometries_.get(i.geometry) == nullptr) throw Error("Ray instance uses a released geometry");
        if (i.custom_index > 0xFFFFFFu)
            throw Error("Ray instance custom_index must fit in 24 bits (< 16777216)");
    }
    s->instances = std::move(instances);
    s->dirty = true;
}

std::uint32_t RayTracing::instance_count(Handle scene) const {
    gpu();
    const Scene* s = scenes_.get(scene);
    if (s == nullptr) throw Error("Ray scene was released");
    return static_cast<std::uint32_t>(s->instances.size());
}

std::uint32_t RayTracing::max_instances(Handle scene) const {
    gpu();
    const Scene* s = scenes_.get(scene);
    if (s == nullptr) throw Error("Ray scene was released");
    return s->max_instances;
}

VkDeviceAddress RayTracing::scene_address(Handle scene) const {
    gpu();
    const Scene* s = scenes_.get(scene);
    if (s == nullptr) throw Error("Ray scene was released");
    return s->as.address;
}

std::size_t RayTracing::pending_builds() const noexcept {
    std::size_t n = pending_geometries_.size();
    const_cast<SlotTable<Scene>&>(scenes_).for_each([&](Handle, Scene& s) { n += s.dirty ? 1 : 0; });
    return n;
}

GpuBuffer& RayTracing::scratch(VkDeviceSize size) {
    if (scratch_.size < size) {
        if (scratch_.buffer) {
            GpuBuffer old = scratch_;
            gpu_->defer([this, old]() mutable { gpu_->destroy_buffer(old); });
        }
        scratch_ = gpu().create_buffer(std::max<VkDeviceSize>(size, 64 * 1024),
                                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                           VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                       MemoryUsage::GpuOnly);
    }
    return scratch_;
}

// ---------------------------------------------------------------- recording

void RayTracing::record_builds(VkCommandBuffer cmd, std::uint32_t frame_slot) {
    if (gpu_ == nullptr || !supported_) return;
    if (frame_slot >= kFramesInFlight) throw Error("record_builds: bad frame slot");

    // A destroyed geometry may still be referenced by scenes: drop those instances.
    if (geometry_destroyed_) {
        scenes_.for_each([&](Handle, Scene& s) {
            const auto dead = [&](const RayInstance& i) { return geometries_.get(i.geometry) == nullptr; };
            if (std::any_of(s.instances.begin(), s.instances.end(), dead)) {
                std::erase_if(s.instances, dead);
                s.dirty = true;
            }
        });
        geometry_destroyed_ = false;
    }

    std::vector<Handle> geometries;
    for (Handle h : pending_geometries_)
        if (geometries_.get(h) != nullptr) geometries.push_back(h);
    pending_geometries_.clear();
    std::vector<Handle> scenes;
    scenes_.for_each([&](Handle h, Scene& s) {
        if (s.dirty) scenes.push_back(h);
    });
    if (geometries.empty() && scenes.empty()) return;

    // ---- bottom level: every pending geometry, each in its own scratch region
    if (!geometries.empty()) {
        std::vector<VkAccelerationStructureGeometryKHR> descs(geometries.size());
        std::vector<VkAccelerationStructureBuildGeometryInfoKHR> builds(geometries.size());
        std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges(geometries.size());
        std::vector<VkDeviceSize> offsets(geometries.size());
        VkDeviceSize total = 0;
        for (std::size_t i = 0; i < geometries.size(); ++i) {
            Geometry& g = *geometries_.get(geometries[i]);
            descs[i] = triangles_geometry(g.vertices.address, g.vertex_count,
                                          g.indexed ? g.indices.address : 0, g.opaque);
            VkAccelerationStructureBuildGeometryInfoKHR& b = builds[i];
            b.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
            b.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
            b.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
            b.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
            b.dstAccelerationStructure = g.as.handle;
            b.geometryCount = 1;
            b.pGeometries = &descs[i];
            VkAccelerationStructureBuildSizesInfoKHR sizes{};
            sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
            vkGetAccelerationStructureBuildSizesKHR(gpu_->device(),
                                                    VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                                    &b, &g.triangle_count, &sizes);
            offsets[i] = total;
            total = align_up(total + sizes.buildScratchSize, scratch_alignment_);
            ranges[i] = {g.triangle_count, 0, 0, 0};
        }
        GpuBuffer& s = scratch(total + scratch_alignment_);
        const VkDeviceAddress base = align_up(s.address, scratch_alignment_);
        std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> range_ptrs(geometries.size());
        for (std::size_t i = 0; i < geometries.size(); ++i) {
            builds[i].scratchData.deviceAddress = base + offsets[i];
            range_ptrs[i] = &ranges[i];
        }
        // Earlier frames may still use the scratch buffer (same queue: ordered by the barrier).
        memory_barrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                       VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                       VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR |
                           VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
        vkCmdBuildAccelerationStructuresKHR(cmd, static_cast<std::uint32_t>(builds.size()),
                                            builds.data(), range_ptrs.data());
        for (Handle h : geometries) {
            Geometry& g = *geometries_.get(h);
            g.built = true;
            // The build inputs are only read by this frame's build.
            GpuBuffer vertices = g.vertices, indices = g.indices;
            g.vertices = {};
            g.indices = {};
            gpu_->defer([this, vertices, indices]() mutable {
                gpu_->destroy_buffer(vertices);
                if (indices.buffer) gpu_->destroy_buffer(indices);
            });
        }
    }

    // ---- top level: dirty scenes
    if (!scenes.empty()) {
        std::vector<VkAccelerationStructureGeometryKHR> descs(scenes.size());
        std::vector<VkAccelerationStructureBuildGeometryInfoKHR> builds(scenes.size());
        std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges(scenes.size());
        std::vector<VkDeviceSize> offsets(scenes.size());
        VkDeviceSize total = 0;
        for (std::size_t i = 0; i < scenes.size(); ++i) {
            Scene& sc = *scenes_.get(scenes[i]);
            GpuBuffer& upload = sc.instance_buffers[frame_slot];
            auto* dst = static_cast<VkAccelerationStructureInstanceKHR*>(upload.mapped);
            for (std::size_t k = 0; k < sc.instances.size(); ++k) {
                const Geometry& g = *geometries_.get(sc.instances[k].geometry);
                dst[k] = pack_instance(sc.instances[k], g.as.address);
            }
            gpu_->flush_buffer(upload);
            descs[i] = instances_geometry(upload.address);
            VkAccelerationStructureBuildGeometryInfoKHR& b = builds[i];
            b.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
            b.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
            b.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
            b.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
            b.dstAccelerationStructure = sc.as.handle;
            b.geometryCount = 1;
            b.pGeometries = &descs[i];
            offsets[i] = total;
            total = align_up(total + sc.scratch_size, scratch_alignment_);
            ranges[i] = {static_cast<std::uint32_t>(sc.instances.size()), 0, 0, 0};
            sc.dirty = false;
        }
        GpuBuffer& s = scratch(total + scratch_alignment_);
        const VkDeviceAddress base = align_up(s.address, scratch_alignment_);
        std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> range_ptrs(scenes.size());
        for (std::size_t i = 0; i < scenes.size(); ++i) {
            builds[i].scratchData.deviceAddress = base + offsets[i];
            range_ptrs[i] = &ranges[i];
        }
        // Wait for the bottom-level builds above, and for earlier frames still tracing the
        // scenes or using the scratch buffer.
        memory_barrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                       VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                       VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR |
                           VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
        vkCmdBuildAccelerationStructuresKHR(cmd, static_cast<std::uint32_t>(builds.size()),
                                            builds.data(), range_ptrs.data());
    }

    // Everything after this point may trace the new structures.
    memory_barrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                   VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                   VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                   VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_MEMORY_READ_BIT);
}

}  // namespace pvk
