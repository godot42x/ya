#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

#include "Core/Log.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/RenderDefines.h"
#include "RHI/Backend/Vulkan/VulkanDescriptorSet.h"
#include "RHI/Backend/Vulkan/VulkanPipeline.h"
#include "RHI/Backend/Vulkan/VulkanRender.h"
#include "RHI/Backend/Vulkan/VulkanUtils.h"
#include "RHI/ShaderLayoutReconciliation.h"

// Reflection hands SPIR-V words back; a backend that maps a SPIR-V base type to a vertex format
// reads them through spirv-cross itself instead of the RHI header carrying the dependency.
#include <spirv_cross/spirv_cross.hpp>



namespace ya
{
namespace
{

template <typename T, typename Compare>
bool isSameVector(const std::vector<T>& lhs, const std::vector<T>& rhs, Compare&& compare)
{
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (size_t i = 0; i < lhs.size(); ++i) {
        if (!compare(lhs[i], rhs[i])) {
            return false;
        }
    }
    return true;
}

bool isSame(const VertexBufferDescription& lhs, const VertexBufferDescription& rhs)
{
    return lhs.slot == rhs.slot && lhs.pitch == rhs.pitch;
}

bool isSame(const VertexAttribute& lhs, const VertexAttribute& rhs)
{
    return lhs.bufferSlot == rhs.bufferSlot && lhs.location == rhs.location && lhs.format == rhs.format && lhs.offset == rhs.offset;
}

bool isSame(const ShaderReflectionConfig& lhs, const ShaderReflectionConfig& rhs)
{
    return lhs.vertexInput == rhs.vertexInput && lhs.descriptorLayouts == rhs.descriptorLayouts && lhs.pushConstants == rhs.pushConstants;
}

bool isSame(const ShaderDesc::StageFile& lhs, const ShaderDesc::StageFile& rhs)
{
    return lhs.stage == rhs.stage && lhs.file == rhs.file;
}

bool isSame(const ShaderDesc& lhs, const ShaderDesc& rhs)
{
    return lhs.sourceMode == rhs.sourceMode && lhs.shaderName == rhs.shaderName && isSameVector(lhs.stageFiles, rhs.stageFiles, [](const auto& a, const auto& b)
                                                                                                { return isSame(a, b); }) &&
           isSame(lhs.reflection, rhs.reflection) && isSameVector(lhs.vertexBufferDescs, rhs.vertexBufferDescs, [](const auto& a, const auto& b)
                                                                  { return isSame(a, b); }) &&
           isSameVector(lhs.vertexAttributes, rhs.vertexAttributes, [](const auto& a, const auto& b)
                        { return isSame(a, b); }) &&
           lhs.defines == rhs.defines;
}

/// Why this pipeline's layouts cannot serve what its shaders read, or nullopt.
///
/// The layouts are declared in C++; the bindings a shader reads come from SPIR-V. Nothing
/// else makes the two agree, and a disagreement does not fail -- it binds a descriptor the
/// shader never reads, or reads one that was never bound, and renders wrong.
[[nodiscard]] std::optional<std::string> reconcileAgainstReflection(IPipelineLayout*                    layout,
                                                                   const std::vector<ShaderReflection::ShaderResources>& stages)
{
    auto* vulkanLayout = layout != nullptr ? layout->as<VulkanPipelineLayout>() : nullptr;
    if (vulkanLayout == nullptr)
    {
        return std::nullopt; // no declared layout: creation refuses earlier for that reason
    }
    std::vector<DescriptorSetLayoutDesc> declarations;
    declarations.reserve(vulkanLayout->getDescriptorSetLayouts().size());
    for (const auto& setLayout : vulkanLayout->getDescriptorSetLayouts())
    {
        declarations.push_back(setLayout != nullptr ? setLayout->getLayoutInfo() : DescriptorSetLayoutDesc{});
    }
    return rhi::reconcileDescriptorLayouts(declarations, stages);
}

std::optional<EVertexAttributeFormat::T> reflectVertexAttributeFormat(const ShaderReflection::StageIOData& input)
{
    if (input.type == ShaderReflection::DataType::Mat3 || input.type == ShaderReflection::DataType::Mat4) {
        return std::nullopt;
    }

    switch (static_cast<spirv_cross::SPIRType::BaseType>(input.basetype)) {
    case spirv_cross::SPIRType::UInt:
        switch (input.vecsize) {
        case 1: return EVertexAttributeFormat::Uint32;
        case 2: return EVertexAttributeFormat::Uint32x2;
        case 3: return EVertexAttributeFormat::Uint32x3;
        case 4: return EVertexAttributeFormat::Uint32x4;
        default: return std::nullopt;
        }
    case spirv_cross::SPIRType::Int:
        switch (input.vecsize) {
        case 1: return EVertexAttributeFormat::Int32;
        case 2: return EVertexAttributeFormat::Int32x2;
        case 3: return EVertexAttributeFormat::Int32x3;
        case 4: return EVertexAttributeFormat::Int32x4;
        default: return std::nullopt;
        }
    case spirv_cross::SPIRType::Float:
        switch (input.bitwidth) {
        case 16:
            switch (input.vecsize) {
            case 1: return EVertexAttributeFormat::Float16;
            case 2: return EVertexAttributeFormat::Float16x2;
            case 3: return EVertexAttributeFormat::Float16x3;
            case 4: return EVertexAttributeFormat::Float16x4;
            default: return std::nullopt;
            }
        case 32:
            switch (input.vecsize) {
            case 1: return EVertexAttributeFormat::Float32;
            case 2: return EVertexAttributeFormat::Float32x2;
            case 3: return EVertexAttributeFormat::Float32x3;
            case 4: return EVertexAttributeFormat::Float32x4;
            default: return std::nullopt;
            }
        default:
            return std::nullopt;
        }
    default:
        return std::nullopt;
    }
}

bool isSame(const RasterizationState& lhs, const RasterizationState& rhs)
{
    return lhs.bDepthClampEnable == rhs.bDepthClampEnable && lhs.bRasterizerDiscardEnable == rhs.bRasterizerDiscardEnable && lhs.polygonMode == rhs.polygonMode && lhs.cullMode == rhs.cullMode && lhs.frontFace == rhs.frontFace && lhs.bDepthBiasEnable == rhs.bDepthBiasEnable && lhs.depthBiasConstantFactor == rhs.depthBiasConstantFactor && lhs.depthBiasClamp == rhs.depthBiasClamp && lhs.depthBiasSlopeFactor == rhs.depthBiasSlopeFactor && lhs.lineWidth == rhs.lineWidth;
}

bool isSame(const ColorBlendAttachmentState& lhs, const ColorBlendAttachmentState& rhs)
{
    return lhs.index == rhs.index && lhs.bBlendEnable == rhs.bBlendEnable && lhs.srcColorBlendFactor == rhs.srcColorBlendFactor && lhs.dstColorBlendFactor == rhs.dstColorBlendFactor && lhs.colorBlendOp == rhs.colorBlendOp && lhs.srcAlphaBlendFactor == rhs.srcAlphaBlendFactor && lhs.dstAlphaBlendFactor == rhs.dstAlphaBlendFactor && lhs.alphaBlendOp == rhs.alphaBlendOp && lhs.colorWriteMask == rhs.colorWriteMask;
}

bool isSame(const ColorBlendState& lhs, const ColorBlendState& rhs)
{
    return lhs.bLogicOpEnable == rhs.bLogicOpEnable && lhs.logicOp == rhs.logicOp && isSameVector(lhs.attachments, rhs.attachments, [](const auto& a, const auto& b)
                                                                                                  { return isSame(a, b); }) &&
           std::equal(std::begin(lhs.blendConstants), std::end(lhs.blendConstants), std::begin(rhs.blendConstants), std::end(rhs.blendConstants));
}

bool isSame(const StencilOpState& lhs, const StencilOpState& rhs)
{
    return lhs.failOp == rhs.failOp && lhs.passOp == rhs.passOp && lhs.depthFailOp == rhs.depthFailOp && lhs.compareOp == rhs.compareOp && lhs.compareMask == rhs.compareMask && lhs.writeMask == rhs.writeMask && lhs.reference == rhs.reference;
}

bool isSame(const DepthStencilState& lhs, const DepthStencilState& rhs)
{
    return lhs.bDepthTestEnable == rhs.bDepthTestEnable && lhs.bDepthWriteEnable == rhs.bDepthWriteEnable && lhs.depthCompareOp == rhs.depthCompareOp && lhs.bDepthBoundsTestEnable == rhs.bDepthBoundsTestEnable && lhs.bStencilTestEnable == rhs.bStencilTestEnable && lhs.minDepthBounds == rhs.minDepthBounds && lhs.maxDepthBounds == rhs.maxDepthBounds && isSame(lhs.front, rhs.front) && isSame(lhs.back, rhs.back);
}

bool isSame(const MultisampleState& lhs, const MultisampleState& rhs)
{
    return lhs.sampleCount == rhs.sampleCount && lhs.bSampleShadingEnable == rhs.bSampleShadingEnable && lhs.minSampleShading == rhs.minSampleShading && lhs.bAlphaToCoverageEnable == rhs.bAlphaToCoverageEnable && lhs.bAlphaToOneEnable == rhs.bAlphaToOneEnable;
}

bool isSame(const Viewport& lhs, const Viewport& rhs)
{
    return lhs.x == rhs.x && lhs.y == rhs.y && lhs.width == rhs.width && lhs.height == rhs.height && lhs.minDepth == rhs.minDepth && lhs.maxDepth == rhs.maxDepth;
}

bool isSame(const Scissor& lhs, const Scissor& rhs)
{
    return lhs.offsetX == rhs.offsetX && lhs.offsetY == rhs.offsetY && lhs.width == rhs.width && lhs.height == rhs.height;
}

bool isSame(const ViewportState& lhs, const ViewportState& rhs)
{
    return isSameVector(lhs.viewports, rhs.viewports, [](const auto& a, const auto& b)
                        { return isSame(a, b); }) &&
           isSameVector(lhs.scissors, rhs.scissors, [](const auto& a, const auto& b)
                        { return isSame(a, b); });
}

bool isSame(const PipelineRenderingInfo& lhs, const PipelineRenderingInfo& rhs)
{
    return lhs.label == rhs.label && lhs.viewMask == rhs.viewMask && lhs.colorAttachmentFormats == rhs.colorAttachmentFormats && lhs.depthAttachmentFormat == rhs.depthAttachmentFormat && lhs.stencilAttachmentFormat == rhs.stencilAttachmentFormat;
}

bool isSame(const GraphicsPipelineCreateInfo& lhs, const GraphicsPipelineCreateInfo& rhs)
{
    return lhs.subPassRef == rhs.subPassRef && lhs.renderPass == rhs.renderPass && isSame(lhs.pipelineRenderingInfo, rhs.pipelineRenderingInfo) && lhs.pipelineLayout == rhs.pipelineLayout && isSame(lhs.shaderDesc, rhs.shaderDesc) && lhs.dynamicFeatures == rhs.dynamicFeatures && lhs.primitiveType == rhs.primitiveType && isSame(lhs.rasterizationState, rhs.rasterizationState) && isSame(lhs.multisampleState, rhs.multisampleState) && isSame(lhs.depthStencilState, rhs.depthStencilState) && isSame(lhs.colorBlendState, rhs.colorBlendState) && isSame(lhs.viewportState, rhs.viewportState);
}

} // namespace

void VulkanPipelineLayout::create(const std::vector<PushConstantRange>             pushConstants,
                                  const std::vector<stdptr<IDescriptorSetLayout>>& layouts)
{
    // Keep what this layout was built from: the declaration side is what a pipeline
    // checks the shader's reflection against.
    _descriptorSetLayouts = layouts;

    std::vector<::VkPushConstantRange> vkPSs;
    for (const auto& pushConstant : pushConstants) {
        vkPSs.push_back(::VkPushConstantRange{
            .stageFlags = toVk(pushConstant.stageFlags),
            .offset     = pushConstant.offset,
            .size       = pushConstant.size,
        });
    }

    std::vector<VkDescriptorSetLayout> vkLayouts;
    for (const auto& layout : layouts) {
        vkLayouts.push_back(layout->getHandleAs<VkDescriptorSetLayout>());
    }



    VkPipelineLayoutCreateInfo layoutCI{
        .sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pNext                  = nullptr,
        .flags                  = 0,
        .setLayoutCount         = static_cast<uint32_t>(vkLayouts.size()),
        .pSetLayouts            = vkLayouts.data(),
        .pushConstantRangeCount = static_cast<uint32_t>(vkPSs.size()),
        .pPushConstantRanges    = vkPSs.data(),
    };

    VkResult result = vkCreatePipelineLayout(_render->getDevice(), &layoutCI, _render->getAllocator(), &_pipelineLayout);
    if (result != VK_SUCCESS) {
        YA_CORE_ERROR("Failed to create Vulkan pipeline layout: {}", result);
        return; // false
    }

    // The debug object name below is the layout's identity; the raw handle this
    // used to print identified nothing a reader could act on.
    _render->setDebugObjectName(VK_OBJECT_TYPE_PIPELINE_LAYOUT, _pipelineLayout, _label.c_str());
}

void VulkanPipelineLayout::cleanup()
{
    VK_DESTROY(PipelineLayout, _render->getDevice(), _pipelineLayout);
}


void VulkanPipeline::cleanup()
{
    VK_DESTROY(Pipeline, _render->getDevice(), _pipeline);
}

bool VulkanPipeline::recreate(const GraphicsPipelineCreateInfo& ci)
{
    YA_PROFILE_FUNCTION_LOG();
    // A layout that failed to create is null here, and the handle below is taken from it. Name
    // the pipeline that lost its layout instead of dereferencing the absence.
    if (ci.pipelineLayout == nullptr) {
        YA_CORE_ERROR("graphics pipeline '{}' has no pipeline layout; creation refused (the layout that failed "
                      "reports its own reason above)",
                      ci.pipelineRenderingInfo.label);
        return false;
    }
    _ci           = ci;
    _guiNodeLabel = buildGuiNodeLabel();
    // TODO: precreate post create to avoid reentrance?
    clearDirty();
    _pipelineLayout = ci.pipelineLayout->as<VulkanPipelineLayout>();
    try {
        if (!createPipelineInternal()) {
            YA_CORE_ERROR("Failed to create graphics pipeline for {}", _name.toString());
            return false;
        }
    }
    catch (const std::exception& e) {
        YA_CORE_ERROR("Failed to create pipeline: {}", e.what());
        return false;
    }
    if (_pipeline == VK_NULL_HANDLE) {
        YA_CORE_ERROR("Graphics pipeline handle is null after recreate: {}", _name.toString());
        return false;
    }
    _render->setDebugObjectName(VK_OBJECT_TYPE_PIPELINE, _pipeline, _name.toString().c_str());
    return true;
}

void VulkanPipeline::updateDesc(GraphicsPipelineCreateInfo ci)
{
    if (isSame(_ci, ci)) {
        return;
    }
    _ci           = std::move(ci);
    _guiNodeLabel = buildGuiNodeLabel();
    markDirty();
}

void VulkanPipeline::beginFrame()
{
    if (isDirty()) {
        auto pendingCI = _ci;
        clearDirty();
        if (!recreate(pendingCI)) {
            markDirty();
        }
        else {
            _forceShaderReload = false;
        }
    }
}

void VulkanPipeline::setSampleCount(ESampleCount::T sampleCount)
{
    if (_ci.multisampleState.sampleCount == sampleCount) {
        return;
    }
    _ci.multisampleState.sampleCount = sampleCount;
    markDirty();
}

void VulkanPipeline::setCullMode(ECullMode::T cullMode)
{
    if (_ci.rasterizationState.cullMode == cullMode) {
        return;
    }
    _ci.rasterizationState.cullMode = cullMode;
    markDirty();
}

void VulkanPipeline::setPolygonMode(EPolygonMode::T polygonMode)
{
    if (_ci.rasterizationState.polygonMode == polygonMode) {
        return;
    }
    _ci.rasterizationState.polygonMode = polygonMode;
    markDirty();
}

void VulkanPipeline::setDepthBiasEnable(bool enable)
{
    if (_ci.rasterizationState.bDepthBiasEnable == enable) {
        return;
    }
    _ci.rasterizationState.bDepthBiasEnable = enable;
    markDirty();
}

void VulkanPipeline::setDepthBias(float constantFactor, float clamp, float slopeFactor)
{
    _ci.rasterizationState.depthBiasConstantFactor = constantFactor;
    _ci.rasterizationState.depthBiasClamp          = clamp;
    _ci.rasterizationState.depthBiasSlopeFactor    = slopeFactor;
    markDirty();
}

void VulkanPipeline::setDepthCompareOp(ECompareOp::T op)
{
    if (_ci.depthStencilState.depthCompareOp == op) {
        return;
    }
    _ci.depthStencilState.depthCompareOp = op;
    markDirty();
}

std::string VulkanPipeline::buildGuiNodeLabel() const
{
    std::string visibleLabel = _ci.shaderDesc.shaderName;
    if (visibleLabel.empty()) {
        visibleLabel = _name.toString();
    }
    if (visibleLabel.empty()) {
        visibleLabel = _ci.pipelineRenderingInfo.label;
    }
    if (visibleLabel.empty()) {
        visibleLabel = "Pipeline";
    }

    std::string hiddenId = _ci.shaderDesc.cacheKey();
    if (!hiddenId.empty() && !_name.toString().empty()) {
        hiddenId += "|name:" + _name.toString();
    }
    else if (hiddenId.empty()) {
        hiddenId = _name.toString();
    }
    if (hiddenId.empty()) {
        hiddenId = _ci.pipelineRenderingInfo.label;
    }
    hiddenId += "|ptr:" + std::to_string(static_cast<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(this)));

