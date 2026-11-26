#include "Render3D/WorldProbe/WorldProbePass.h"

#include "Render3D/WorldProbe/WorldProbeRecorder.h"

#include "Core/Log.h"
#include "Core/Math/Geometry.h"
#include "Graph/RenderGraphImportUtils.h"
#include "RHI/Backend/TextureLibrary.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Render.h"

#include <algorithm>
#include <format>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace ya
{

namespace
{

/// Mirror of WorldProbePushConstants in WorldProbeCommon.slang. Push constants
/// are a std140/std430 identical layout for these field types, so the C++ struct
/// can be handed to the shader as is.
struct WorldProbePushConstantsCPU
{
    glm::mat4  invViewProjection;
    glm::vec4  originVoxelSize; // xyz = grid origin, w = voxel size
    glm::uvec4 params;          // x = tableMask, y = reverseY, z = frameIndex, w = width | height << 16
    glm::ivec4 cellBounds;      // minCellX, maxCellX, minCellZ, maxCellZ
};
static_assert(sizeof(WorldProbePushConstantsCPU) <= kPushConstantCapacity,
              "world probe push constants must fit the guaranteed 128-byte budget");

struct WorldProbeClearPushConstantsCPU
{
    uint32_t slotCount = 0;
    uint32_t _pad0     = 0;
    uint32_t _pad1     = 0;
    uint32_t _pad2     = 0;
};

constexpr uint32_t kProbeWorkgroupSize        = 8; // numthreads(8, 8, 1)
constexpr uint32_t kProbeClearWorkgroupSize   = 64;
constexpr uint32_t kProbeDescriptorSetCount   = 2;
constexpr uint32_t kProbeStatCount            = static_cast<uint32_t>(EWorldProbeStat::Count);

enum EProbeBinding : uint32_t
{
    ProbeBindingDepth    = 0,
    ProbeBindingLitColor = 1,
    ProbeBindingTable    = 2,
    ProbeBindingTouched  = 3,
    ProbeBindingCounter  = 4,
    ProbeBindingStats    = 5,
};

uint32_t probeStatIndex(EWorldProbeStat stat)
{
    return static_cast<uint32_t>(stat);
}

float meanFromFixed(int32_t sum, uint32_t count, float scale)
{
    if (count == 0) {
        return 0.0f;
    }
    return static_cast<float>(static_cast<double>(sum) / static_cast<double>(count) / static_cast<double>(scale));
}

} // namespace

// ===========================================================================
// Lifecycle
// ===========================================================================

void WorldProbePass::init(IRender* render)
{
    _render = render;
    if (!_render) {
        return;
    }

    // Nothing but the recorder hook is created here: the layouts, the shaders and
    // the device buffers are all built by the first armed capture, so a build with
    // the probe switched off (the default) compiles no probe shader and allocates
    // no probe memory.
    WorldProbeRecorder::get().setDrainSink([this]()
                                           { collectCompletedCapture(); });
}

void WorldProbePass::ensurePipelines()
{
    if (!_render || _probeDSL) {
        return;
    }

    _probeDSL = IDescriptorSetLayout::create(_render, DescriptorSetLayoutDesc{
                                                 .label = "WorldProbe_DSL",
                                                 .set   = 0,
                                                 .bindings = {
                                                     {.binding         = ProbeBindingDepth,
                                                      .descriptorType  = EPipelineDescriptorType::CombinedImageSampler,
                                                      .descriptorCount = 1,
                                                      .stageFlags      = EShaderStage::Compute},
                                                     {.binding         = ProbeBindingLitColor,
                                                      .descriptorType  = EPipelineDescriptorType::CombinedImageSampler,
                                                      .descriptorCount = 1,
                                                      .stageFlags      = EShaderStage::Compute},
                                                     {.binding         = ProbeBindingTable,
                                                      .descriptorType  = EPipelineDescriptorType::StorageBuffer,
                                                      .descriptorCount = 1,
                                                      .stageFlags      = EShaderStage::Compute},
                                                     {.binding         = ProbeBindingTouched,
                                                      .descriptorType  = EPipelineDescriptorType::StorageBuffer,
                                                      .descriptorCount = 1,
                                                      .stageFlags      = EShaderStage::Compute},
                                                     {.binding         = ProbeBindingCounter,
                                                      .descriptorType  = EPipelineDescriptorType::StorageBuffer,
                                                      .descriptorCount = 1,
                                                      .stageFlags      = EShaderStage::Compute},
                                                     {.binding         = ProbeBindingStats,
                                                      .descriptorType  = EPipelineDescriptorType::StorageBuffer,
                                                      .descriptorCount = 1,
                                                      .stageFlags      = EShaderStage::Compute},
                                                 },
                                             });

    _probeLayout = IPipelineLayout::create(
        _render, "WorldProbe_PPL",
        {PushConstantRange{.offset = 0, .size = sizeof(WorldProbePushConstantsCPU), .stageFlags = EShaderStage::Compute}},
        {_probeDSL});
    _clearLayout = IPipelineLayout::create(
        _render, "WorldProbeClear_PPL",
        {PushConstantRange{.offset = 0, .size = sizeof(WorldProbeClearPushConstantsCPU), .stageFlags = EShaderStage::Compute}},
        {_probeDSL});

    _probePipeline = IComputePipeline::create(_render);
    YA_CORE_ASSERT(_probePipeline && _probePipeline->recreate(ComputePipelineCreateInfo{
                                        .pipelineLayout = _probeLayout.get(),
                                        .shaderDesc     = ShaderDesc{.shaderName = "WorldProbe/WorldProbe.comp.slang"},
                                    }),
                   "Failed to create the world probe pipeline");

    _clearPipeline = IComputePipeline::create(_render);
    YA_CORE_ASSERT(_clearPipeline && _clearPipeline->recreate(ComputePipelineCreateInfo{
                                        .pipelineLayout = _clearLayout.get(),
                                        .shaderDesc     = ShaderDesc{.shaderName = "WorldProbe/WorldProbeClear.comp.slang"},
                                    }),
                   "Failed to create the world probe clear pipeline");
}

void WorldProbePass::destroy()
{
    WorldProbeRecorder::get().clearDrainSink();
    releaseResources();
    _probePipeline.reset();
    _clearPipeline.reset();
    _clearLayout.reset();
    _probeLayout.reset();
    _probeDSL.reset();
    _render = nullptr;
}

void WorldProbePass::releaseResources()
{
    for (auto& set : _clearSets) {
        set = DescriptorSetHandle{};
    }
    for (auto& set : _probeSets) {
        set = DescriptorSetHandle{};
    }
    _descriptorPool.reset();
    _tableBuffer.reset();
    _touchedBuffer.reset();
    _counterBuffer.reset();
    _statsBuffer.reset();
    _slotCount     = 0;
    _tableSettings = {};
    _bPendingCapture = false;
}

void WorldProbePass::ensureResources()
{
    if (!_render) {
        return;
    }
    ensurePipelines();
    const WorldProbeSettings settings = WorldProbeRecorder::get().settings();
    if (_tableBuffer && _slotCount > 0 && _tableSettings.voxelSizeMm == settings.voxelSizeMm &&
        _tableSettings.extentX == settings.extentX && _tableSettings.extentZ == settings.extentZ &&
        _tableSettings.originX == settings.originX && _tableSettings.originZ == settings.originZ) {
        return;
    }

    releaseResources();

    _tableSettings        = settings;
    _slotCount            = settings.tableSlotCount();
    const uint64_t tableBytes   = static_cast<uint64_t>(_slotCount) * sizeof(WorldProbeSlot);
    const uint64_t touchedBytes = static_cast<uint64_t>(_slotCount) * sizeof(uint32_t);
    if (tableBytes > std::numeric_limits<uint32_t>::max() ||
        touchedBytes > std::numeric_limits<uint32_t>::max()) {
        YA_CORE_ERROR("[WorldProbe] grid extent needs {} slots, beyond a single buffer", _slotCount);
        _slotCount = 0;
        return;
    }

    // Host-visible because the readback IS the device writing the answer where
    // the CPU reads it: no copy pass, and the CPU only decodes the entries the
    // touched list names instead of streaming a whole table through a copy.
    const auto createReadbackStorage = [this](std::string_view label, uint32_t bytes)
    {
        return _render->getResourceFactory()->createBuffer(BufferCreateInfo{
            .label       = std::string(label),
            .usage       = EBufferUsage::StorageBuffer,
            .size        = bytes,
            .memoryUsage = EMemoryUsage::GpuToCpu,
        });
    };

    _tableBuffer   = createReadbackStorage("WorldProbe.Table", static_cast<uint32_t>(tableBytes));
    _touchedBuffer = createReadbackStorage("WorldProbe.Touched", static_cast<uint32_t>(touchedBytes));
    _counterBuffer = createReadbackStorage("WorldProbe.CellCount", 4);
    _statsBuffer   = createReadbackStorage("WorldProbe.Stats", kProbeStatCount * sizeof(uint32_t));
    if (!_tableBuffer || !_touchedBuffer || !_counterBuffer || !_statsBuffer) {
        YA_CORE_ERROR("[WorldProbe] failed to allocate the probe readback buffers");
        releaseResources();
        return;
    }

    constexpr uint32_t kProbePoolSets = kProbeDescriptorSetCount * 2; // clear ring + probe ring
    _descriptorPool = IDescriptorPool::create(_render, DescriptorPoolCreateInfo{
                                                         .label   = "WorldProbe_DSP",
                                                         .maxSets = kProbePoolSets,
                                                         .poolSizes = {
                                                             {.type = EPipelineDescriptorType::CombinedImageSampler,
                                                              .descriptorCount = kProbePoolSets * 2},
                                                             {.type = EPipelineDescriptorType::StorageBuffer,
                                                              .descriptorCount = kProbePoolSets * 4},
                                                         },
                                                     });
    if (!_descriptorPool) {
        YA_CORE_ERROR("[WorldProbe] failed to allocate the probe descriptor pool");
        releaseResources();
        return;
    }

    for (uint32_t index = 0; index < kProbeDescriptorSetCount; ++index) {
        _clearSets[index] = _descriptorPool->allocateDescriptorSets(_probeDSL);
        _probeSets[index] = _descriptorPool->allocateDescriptorSets(_probeDSL);
        if (!_clearSets[index] || !_probeSets[index]) {
            YA_CORE_ERROR("[WorldProbe] failed to allocate probe descriptor set {}", index);
            releaseResources();
            return;
        }
    }
    writeStaticDescriptors();
}

void WorldProbePass::writeStaticDescriptors()
{
    if (!_render) {
        return;
    }
    std::vector<WriteDescriptorSet> writes;
    writes.reserve(kProbeDescriptorSetCount * 8);
    const auto appendStorageWrites = [this, &writes](const DescriptorSetHandle& set)
    {
        if (!set) {
            return;
        }
        writes.push_back(IDescriptorSetHelper::writeOneStorageBuffer(set, ProbeBindingTable, _tableBuffer.get()));
        writes.push_back(IDescriptorSetHelper::writeOneStorageBuffer(set, ProbeBindingTouched, _touchedBuffer.get()));
        writes.push_back(IDescriptorSetHelper::writeOneStorageBuffer(set, ProbeBindingCounter, _counterBuffer.get()));
        writes.push_back(IDescriptorSetHelper::writeOneStorageBuffer(set, ProbeBindingStats, _statsBuffer.get()));
    };
    for (const auto& set : _clearSets) {
        appendStorageWrites(set);
    }
    for (const auto& set : _probeSets) {
        appendStorageWrites(set);
    }
    if (!writes.empty()) {
        _render->getDescriptorHelper()->updateDescriptorSets(writes);
    }
}

// ===========================================================================
// Readback
// ===========================================================================

void WorldProbePass::collectCompletedCapture()
{
    if (!_bPendingCapture) {
        return;
    }
    _bPendingCapture = false;

    if (!_render || !_tableBuffer || _slotCount == 0) {
        return;
    }

    // No fence of our own: the capture was recorded into a frame that has been
    // submitted, so an idle device is the completion proof. This is a diagnostic
    // path (automation recording only), which is why a device-wide wait is the
    // right trade here.
    _render->waitIdle();

    const uint32_t frameIndex = _pendingFrameIndex;

    WorldProbeFrameObservation observation;

    auto* counter = _counterBuffer->map<uint32_t>();
    auto* touched = _touchedBuffer->map<uint32_t>();
    auto* table   = _tableBuffer->map<WorldProbeSlot>();
    auto* stats   = _statsBuffer->map<uint32_t>();
    if (counter && touched && table && stats) {
        uint32_t touchedCount = std::min(counter[0], _slotCount);
        observation.cells.reserve(touchedCount);
        for (uint32_t index = 0; index < touchedCount; ++index) {
            const uint32_t slotIndex = touched[index];
            if (slotIndex >= _slotCount) {
                continue;
            }
            const WorldProbeSlot& slot = table[slotIndex];
            if (slot.key == kWorldProbeEmptyKey || slot.count == 0) {
                continue;
            }
            WorldProbeFrameObservation::Cell cell{};
            cell.cell       = worldProbeUnpackKey(slot.key);
            cell.pixelCount = slot.count;
            cell.lum        = static_cast<float>(static_cast<double>(slot.sumLumFixed) /
                                          (static_cast<double>(slot.count) * static_cast<double>(kWorldProbeLumScale)));
            cell.minLum     = worldProbeUnorderFloat(slot.minLumBits);
            cell.maxLum     = worldProbeUnorderFloat(slot.maxLumBits);
            observation.cells.push_back(cell);
        }

        auto& observed = observation.stats;
        observed.acceptedPixels = stats[probeStatIndex(EWorldProbeStat::AcceptedCount)];
        observed.validPixels    = stats[probeStatIndex(EWorldProbeStat::ValidCount)];
        observed.acceptedMinY =
            worldProbeUnorderFloat(stats[probeStatIndex(EWorldProbeStat::AcceptedMinY)]);
        observed.acceptedMaxY =
            worldProbeUnorderFloat(stats[probeStatIndex(EWorldProbeStat::AcceptedMaxY)]);
        observed.acceptedMeanY = meanFromFixed(static_cast<int32_t>(stats[probeStatIndex(EWorldProbeStat::AcceptedSumY)]),
                                               observed.acceptedPixels, kWorldProbeYSumScale);
        observed.validMinY = worldProbeUnorderFloat(stats[probeStatIndex(EWorldProbeStat::ValidMinY)]);
        observed.validMaxY = worldProbeUnorderFloat(stats[probeStatIndex(EWorldProbeStat::ValidMaxY)]);
        observed.validMeanY =
            meanFromFixed(static_cast<int32_t>(stats[probeStatIndex(EWorldProbeStat::ValidSumY)]),
                          observed.validPixels, kWorldProbeYSumScale);
        observed.insertFailures    = stats[probeStatIndex(EWorldProbeStat::InsertFailures)];
        observed.touchedOverflow   = stats[probeStatIndex(EWorldProbeStat::TouchedOverflow)];
        observed.groundBandPixels  = stats[probeStatIndex(EWorldProbeStat::GroundBand)];
        observed.aboveGroundPixels = stats[probeStatIndex(EWorldProbeStat::AboveGround)];
        if (observed.acceptedPixels == 0) {
            observed.acceptedMinY = 0.0f;
            observed.acceptedMaxY = 0.0f;
        }
        if (observed.validPixels == 0) {
            observed.validMinY = 0.0f;
            observed.validMaxY = 0.0f;
        }
    }

    _counterBuffer->unmap();
    _touchedBuffer->unmap();
    _tableBuffer->unmap();
    _statsBuffer->unmap();

    WorldProbeRecorder::get().observeFrame(frameIndex, std::move(observation));
}

// ===========================================================================
// Graph pass
// ===========================================================================

void WorldProbePass::appendGraphPass(RenderGraph&     graph,
                                     const glm::mat4& view,
                                     const glm::mat4& projection,
                                     bool             bReverseViewportY,
                                     bool             bIsDisplayRoot,
                                     RGTextureHandle  depth,
                                     RGTextureHandle  litColor,
                                     Extent2D         viewExtent,
                                     uint64_t         viewId)
{
    auto& recorder = WorldProbeRecorder::get();
    if (!_render || !recorder.isRecording()) {
        return;
    }
    if (!depth.isValid() || !litColor.isValid() || viewExtent.width == 0 || viewExtent.height == 0) {
        return;
    }

    const uint64_t deviceFrame = _render->recordedFrameIndex();
    if (_bPendingCapture) {
        // A family can build more than one graph for the same device frame. The
        // tables belong to the frame that recorded the capture: another View of
        // that same frame must neither overwrite them nor read them back.
        if (deviceFrame == _pendingDeviceFrame) {
            return;
        }
        // Before this frame's capture reuses the tables, hand the previous one over.
        collectCompletedCapture();
    }

    const std::optional<uint32_t> requested = recorder.takeRequestedFrame();
    if (!requested.has_value()) {
        return;
    }
    // Frame 0 of a recording is not measurable: the automation starts the renderer
    // with the recording, so this is the process's first rendered frame, and its
    // lit output is not there yet -- the depth buffer is complete (the GBuffer pass
    // drew) while the view colour still holds the light pass's clear value. The
    // capture would report good geometry with a black luminance, i.e. a fake
    // measurement, so the frame is exported as not observed instead.
    if (*requested == 0 && !_bSeenCapture && deviceFrame < 4) {
        _bSeenCapture = true;
        recorder.observeUnlitFrame(*requested);
        return;
    }
    if (!_bLoggedFirstCapture) {
        _bLoggedFirstCapture = true;
        YA_CORE_INFO("[WorldProbe] capturing view {} at {}x{} (display root: {}, device frame {})",
                     viewId,
                     viewExtent.width,
                     viewExtent.height,
                     bIsDisplayRoot,
                     deviceFrame);
    }

    if (_render->getAPI() != ERenderAPI::Vulkan) {
        if (!_bWarnedUnsupportedBackend) {
            _bWarnedUnsupportedBackend = true;
            YA_CORE_WARN("[WorldProbe] the probe needs the Vulkan readback path; ignoring the capture");
        }
        return;
    }

    ensureResources();
    if (!_tableBuffer || _slotCount == 0 || !_probePipeline || !_clearPipeline || !_probeSets[0]) {
        return;
    }

    const WorldProbeSettings& settings = recorder.settings();
    const glm::mat4 viewProjection    = projection * view;
    const glm::mat4 invViewProjection = glm::inverse(viewProjection);

    WorldProbePushConstantsCPU pushConstants{};
    pushConstants.invViewProjection = invViewProjection;
    pushConstants.originVoxelSize =
        glm::vec4(settings.originX, 0.0f, settings.originZ, settings.voxelSizeMeters());
    pushConstants.params = glm::uvec4(_slotCount - 1,
                                      bReverseViewportY ? 1u : 0u,
                                      *requested,
                                      (viewExtent.width & 0xFFFFu) | ((viewExtent.height & 0xFFFFu) << 16u));
    pushConstants.cellBounds =
        glm::ivec4(settings.cellMinX(), settings.cellMaxX(), settings.cellMinZ(), settings.cellMaxZ());

    WorldProbeClearPushConstantsCPU clearPushConstants{};
    clearPushConstants.slotCount = _slotCount;

    const uint32_t probeGroupsX = (viewExtent.width + kProbeWorkgroupSize - 1) / kProbeWorkgroupSize;
    const uint32_t probeGroupsY = (viewExtent.height + kProbeWorkgroupSize - 1) / kProbeWorkgroupSize;
    const uint32_t clearGroups  = (_slotCount + kProbeClearWorkgroupSize - 1) / kProbeClearWorkgroupSize;

    const BufferResourceState storageInitialState{};
    const auto                table = graph.importBuffer(makeImportedBufferDesc(
        _tableBuffer, "WorldProbe.Table", storageInitialState, EBufferUsage::StorageBuffer));
    const auto touched = graph.importBuffer(makeImportedBufferDesc(
        _touchedBuffer, "WorldProbe.Touched", storageInitialState, EBufferUsage::StorageBuffer));
    const auto counter = graph.importBuffer(makeImportedBufferDesc(
        _counterBuffer, "WorldProbe.CellCount", storageInitialState, EBufferUsage::StorageBuffer));
    const auto stats = graph.importBuffer(makeImportedBufferDesc(
        _statsBuffer, "WorldProbe.Stats", storageInitialState, EBufferUsage::StorageBuffer));

    // The device's flight slot, not a counter: the descriptor set a recording
    // binds must be the one whose previous user has already been waited on.
    const uint32_t        frameSlot    = _render->recordedFrameIndex() % kProbeDescriptorSetCount;
    const DescriptorSetHandle clearSet = _clearSets[frameSlot];
    const DescriptorSetHandle probeSet = _probeSets[frameSlot];

    const auto clearPass = graph.addPass(
        std::format("WorldProbe Clear/{}", viewId),
        [table, counter, stats](RGPassBuilder& passBuilder)
        {
            passBuilder.declareCompute();
            passBuilder.storageWrite(table);
            passBuilder.storageWrite(counter);
            passBuilder.storageWrite(stats);
        },
        [this, clearPushConstants, clearGroups, clearSet](RGRenderContext& ctx)
        {
            auto& commandBuffer = ctx.getCommandBuffer();
            commandBuffer.bindComputePipeline(_clearPipeline.get());
            commandBuffer.bindComputeDescriptorSets(_clearLayout.get(), 0, {clearSet});
            commandBuffer.pushConstants(
                _clearLayout.get(), EShaderStage::Compute, 0, sizeof(clearPushConstants), &clearPushConstants);
            commandBuffer.dispatch(clearGroups, 1, 1);
        });

    _pendingFrameIndex  = *requested;
    _pendingDeviceFrame = deviceFrame;
    _bPendingCapture    = true;
    _bSeenCapture       = true;

    (void)graph.addPass(
        std::format("WorldProbe/{}", viewId),
        [table, touched, counter, stats, depth, litColor, clearPass](RGPassBuilder& passBuilder)
        {
            passBuilder.dependsOn(clearPass);
            passBuilder.declareCompute();
            passBuilder.read(depth);
            passBuilder.read(litColor);
            passBuilder.storageReadWrite(table);
            passBuilder.storageWrite(touched);
            passBuilder.storageWrite(counter);
            passBuilder.storageWrite(stats);
        },
        [this, pushConstants, probeGroupsX, probeGroupsY, probeSet, depth, litColor](RGRenderContext& ctx)
        {
            auto sampler = TextureLibrary::get().getDefaultSampler();
            const auto depthInfo =
                ctx.getBindingContext().resolveTextureDescriptor(depth, sampler.get());
            const auto colorInfo =
                ctx.getBindingContext().resolveTextureDescriptor(litColor, sampler.get());
            YA_CORE_ASSERT(depthInfo.has_value() && colorInfo.has_value(),
                           "WorldProbe could not resolve its input textures");
            if (!depthInfo || !colorInfo) {
                return;
            }

            // Writing this ring's set while the other ring's frame is in flight is
            // the reason there are two sets: an update must never touch a
            // descriptor a recorded command buffer still reads.
            _render->getDescriptorHelper()->updateDescriptorSets({
                IDescriptorSetHelper::genImageWrite(probeSet,
                                                     ProbeBindingDepth,
                                                     0,
                                                     EPipelineDescriptorType::CombinedImageSampler,
                                                     {*depthInfo}),
                IDescriptorSetHelper::genImageWrite(probeSet,
                                                     ProbeBindingLitColor,
                                                     0,
                                                     EPipelineDescriptorType::CombinedImageSampler,
                                                     {*colorInfo}),
            });

            auto& commandBuffer = ctx.getCommandBuffer();
            commandBuffer.bindComputePipeline(_probePipeline.get());
            commandBuffer.bindComputeDescriptorSets(_probeLayout.get(), 0, {probeSet});
            commandBuffer.pushConstants(_probeLayout.get(),
                                        EShaderStage::Compute,
                                        0,
                                        sizeof(pushConstants),
                                        &pushConstants);
            commandBuffer.dispatch(probeGroupsX, probeGroupsY, 1);
        });
}

} // namespace ya