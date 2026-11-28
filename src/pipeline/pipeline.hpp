#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <vulkan/vulkan_core.h>

#include "shader/shader.hpp"

namespace pvk {

enum class BlendMode : std::uint8_t {
    None,           ///< Opaque: overwrite the target.
    Alpha,          ///< Straight alpha: src*a + dst*(1-a).
    Premultiplied,  ///< src + dst*(1-a).
    Additive,       ///< src*a + dst.
    Multiply,       ///< src * dst.
};

enum class Topology : std::uint8_t { Triangles, TriangleStrip, Lines, Points };

struct GraphicsPipelineDesc {
    const ShaderModule* vertex = nullptr;
    const ShaderModule* fragment = nullptr;
    VkFormat color_format = VK_FORMAT_UNDEFINED;
    BlendMode blend = BlendMode::Alpha;
    Topology topology = Topology::Triangles;
};

struct Pipeline {
    VkPipeline handle = VK_NULL_HANDLE;
    bool compute = false;
    std::string name;
    VkFormat color_format = VK_FORMAT_UNDEFINED;  ///< graphics only
    std::uint32_t push_constant_size = 0;
    std::vector<PushConstantMember> push_constants;  ///< merged across stages, by offset
    std::array<std::uint32_t, 3> workgroup_size{1, 1, 1};
};

/// Merge push-constant members of several stages (same block seen from each stage).
std::vector<PushConstantMember> merge_push_constants(
    const std::vector<const ShaderReflection*>& stages);

VkPipeline build_graphics_pipeline(VkDevice device, VkPipelineCache cache, VkPipelineLayout layout,
                                   const GraphicsPipelineDesc& desc);
VkPipeline build_compute_pipeline(VkDevice device, VkPipelineCache cache, VkPipelineLayout layout,
                                  const ShaderModule& module);

}  // namespace pvk