    return visibleLabel + "##" + hiddenId;
}


bool VulkanPipeline::createPipelineInternal()
{

    Deleter deleter;

    // Process shader
    const auto shaderCacheKey = _ci.shaderDesc.cacheKey();
    YA_CORE_ASSERT(!shaderCacheKey.empty(), "Shader cache key is empty");
    _name = shaderCacheKey;
    YA_CORE_INFO("Creating pipeline for: {}", _name.toString());
    auto                                                shaderStorage = _render->getShaderStorage();
    std::shared_ptr<const ShaderStorage::stage2spirv_t> stage2Spirv;
    try {
        stage2Spirv = shaderStorage->getOrLoad(_ci.shaderDesc, _forceShaderReload);
    }
    catch (const std::exception& e) {
        YA_CORE_ERROR("Failed to load shader: {}", e.what());
        return _pipeline != VK_NULL_HANDLE;
    }
    if (!stage2Spirv) {
        YA_CORE_ERROR("Failed to load shader: {}", shaderCacheKey);
        return false;
    }

    // Create shader modules
    auto vertShaderModule = VulkanPipeline::createShaderModule(_render->getDevice(), stage2Spirv->at(EShaderStage::Vertex));
    auto fragShaderModule = VulkanPipeline::createShaderModule(_render->getDevice(), stage2Spirv->at(EShaderStage::Fragment));
    deleter.push("", vertShaderModule, [this](void* handle)
                 { vkDestroyShaderModule(_render->getDevice(), reinterpret_cast<VkShaderModule>(handle), _render->getAllocator()); });
    deleter.push("", fragShaderModule, [this](void* handle)
                 { vkDestroyShaderModule(_render->getDevice(), reinterpret_cast<VkShaderModule>(handle), _render->getAllocator()); });

    _render->setDebugObjectName(VK_OBJECT_TYPE_SHADER_MODULE, vertShaderModule, std::format("{}_vert", _name.toString()).c_str());
    _render->setDebugObjectName(VK_OBJECT_TYPE_SHADER_MODULE, fragShaderModule, std::format("{}_frag", _name.toString()).c_str());



    std::vector<VkPipelineShaderStageCreateInfo> shaderStages = {
        VkPipelineShaderStageCreateInfo{
            .sType               = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .pNext               = nullptr,
            .flags               = 0,
            .stage               = VK_SHADER_STAGE_VERTEX_BIT,
            .module              = vertShaderModule,
            .pName               = "main",
            .pSpecializationInfo = {},
        },
        VkPipelineShaderStageCreateInfo{
            .sType               = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .pNext               = nullptr,
            .flags               = 0,
            .stage               = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module              = fragShaderModule,
            .pName               = "main",
            .pSpecializationInfo = {},
        },
    };

    if (stage2Spirv->count(EShaderStage::Geometry)) {
        auto geomShaderModule = VulkanPipeline::createShaderModule(_render->getDevice(), stage2Spirv->at(EShaderStage::Geometry));
        deleter.push("", geomShaderModule, [this](void* handle)
                     { vkDestroyShaderModule(_render->getDevice(), reinterpret_cast<VkShaderModule>(handle), _render->getAllocator()); });
        _render->setDebugObjectName(VK_OBJECT_TYPE_SHADER_MODULE, geomShaderModule, std::format("{}_geom", _name.toString()).c_str());
        shaderStages.push_back(VkPipelineShaderStageCreateInfo{
            .sType               = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .pNext               = nullptr,
            .flags               = 0,
            .stage               = VK_SHADER_STAGE_GEOMETRY_BIT,
            .module              = geomShaderModule,
            .pName               = "main",
            .pSpecializationInfo = {},
        });
    }

    // Configure vertex input based on configuration

    std::vector<VkVertexInputAttributeDescription> vertexAttributeDescriptions;
    std::vector<VkVertexInputBindingDescription>   vertexBindingDescriptions;

    const auto& config              = _ci.shaderDesc;
    const bool  reflectVertexInput  = config.reflection.vertexInput;
    const bool  useShaderReflection = config.reflection.any();

    // A layout derived from reflection cannot express a binding's addressing mode:
    // SPIR-V knows a uniform block, never that the block is addressed with a dynamic
    // offset, so a derived layout declares it static and the offsets silently stop
    // arriving (RHI-INV-03). Callers pass their own layouts; a request to derive one
    // is reported and the caller's layouts are what the pipeline gets.
    if (config.reflection.hasPipelineLayout()) {
        YA_CORE_ERROR("graphics pipeline '{}': a reflection-derived pipeline layout cannot express dynamic "
                      "offsets; keeping the caller's layouts",
                      _name.toString());
    }

    auto appendManualVertexLayout = [&]()
    {
        if (!config.vertexBufferDescs.empty()) {
            vertexBindingDescriptions.clear();
            for (const auto& bufferDesc : config.vertexBufferDescs) {
                vertexBindingDescriptions.push_back({
                    .binding   = bufferDesc.slot,
                    .stride    = static_cast<uint32_t>(bufferDesc.pitch),
                    .inputRate = bufferDesc.inputRate == EVertexInputRate::Instance
                                     ? VK_VERTEX_INPUT_RATE_INSTANCE
                                     : VK_VERTEX_INPUT_RATE_VERTEX,
                });
            }
        }

        if (!config.vertexAttributes.empty()) {
            for (const auto& attr : config.vertexAttributes) {
                const auto vkAttr = VkVertexInputAttributeDescription{
                    .location = attr.location,
                    .binding  = attr.bufferSlot,
                    .format   = toVk(attr.format),
                    .offset   = static_cast<uint32_t>(attr.offset),
                };

                auto it = std::ranges::find_if(
                    vertexAttributeDescriptions,
                    [&](const auto& existing)
                    {
                        return existing.location == attr.location;
                    });
                if (it != vertexAttributeDescriptions.end()) {
                    *it = vkAttr;
                }
                else {
                    vertexAttributeDescriptions.push_back(vkAttr);
                }
            }
        }
    };

    // Reflection runs for every pipeline, not only when a config flag asks for it: the
    // layouts are declared in C++ while the bindings a shader reads come from SPIR-V, and
    // the check that makes the two agree is worthless if a flag can switch it off.
    auto                                           processor = shaderStorage->getProcessor();
    std::vector<ShaderReflection::ShaderResources> allStageResources;
    for (const auto& [stage, spirv] : *stage2Spirv) {
        allStageResources.push_back(processor->reflect(stage, spirv));
    }

    if (auto why = reconcileAgainstReflection(_ci.pipelineLayout, allStageResources)) {
        YA_CORE_ERROR("graphics pipeline '{}': layout disagrees with the shader -- {}", _name.toString(), *why);
        return false;
    }

    // Merging into layouts only happens for the reflection-driven paths: a module whose
    // sets are not contiguous from 0 (ShaderReflection::merge refuses those) still has to
    // build a pipeline from the layouts its pass declares.
    if (useShaderReflection) {
        auto merged = ShaderReflection::merge(allStageResources);

        if (reflectVertexInput) {
            uint32_t maxStride = 0;
            for (const auto& input : merged.vertexInputs) {
                const auto format = reflectVertexAttributeFormat(input);
                YA_CORE_ASSERT(format.has_value(),
                               "Unsupported reflected vertex input '{}': type={}, basetype={}, bitwidth={}, vecsize={}",
                               input.name,
                               ShaderReflection::toString(input.type),
                               input.basetype,
                               input.bitwidth,
                               input.vecsize);
                vertexAttributeDescriptions.push_back({
                    .location = input.location,
                    .binding  = 0,
                    .format   = toVk(*format),
                    .offset   = input.offset,
                });
                maxStride = std::max(maxStride, input.offset + input.size);
            }

            maxStride = (maxStride + 3u) & ~3u;
            if (!vertexAttributeDescriptions.empty()) {
                vertexBindingDescriptions.push_back({
                    .binding   = 0,
                    .stride    = maxStride,
                    .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
                });
            }
        }

    }

    // Both paths merge into the manual layout: the reflected attributes, when asked for,
    // are overwritten by the declared ones. Leaving this call inside the reflection branch
    // silently dropped every vertex input for pipelines that do not ask for reflection.
    appendManualVertexLayout();

    VkPipelineVertexInputStateCreateInfo vertexInputStateCI{
        .sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount   = static_cast<uint32_t>(vertexBindingDescriptions.size()),
        .pVertexBindingDescriptions      = vertexBindingDescriptions.data(),
        .vertexAttributeDescriptionCount = static_cast<uint32_t>(vertexAttributeDescriptions.size()),
        .pVertexAttributeDescriptions    = vertexAttributeDescriptions.data(),
    };

    // Configure input assembly
    VkPipelineInputAssemblyStateCreateInfo inputAssemblyStateCI{
        .sType                  = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .pNext                  = nullptr,
        .flags                  = 0,
        .topology               = toVk(_ci.primitiveType),
        .primitiveRestartEnable = VK_FALSE, // No primitive restart for now
    };


    std::vector<VkViewport> viewports;
    for (const auto& viewport : _ci.viewportState.viewports) {
        viewports.push_back({
            .x        = viewport.x,
            .y        = viewport.y,
            .width    = viewport.width,
            .height   = viewport.height,
            .minDepth = viewport.minDepth,
            .maxDepth = viewport.maxDepth,
        });
    }
    std::vector<VkRect2D> scissors;
    for (const auto& scissor : _ci.viewportState.scissors) {
        scissors.push_back({
            .offset = {scissor.offsetX, scissor.offsetY},
            .extent = {scissor.width, scissor.height},
        });
    }
    VkPipelineViewportStateCreateInfo viewportStateCI{
        .sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .pNext         = nullptr,
        .flags         = 0,
        .viewportCount = static_cast<uint32_t>(viewports.size()),
        .pViewports    = viewports.data(),
        .scissorCount  = static_cast<uint32_t>(scissors.size()),
        .pScissors     = scissors.data(),
    };

    VkPipelineRasterizationStateCreateInfo rasterizationStateCI{
        .sType                   = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .depthClampEnable        = _ci.rasterizationState.bDepthClampEnable,
        .rasterizerDiscardEnable = _ci.rasterizationState.bRasterizerDiscardEnable,
        .polygonMode             = toVk(_ci.rasterizationState.polygonMode),
        .cullMode                = toVk(_ci.rasterizationState.cullMode),
        .frontFace               = toVk(_ci.rasterizationState.frontFace),
        .depthBiasEnable         = _ci.rasterizationState.bDepthBiasEnable,
        .depthBiasConstantFactor = _ci.rasterizationState.depthBiasConstantFactor,
        .depthBiasClamp          = _ci.rasterizationState.depthBiasClamp,
        .lineWidth               = _ci.rasterizationState.lineWidth,
    };

    VkPipelineMultisampleStateCreateInfo multiSamplingStateCI{
        .sType                 = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples  = toVk(_ci.multisampleState.sampleCount),
        .sampleShadingEnable   = _ci.multisampleState.bSampleShadingEnable,
        .minSampleShading      = _ci.multisampleState.minSampleShading,
        .alphaToCoverageEnable = _ci.multisampleState.bAlphaToCoverageEnable,
        .alphaToOneEnable      = _ci.multisampleState.bAlphaToOneEnable,
    };
    VkPipelineDepthStencilStateCreateInfo depthStencilStateCI{
        .sType                 = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable       = _ci.depthStencilState.bDepthTestEnable,
        .depthWriteEnable      = _ci.depthStencilState.bDepthWriteEnable,
        .depthCompareOp        = toVk(_ci.depthStencilState.depthCompareOp),
        .depthBoundsTestEnable = _ci.depthStencilState.bDepthBoundsTestEnable,
        .stencilTestEnable     = _ci.depthStencilState.bStencilTestEnable,
        .front                 = EStencilOp::toVkStencilOpState(_ci.depthStencilState.front),
        .back                  = EStencilOp::toVkStencilOpState(_ci.depthStencilState.back),
        .minDepthBounds        = _ci.depthStencilState.minDepthBounds,
        .maxDepthBounds        = _ci.depthStencilState.maxDepthBounds,

    };

    std::vector<VkPipelineColorBlendAttachmentState> colorBlendAttachments;
    for (const auto& attachment : _ci.colorBlendState.attachments) {
        VkPipelineColorBlendAttachmentState colorBlendAttachment{
            .blendEnable         = attachment.bBlendEnable ? VK_TRUE : VK_FALSE,
            .srcColorBlendFactor = toVk(attachment.srcColorBlendFactor),
            .dstColorBlendFactor = toVk(attachment.dstColorBlendFactor),
            .colorBlendOp        = toVk(attachment.colorBlendOp),
            .srcAlphaBlendFactor = toVk(attachment.srcAlphaBlendFactor),
            .dstAlphaBlendFactor = toVk(attachment.dstAlphaBlendFactor),
            .alphaBlendOp        = toVk(attachment.alphaBlendOp),
            .colorWriteMask      = toVk(attachment.colorWriteMask),
        };
        colorBlendAttachments.push_back(colorBlendAttachment);
    }

    VkPipelineColorBlendStateCreateInfo colorBlendingStateCI{
        .sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .pNext           = nullptr,
        .flags           = 0,
        .logicOpEnable   = _ci.colorBlendState.bLogicOpEnable ? VK_TRUE : VK_FALSE,
        .logicOp         = toVk(_ci.colorBlendState.logicOp),
        .attachmentCount = static_cast<uint32_t>(colorBlendAttachments.size()),
        .pAttachments    = colorBlendAttachments.data(),
        .blendConstants  = {
            _ci.colorBlendState.blendConstants[0],
            _ci.colorBlendState.blendConstants[1],
            _ci.colorBlendState.blendConstants[2],
            _ci.colorBlendState.blendConstants[3],
        },
    };

    std::vector<VkDynamicState> dynamicStates = {};
    std::ranges::transform(
        _ci.dynamicFeatures,
        std::back_inserter(dynamicStates),
        [this](EPipelineDynamicFeature::T feature)
        {
            switch (feature) {
            case EPipelineDynamicFeature::DepthTest:
                return VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE;
            case EPipelineDynamicFeature::BlendConstants:
                return VK_DYNAMIC_STATE_BLEND_CONSTANTS;
            case EPipelineDynamicFeature::Viewport:
                return VK_DYNAMIC_STATE_VIEWPORT;
            case EPipelineDynamicFeature::Scissor:
                return VK_DYNAMIC_STATE_SCISSOR;
            case EPipelineDynamicFeature::CullMode:
                // Requires Vulkan 1.3 core or the enabled
                // VK_EXT_extended_dynamic_state extension; otherwise the
                // static rasterizationState.cullMode stays authoritative.
                return _render->bSupportsExtendedDynamicState ? VK_DYNAMIC_STATE_CULL_MODE : VK_DYNAMIC_STATE_MAX_ENUM;
            case EPipelineDynamicFeature::PolygonMode:
                return VK_DYNAMIC_STATE_POLYGON_MODE_EXT;
            case EPipelineDynamicFeature::DepthBias:
                return VK_DYNAMIC_STATE_DEPTH_BIAS;
            default:
                return VK_DYNAMIC_STATE_MAX_ENUM; // Invalid, will be filtered out
            }
        });
    std::erase(dynamicStates, VK_DYNAMIC_STATE_MAX_ENUM);

    VkPipelineDynamicStateCreateInfo dynamicStateCI{
        .sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .pNext             = nullptr,
        .flags             = 0,
        .dynamicStateCount = static_cast<uint32_t>(dynamicStates.size()),
        .pDynamicStates    = dynamicStates.data(),
    };


    // Create pipeline
    VkGraphicsPipelineCreateInfo gplCI{
        .sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext               = nullptr,
        .flags               = 0,
        .stageCount          = static_cast<uint32_t>(shaderStages.size()),
        .pStages             = shaderStages.data(),
        .pVertexInputState   = &vertexInputStateCI,
        .pInputAssemblyState = &inputAssemblyStateCI,
        .pViewportState      = &viewportStateCI,
        .pRasterizationState = &rasterizationStateCI,
        .pMultisampleState   = &multiSamplingStateCI,
        .pDepthStencilState  = &depthStencilStateCI,
        .pColorBlendState    = &colorBlendingStateCI,
        .pDynamicState       = &dynamicStateCI,
        .layout              = _pipelineLayout->getVkHandle(),
        .renderPass          = VK_NULL_HANDLE,
        .subpass             = 0,
        .basePipelineHandle  = VK_NULL_HANDLE,
    };

    if (_ci.renderPass != nullptr) {
        // 传统流程需设置 renderPass 和 subpass，动态渲染模式下这两个参数设为 VK_NULL_HANDLE 与 0
        gplCI.renderPass = _ci.renderPass->getHandleAs<VkRenderPass>();
        gplCI.subpass    = _ci.subPassRef;
    }
    else {
        // WHY DELETER? RAII will destruct outside this case, extend this life cycle until created pipeline done
        auto colorAttachmentRef = deleter.push(
            "",
            new std::vector<VkFormat>(),
            [](void* handle)
            { if (handle) { delete static_cast<std::vector<VkFormat>*>(handle); } });
        // YA_CORE_ASSERT(_ci.pipelineRenderingInfo.colorAttachmentFormats.size() > 0, "Not a valid dyn rendering pipeline creation info");
        std::ranges::transform(
            _ci.pipelineRenderingInfo.colorAttachmentFormats,
            std::back_inserter(*colorAttachmentRef),
            [](EFormat::T format)
            {
                return toVk(format);
            });

        // auto plRI = makeShared<VkPipelineRenderingCreateInfo>(VkPipelineRenderingCreateInfo{
        auto plRI = new VkPipelineRenderingCreateInfo(VkPipelineRenderingCreateInfo{
            .sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
            .pNext                   = nullptr,
            .viewMask                = 0,
            .colorAttachmentCount    = static_cast<uint32_t>(_ci.pipelineRenderingInfo.colorAttachmentFormats.size()),
            .pColorAttachmentFormats = colorAttachmentRef->data(),
            .depthAttachmentFormat   = toVk(_ci.pipelineRenderingInfo.depthAttachmentFormat),
            .stencilAttachmentFormat = toVk(_ci.pipelineRenderingInfo.stencilAttachmentFormat),
        });
        // auto ref  = deleter.add(plRI, nullptr);
        auto ref = deleter.push(
            "",
            plRI,
            [](void* handle)
            { delete static_cast<VkPipelineRenderingCreateInfo*>(handle); });

        // 关键：将动态渲染配置挂到 gplCI 的 pNext 上
        gplCI.pNext = ref;
        // gplCI.
    }


    VkPipeline newPipeline = VK_NULL_HANDLE;

    VkResult result = vkCreateGraphicsPipelines(_render->getDevice(),
                                                _render->getPipelineCache(),
                                                1,
                                                &gplCI,
                                                _render->getAllocator(),
                                                &newPipeline);
    if (result != VK_SUCCESS || newPipeline == VK_NULL_HANDLE) {
        YA_CORE_ERROR("Failed to create graphics pipeline '{}' (vk result: {})",
                      shaderCacheKey,
                      static_cast<int32_t>(result));
        return false;
    }

    VK_DESTROY(Pipeline, _render->getDevice(), _pipeline);
    _pipeline = newPipeline;

    YA_CORE_TRACE("Vulkan graphics pipeline created successfully: {}  <= {}", (uintptr_t)_pipeline, shaderCacheKey);

    _render->setDebugObjectName(VK_OBJECT_TYPE_PIPELINE, getVkHandle(), std::format("Pipeline_{}", _name.toString()).c_str());
    return true;
}



