#include "pipeline/pipeline.hpp"

#include <volk.h>

#include <algorithm>

#include "core/error.hpp"

namespace pvk {
namespace {

VkShaderModule make_module(VkDevice device, const ShaderModule& m) {
    VkShaderModuleCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = m.spirv.size() * 4;
    info.pCode = m.spirv.data();
    VkShaderModule module = VK_NULL_HANDLE;
    check(vkCreateShaderModule(device, &info, nullptr, &module), "vkCreateShaderModule");
    return module;
}

void require_compatible(const ShaderModule& m, ShaderStage expected) {
    if (m.reflection.stage != expected) {
        throw Error(m.name + " is a " + stage_name(m.reflection.stage) + " shader, expected " +
                    stage_name(expected));
    }
    if (const std::string err = check_layout_compatibility(m.reflection); !err.empty()) {
        throw Error(m.name + ": " + err);
    }
}

VkPipelineColorBlendAttachmentState blend_state(BlendMode mode) {
    VkPipelineColorBlendAttachmentState s{};
    s.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                       VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    s.colorBlendOp = s.alphaBlendOp = VK_BLEND_OP_ADD;
    switch (mode) {
        case BlendMode::None: s.blendEnable = VK_FALSE; break;
        case BlendMode::Alpha:
            s.blendEnable = VK_TRUE;
            s.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            s.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            s.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            s.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            break;
        case BlendMode::Premultiplied:
            s.blendEnable = VK_TRUE;
            s.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            s.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            s.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            s.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            break;
        case BlendMode::Additive:
            s.blendEnable = VK_TRUE;
            s.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            s.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            s.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            s.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            break;
        case BlendMode::Multiply:
            s.blendEnable = VK_TRUE;
            s.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
            s.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
            s.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            s.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            break;
    }
    return s;
}

VkPrimitiveTopology to_vk(Topology t) {
    switch (t) {
        case Topology::Triangles: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        case Topology::TriangleStrip: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        case Topology::Lines: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
        case Topology::Points: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    }
    return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}

VkCullModeFlags to_vk(CullMode c) {
    switch (c) {
        case CullMode::None: return VK_CULL_MODE_NONE;
        case CullMode::Back: return VK_CULL_MODE_BACK_BIT;
        case CullMode::Front: return VK_CULL_MODE_FRONT_BIT;
    }
    return VK_CULL_MODE_NONE;
}

VkCompareOp to_vk(CompareOp op) {
    switch (op) {
        case CompareOp::Less: return VK_COMPARE_OP_LESS;
        case CompareOp::LessOrEqual: return VK_COMPARE_OP_LESS_OR_EQUAL;
        case CompareOp::Greater: return VK_COMPARE_OP_GREATER;
        case CompareOp::GreaterOrEqual: return VK_COMPARE_OP_GREATER_OR_EQUAL;
        case CompareOp::Always: return VK_COMPARE_OP_ALWAYS;
    }
    return VK_COMPARE_OP_LESS_OR_EQUAL;
}

}  // namespace

std::vector<PushConstantMember> merge_push_constants(
    const std::vector<const ShaderReflection*>& stages) {
    std::vector<PushConstantMember> merged;
    for (const ShaderReflection* r : stages) {
        for (const auto& m : r->push_constants) {
            auto it = std::find_if(merged.begin(), merged.end(),
                                   [&](const PushConstantMember& x) { return x.offset == m.offset; });
            if (it == merged.end()) {
                merged.push_back(m);
            } else if (it->name != m.name || it->size != m.size) {
                throw Error("Push constant member at offset " + std::to_string(m.offset) +
                            " differs between stages ('" + it->name + "' vs '" + m.name + "')");
            }
        }
    }
    std::sort(merged.begin(), merged.end(),
              [](const auto& a, const auto& b) { return a.offset < b.offset; });
    return merged;
}

VkPipeline build_graphics_pipeline(VkDevice device, VkPipelineCache cache, VkPipelineLayout layout,
                                   const GraphicsPipelineDesc& desc) {
    if (desc.vertex == nullptr || desc.fragment == nullptr)
        throw Error("A graphics pipeline needs a vertex and a fragment shader");
    require_compatible(*desc.vertex, ShaderStage::Vertex);
    require_compatible(*desc.fragment, ShaderStage::Fragment);

    VkShaderModule vs = make_module(device, *desc.vertex);
    VkShaderModule fs = VK_NULL_HANDLE;
    try {
        fs = make_module(device, *desc.fragment);
    } catch (...) {
        vkDestroyShaderModule(device, vs, nullptr);
        throw;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = desc.vertex->reflection.entry_point.c_str();
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = desc.fragment->reflection.entry_point.c_str();

    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo assembly{};
    assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    assembly.topology = to_vk(desc.topology);
    VkPipelineViewportStateCreateInfo viewport{};
    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = to_vk(desc.cull);
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo msaa{};
    msaa.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    msaa.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    if (desc.depth_format != VK_FORMAT_UNDEFINED && (desc.depth_test || desc.depth_write)) {
        // Writes only happen with the test enabled: a write-only pipeline always passes.
        depth.depthTestEnable = VK_TRUE;
        depth.depthWriteEnable = desc.depth_write ? VK_TRUE : VK_FALSE;
        depth.depthCompareOp = desc.depth_test ? to_vk(desc.depth_compare) : VK_COMPARE_OP_ALWAYS;
    }
    const VkPipelineColorBlendAttachmentState attachment = blend_state(desc.blend);
    VkPipelineColorBlendStateCreateInfo blend{};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = 1;
    blend.pAttachments = &attachment;
    const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;

    VkPipelineRenderingCreateInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &desc.color_format;
    rendering.depthAttachmentFormat = desc.depth_format;

    VkGraphicsPipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.pNext = &rendering;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertex_input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &msaa;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = layout;

    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult result = vkCreateGraphicsPipelines(device, cache, 1, &info, nullptr, &pipeline);
    vkDestroyShaderModule(device, vs, nullptr);
    vkDestroyShaderModule(device, fs, nullptr);
    check(result, "vkCreateGraphicsPipelines");
    return pipeline;
}

VkPipeline build_compute_pipeline(VkDevice device, VkPipelineCache cache, VkPipelineLayout layout,
                                  const ShaderModule& module) {
    require_compatible(module, ShaderStage::Compute);
    VkShaderModule cs = make_module(device, module);
    VkComputePipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = cs;
    info.stage.pName = module.reflection.entry_point.c_str();
    info.layout = layout;
    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult result = vkCreateComputePipelines(device, cache, 1, &info, nullptr, &pipeline);
    vkDestroyShaderModule(device, cs, nullptr);
    check(result, "vkCreateComputePipelines");
    return pipeline;
}

}  // namespace pvk