VkShaderModule VulkanPipeline::createShaderModule(VkDevice device, const std::vector<uint32_t>& spv_binary)
{
    VkShaderModuleCreateInfo createInfo{
        .sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .pNext    = nullptr,
        .flags    = 0,
        .codeSize = spv_binary.size() * sizeof(uint32_t),
        .pCode    = spv_binary.data(),
    };

    VkShaderModule shaderModule = nullptr;
    VK_CALL(vkCreateShaderModule(device, &createInfo, nullptr, &shaderModule));
    return shaderModule;
}

void VulkanPipeline::queryPhysicalDeviceLimits()
{
    ::VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(_render->getPhysicalDevice(), &properties);
}

// ========== VulkanMeshPipeline ==========

void VulkanMeshPipeline::cleanup()
{
    VK_DESTROY(Pipeline, _render->getDevice(), _pipeline);
}

bool VulkanMeshPipeline::recreate(const MeshPipelineCreateInfo& ci)
{
    _ci = ci;
    _name = ci.shaderDesc.cacheKey();
    if (!_render || !_render->supportsMeshShader()) {
        YA_CORE_WARN("Mesh pipeline '{}' is unsupported by current render backend", _name);
        return false;
    }

    YA_CORE_WARN("VulkanMeshPipeline API is available, but pipeline creation is not implemented yet: {}", _name);
    return false;
}

// ========== VulkanComputePipeline ==========

void VulkanComputePipeline::cleanup()
{
    VK_DESTROY(Pipeline, _render->getDevice(), _pipeline);
}

bool VulkanComputePipeline::recreate(const ComputePipelineCreateInfo& ci)
{
    // Same refusal as the graphics path: a compute layout that never came back cannot be
    // dereferenced into a VkPipelineLayout.
    if (ci.pipelineLayout == nullptr) {
        YA_CORE_ERROR("compute pipeline '{}' has no pipeline layout; creation refused (the layout that failed "
                      "reports its own reason above)",
                      ci.shaderDesc.cacheKey());
        return false;
    }
    _ci             = ci;
    _pipelineLayout = ci.pipelineLayout->as<VulkanPipelineLayout>();
    try {
        if (!createPipelineInternal()) {
            YA_CORE_ERROR("Failed to create compute pipeline for {}", _name);
            return false;
        }
    }
    catch (const std::exception& e) {
        YA_CORE_ERROR("Failed to create compute pipeline: {}", e.what());
        return false;
    }
    if (_pipeline == VK_NULL_HANDLE) {
        YA_CORE_ERROR("Compute pipeline handle is null after recreate: {}", _name);
        return false;
    }
    _render->setDebugObjectName(VK_OBJECT_TYPE_PIPELINE, _pipeline, _name.c_str());
    return true;
}

bool VulkanComputePipeline::createPipelineInternal()
{
    Deleter deleter;

    const auto shaderCacheKey = _ci.shaderDesc.cacheKey();
    YA_CORE_ASSERT(!shaderCacheKey.empty(), "Shader cache key is empty");
    _name = shaderCacheKey;
    YA_CORE_INFO("Creating compute pipeline for: {}", _name);

    auto                                                shaderStorage = _render->getShaderStorage();
    std::shared_ptr<const ShaderStorage::stage2spirv_t> stage2Spirv;
    try {
        stage2Spirv = shaderStorage->getOrLoad(_ci.shaderDesc);
    }
    catch (const std::exception& e) {
        YA_CORE_ERROR("Failed to load compute shader: {}", e.what());
        return _pipeline != VK_NULL_HANDLE;
    }
    if (!stage2Spirv) {
        YA_CORE_ERROR("Failed to load compute shader: {}", shaderCacheKey);
        return false;
    }

    auto computeShaderModule = VulkanPipeline::createShaderModule(_render->getDevice(), stage2Spirv->at(EShaderStage::Compute));
    deleter.push("", computeShaderModule, [this](void* handle)
                 { vkDestroyShaderModule(_render->getDevice(), reinterpret_cast<VkShaderModule>(handle), _render->getAllocator()); });
    _render->setDebugObjectName(VK_OBJECT_TYPE_SHADER_MODULE, computeShaderModule, std::format("{}_comp", _name).c_str());

    VkPipelineShaderStageCreateInfo shaderStage{
        .sType               = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
        .pNext               = nullptr,
        .flags               = 0,
        .stage               = VK_SHADER_STAGE_COMPUTE_BIT,
        .module              = computeShaderModule,
        .pName               = "main",
        .pSpecializationInfo = nullptr,
    };

    // Same refusal as the graphics path: a derived layout declares every binding
    // static, which silently drops the dynamic offsets the caller binds (RHI-INV-03).
    if (_ci.shaderDesc.reflection.hasPipelineLayout()) {
        YA_CORE_ERROR("compute pipeline '{}': a reflection-derived pipeline layout cannot express dynamic "
                      "offsets; keeping the caller's layouts",
                      _name);
    }

    // Reflection always runs and the declared layout is checked against it: a compute shader
    // that reads a binding the layout never declares reads nothing, and nothing about that
    // failure is loud without this check.
    {
        auto                                           processor = shaderStorage->getProcessor();
        std::vector<ShaderReflection::ShaderResources> allStageResources;
        for (const auto& [stage, spirv] : *stage2Spirv) {
            allStageResources.push_back(processor->reflect(stage, spirv));
        }
        if (auto why = reconcileAgainstReflection(_ci.pipelineLayout, allStageResources)) {
            YA_CORE_ERROR("compute pipeline '{}': layout disagrees with the shader -- {}", _name, *why);
            return false;
        }
    }

    VkComputePipelineCreateInfo computeCI{
        .sType              = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .pNext              = nullptr,
        .flags              = 0,
        .stage              = shaderStage,
        .layout             = _pipelineLayout->getVkHandle(),
        .basePipelineHandle = VK_NULL_HANDLE,
        .basePipelineIndex  = -1,
    };

    VkPipeline newPipeline = VK_NULL_HANDLE;
    VkResult   result      = vkCreateComputePipelines(_render->getDevice(),
                                                      _render->getPipelineCache(),
                                                      1,
                                                      &computeCI,
                                                      _render->getAllocator(),
                                                      &newPipeline);
    if (result != VK_SUCCESS || newPipeline == VK_NULL_HANDLE) {
        YA_CORE_ERROR("Failed to create compute pipeline '{}' (vk result: {})",
                      shaderCacheKey,
                      static_cast<int32_t>(result));
        return false;
    }

    VK_DESTROY(Pipeline, _render->getDevice(), _pipeline);
    _pipeline = newPipeline;

    YA_CORE_TRACE("Vulkan compute pipeline created: {} <= {}", (uintptr_t)_pipeline, shaderCacheKey);
    _render->setDebugObjectName(VK_OBJECT_TYPE_PIPELINE, getVkHandle(), std::format("Pipeline_{}", _name).c_str());
    return true;
}

} // namespace ya
