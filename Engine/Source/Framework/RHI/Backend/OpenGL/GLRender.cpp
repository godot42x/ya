#include "GLRender.h"

#include "GLErrorCheckpoint.h"
#include "GLMemoryLedger.h"

#include "Core/Common/DeferredDeletionQueue.h"
#include "Core/Profiling/RenderCounters.h"

#include "RHI/Core/INativePresentationSurface.h"

#include "GLPipeline.h"
#include "OpenGLBuffer.h"
#include "OpenGLFormat.h"
#include "OpenGLImage.h"
#include "OpenGLRenderResourceFactory.h"

#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/ImageResource.h"

#include <Core/Log.h>

#include <algorithm>
#include <cstdlib>

namespace ya
{

GLRender::~GLRender()
{
    destroy();
    // What the device held when it went away, per class: the line a soak run diffs against the
    // one from its own middle, so "flat" can be said about every resource class and not just RSS.
    gl::GLMemoryLedger::get().logSummary();
}

FGpuMemoryStats GLRender::getGpuMemoryStats() const
{
    return gl::GLMemoryLedger::get().snapshot();
}

bool GLRender::init(const RenderCreateInfo& ci)
{
    if (ci.startupSurfaces.empty() || ci.startupSurfaces.front().surface == nullptr) {
        YA_CORE_ERROR("GL device: a startup presentation surface is required; GL has no headless context path here");
        return false;
    }
    if (!IRender::init(ci)) {
        return false;
    }

    INativePresentationSurface& surface = *ci.startupSurfaces.front().surface;
    // Present is the swap; the swap interval follows the swapchain's vsync request.
    if (!_context.create(surface, ci.startupSurfaces.front().swapchainCI.bVsync)) {
        YA_CORE_ERROR("GL device: could not create a GL context on the startup surface");
        return false;
    }
    YA_GL_PROBE("GLRender.contextCreate");
    _state.invalidate();
    // The descriptor table and the framebuffer cache first: the sink reaches for both
    // from its first flush.
    _descriptorHelper  = std::make_unique<GLDescriptorHelper>(*this);
    _frameBufferCache  = std::make_unique<GLFrameBufferCache>(*this);
    _sink             = std::make_unique<GLCommandSink>(*this);
    _factory          = std::make_unique<OpenGLRenderResourceFactory>();

    // Device facts, read from the context that was actually created rather than from the
    // platform this build targets: the same build serves a 4.1 desktop context and a
    // WebGL2 one, and a caller that branches on these has to be told which one it got.
    deriveCapabilities();
    GLint alignment = 0;
    glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &alignment);
    _uniformBufferOffsetAlignment = alignment > 0 ? static_cast<uint32_t>(alignment) : 1u;

    for (const StartupSurfaceDesc& startup : ci.startupSurfaces) {
        if (startup.surface == nullptr) {
            continue;
        }
        if (!createSurfaceContext(*startup.surface, startup.swapchainCI).valid()) {
            // The device was created for this surface: one it cannot present through
            // is a boot failure, not a surface that happens to be closed this tick.
            YA_CORE_ERROR("GL device: the startup surface could not be created (its GL context is gone)");
            return false;
        }
    }
    _initialized = true;
    YA_GL_PROBE("GLRender.surfaceContexts");
    YA_GL_PROBE("GLRender.init");
    YA_CORE_INFO("GL device up: {}", _context.getDeviceInfo().name);
    return true;
}

void GLRender::destroy()
{
    if (!_initialized && _sink == nullptr) {
        return;
    }
    // The surfaces own the swapchains: releasing them while the context is alive is the
    // surface -> swapchain -> device order this backend documents, and the swap below is
    // only legal on a live context.
    _surfaces.clear();
    // Nothing may still be in flight when the objects go: a swap is synchronous for a
    // window, a texture upload may not be. A device whose context creation failed has no
    // context to finish, and an entry point without one is a jump into nothing.
    if (_context.isValid()) {
        glFinish();
        // Deleting a queued texture calls into GL, so the queue has to be drained while the
        // context is still current -- after this line nothing can delete them any more.
        DeferredDeletionQueue::get().flushAll();
    }
    _sink.reset();
    // After the sink: nothing may bind through the table or borrow a framebuffer while its
    // user still exists.
    _descriptorHelper.reset();
    // Deleting the cached names needs a current context, which destroy() still has here.
    _frameBufferCache.reset();
    _factory.reset();
    _context.destroy();
    _initialized = false;
}

void GLRender::setShaderStorage(std::shared_ptr<ShaderStorage> shaderStorage)
{
    _shaderStorage = std::move(shaderStorage);
}

void GLRender::beginRecordedFrame()
{
    ++_frameIndex;

    // Same boundary as Vulkan: the counters describe the frame that was just
    // recorded, so they start from zero here rather than in the sampler.
    resetRenderCounters();
    // Opt-in and rate-limited inside: the per-class series a soak compares, not a frame log.
    gl::GLMemoryLedger::get().sampleIfDue();

    makeCurrent();
}

bool GLRender::submitFrame(const std::vector<void*>& cmdBufs, const std::vector<void*>& waitSemaphores,
                           const std::vector<void*>& signalSemaphores)
{
    (void)cmdBufs;
    (void)waitSemaphores;
    (void)signalSemaphores;
    // The command path is immediate: CommandBuffer::end() already replayed the
    // stream into the context, so the submission only has to make it visible.
    glFlush();
    // Frame boundary for the deferred queue, as Vulkan's fence wait is: everything retired
    // more than the in-flight window ago is now safe to delete. Without this the queue only
    // drained at shutdown, so a font-atlas repack leaked its previous page for the session
    // (4 MiB per repack, one class growing while the process looked flat).
    DeferredDeletionQueue::get().flush(_frameIndex);
    return true;
}

SurfaceId GLRender::createSurfaceContext(INativePresentationSurface& window, const SwapchainCreateInfo& swapchainCI)
{
    if (_sink == nullptr) {
        return {};
    }
    auto surface = std::make_unique<GLRenderSurfaceContext>(*this, window, swapchainCI);
    if (!surface->init(swapchainCI)) {
        return {};
    }
    const uint32_t index = _nextSurfaceId++;
    _surfaces.emplace(index, std::move(surface));
    return SurfaceId{.index = index, .generation = 1};
}

IRenderSurfaceContext* GLRender::findSurface(SurfaceId id) const
{
    if (!id.valid()) {
        return nullptr;
    }
    const auto it = _surfaces.find(id.index);
    return it == _surfaces.end() ? nullptr : it->second.get();
}

IRenderSurfaceContext* GLRender::findSurface(INativePresentationSurface& window) const
{
    for (const auto& [index, surface] : _surfaces) {
        (void)index;
        if (surface->getSurface() == &window) {
            return surface.get();
        }
    }
    return nullptr;
}

SurfaceId GLRender::findSurfaceId(INativePresentationSurface& window) const
{
    for (const auto& [index, surface] : _surfaces) {
        if (surface->getSurface() == &window) {
            return SurfaceId{.index = index, .generation = 1};
        }
    }
    return {};
}

SurfaceId GLRender::findSurfaceId(const IRenderSurfaceContext& surface) const
{
    for (const auto& [index, registered] : _surfaces) {
        if (registered.get() == &surface) {
            return SurfaceId{.index = index, .generation = 1};
        }
    }
    return {};
}

bool GLRender::destroySurfaceContext(SurfaceId id)
{
    if (!id.valid()) {
        return false;
    }
    return _surfaces.erase(id.index) > 0;
}

void GLRender::allocateCommandBuffers(uint32_t count, std::vector<std::shared_ptr<CommandBuffer>>& outBuffers)
{
    outBuffers.reserve(outBuffers.size() + count);
    for (uint32_t i = 0; i < count; ++i) {
        auto buffer = std::make_shared<CommandBuffer>(*_sink);
        buffer->begin(false);
        outBuffers.push_back(std::move(buffer));
    }
}

void GLRender::waitIdle()
{
    glFinish();
}

CommandBuffer* GLRender::beginIsolateCommands(const std::string& context)
{
    (void)context;
    auto* buffer = new CommandBuffer(*_sink);
    buffer->begin(false);
    return buffer;
}

void GLRender::endIsolateCommands(CommandBuffer* commandBuffer)
{
    if (commandBuffer == nullptr) {
        return;
    }
    if (!commandBuffer->end()) {
        // The recording could not be committed. Returning normally would tell the caller
        // its upload landed while the stream may already have been issued part way, so a
        // refused isolated recording stops by name instead of pretending.
        YA_CORE_ERROR("GLRender::endIsolateCommands: the isolated recording was refused; stopping by name instead of "
                      "reporting an upload that never committed");
        std::terminate();
    }
    delete commandBuffer;
}

IDescriptorSetHelper* GLRender::getDescriptorHelper()
{
    // A real table, not a stub: a set written through this helper is what the sink binds
    // when a draw names it. It answers null only when the device is not initialized,
    // which is the same moment nothing else here can be called either.
    return _descriptorHelper.get();
}

IRenderResourceFactory* GLRender::getResourceFactory()
{
    return _factory.get();
}

void* GLRender::createSemaphore(const char* debugName)
{
    (void)debugName;
    // GL presents synchronously through the windowing system and orders its own work, so
    // a caller that waits on a present semaphore has nothing to wait for. Non-null so a
    // caller that reads null as failure keeps working; the pointer is never dereferenced.
    static int kDummySemaphore = 0;
    return &kDummySemaphore;
}

void GLRender::destroySemaphore(void* semaphore)
{
    (void)semaphore;
}

namespace
{

/// A fence is one GLsync: GL's own completion token for the command stream, replaced every submit.
struct GLFence
{
    GLsync sync = nullptr;
};

} // namespace

void* GLRender::createFence(const char* debugName)
{
    (void)debugName;
    return new GLFence{};
}

void GLRender::waitFence(void* fence)
{
    if (fence == nullptr) {
        return;
    }
    auto* glFence = static_cast<GLFence*>(fence);
    if (glFence->sync == nullptr) {
        return;
    }
    makeCurrent();
    for (;;) {
        // A timeout is the wait's own budget, not the GPU's answer: the caller asked to wait until the
        // work is done, so GL_TIMEOUT_EXPIRED means ask again rather than report completion.
        const GLenum status = glClientWaitSync(glFence->sync, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
        if (status == GL_ALREADY_SIGNALED || status == GL_CONDITION_SATISFIED) {
            break;
        }
        if (status == GL_WAIT_FAILED) {
            YA_CORE_ERROR("GL fence: glClientWaitSync failed ({:#x}); the fence is dropped rather than "
                          "reported as signalled",
                          glGetError());
            break;
        }
    }
    glDeleteSync(glFence->sync);
    glFence->sync = nullptr;
}

void GLRender::destroyFence(void* fence)
{
    if (fence == nullptr) {
        return;
    }
    auto* glFence = static_cast<GLFence*>(fence);
    if (glFence->sync != nullptr) {
        makeCurrent();
        glDeleteSync(glFence->sync);
        glFence->sync = nullptr;
    }
    delete glFence;
}

void GLRender::submitToQueue(const std::vector<void*>& cmdBufs, const std::vector<void*>& waitSemaphores,
                             const std::vector<void*>& signalSemaphores, void* fence)
{
    (void)cmdBufs;
    (void)waitSemaphores;
    (void)signalSemaphores;
    // The flush and the fence belong to the context the commands were executed on; making
    // it current after glFlush would insert the fence on a context that never ran them.
    if (!makeCurrent()) {
        YA_CORE_ERROR("GL fence: submitToQueue has no current context; the fence would never signal");
        return;
    }
    glFlush();
    if (fence == nullptr) {
        return;
    }
    auto* glFence = static_cast<GLFence*>(fence);
    if (glFence->sync != nullptr) {
        // A submit before the previous wait leaves a token nothing points at any more.
        glDeleteSync(glFence->sync);
        glFence->sync = nullptr;
    }
    glFence->sync = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
}


void GLRender::deriveCapabilities()
{
    const uint32_t major   = _context.versionMajor();
    const uint32_t minor   = _context.versionMinor();
    const bool     bEs     = _context.isEsContext();
    const auto     atLeast = [major, minor](uint32_t reqMajor, uint32_t reqMinor)
    { return major > reqMajor || (major == reqMajor && minor >= reqMinor); };

    _capabilities = RenderCapabilities{};
    // API floors, not guesses: geometry shaders are GL 3.2 / ES 3.2, compute and shader
    // storage buffers GL 4.3 / ES 3.1, indirect draws GL 4.0 / ES 3.1 and the counted form
    // GL 4.6 / ES 3.2. Mesh and task shaders exist in no GL version this backend can meet.
    // Same rule as the indirect draws below: the CONTEXT has geometry stages from GL 3.2 on, but
    // this backend's program builder refuses any module that carries one, so the honest bit is
    // false -- a caller that read true here would build a program and get it refused at replay.
    _capabilities.geometryShader = false;
    const bool bComputeFloor     = bEs ? atLeast(3, 1) : atLeast(4, 3);
    _capabilities.computeShader  = bComputeFloor;
    _capabilities.storageBuffer  = bComputeFloor;
    // GL has no push-constant stage and GL 4.1 will not grow one. This stays false because it is a
    // device fact, not a choice: the bytes reach the shader through emulatesPushConstants() (each
    // member as a uniform value), which is a property of this backend, not of the device.
    _capabilities.pushConstant   = false;
    // The CONTEXT may offer indirect draws from GL 4.0 on, but this sink still refuses
    // them by name; a caller that reads true here would take a path that fails at replay.
    // The bit answers what can be recorded, and the sink's named refusal is what says the
    // context could do more -- promotion belongs to the batch that implements the drawing.
    _capabilities.drawIndirect             = false;
    _capabilities.drawIndexedIndirect      = false;
    _capabilities.drawIndexedIndirectCount = false;
    _capabilities.baseVertexDraw           = atLeast(3, 2);
    _capabilities.dynamicCullMode          = true;
    _capabilities.dynamicRendering         = true;
    _capabilities.meshShader               = false;
    _capabilities.taskShader               = false;

    // The indexed-texture budget from what the device reports. GL never claims
    // non-uniform sampler-array indexing: the generated constant switch is legal
    // on every context this backend meets (and is the only legal form on ES).
    {
        GLint limit = 0;
        glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &limit);
        const auto fragmentSamplers = static_cast<uint32_t>(limit);
        glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &limit);
        const auto combinedSamplers = static_cast<uint32_t>(limit);
        _capabilities.indexedTextures = {
            .maxStageSamplers      = fragmentSamplers,
            .maxStageSampledImages = fragmentSamplers,
            .maxStageResources     = fragmentSamplers,
            .maxSetSamplers        = combinedSamplers,
            .maxSetSampledImages   = combinedSamplers,
            .maxCombinedSamplers   = combinedSamplers,
        };
        const auto indexedProfile = _capabilities.indexedTextures.select();
        YA_CORE_INFO("Indexed textures: supported=false enabled=false stageSamplers={} combinedSamplers={} profile={}",
                     fragmentSamplers, combinedSamplers,
                     indexedProfile ? indexed_texture::info(*indexedProfile).name : "unavailable");
    }

    // The one mip reduction this backend implements is a linear blit chain (glBlitFramebuffer with
    // GL_LINEAR), not the built-in helper's unspecified filter. Claim it here; the check below warns if
    // the reference colour format cannot actually be reduced, so the claim is verified at boot rather
    // than discovered on the first texture that silently loses its chain.
    _capabilities.mipGenerationModes = mipGenerationModeBit(EMipGenerationMode::LinearBlit);
    if (!supportsMipGeneration(EFormat::R8G8B8A8_UNORM, EMipGenerationMode::LinearBlit)) {
        YA_CORE_WARN("GL: capabilities claim LinearBlit mip generation but R8G8B8A8_UNORM reports it unsupported");
    }

    const RenderDeviceInfo info = _context.getDeviceInfo();
    // One startup audit next to the version string: "this device lacks X" is a fact about
    // the boot, and finding it at frame 12 instead is how a caller draws the wrong thing.
    YA_CORE_INFO("GL device capabilities (from '{}'): geometryShader={} computeShader={} storageBuffer={} "
                 "pushConstant={} drawIndirect={} drawIndexedIndirect={} drawIndexedIndirectCount={} baseVertexDraw={} "
                 "dynamicCullMode={} dynamicRendering={}",
                 info.apiVersion, _capabilities.geometryShader, _capabilities.computeShader,
                 _capabilities.storageBuffer, _capabilities.pushConstant, _capabilities.drawIndirect,
                 _capabilities.drawIndexedIndirect, _capabilities.drawIndexedIndirectCount, _capabilities.baseVertexDraw,
                 _capabilities.dynamicCullMode, _capabilities.dynamicRendering);
}

TextureFormatSupportInfo GLRender::queryTextureFormatSupport(EFormat::T format) const
{
    GLenum internalFormat = 0;
    GLenum externalFormat = 0;
    GLenum uploadType     = 0;
    const bool supported  = glFormatOf(format, internalFormat, externalFormat, uploadType);
    // A format the table cannot name is not silently substituted: the caller is told and
    // decides, which is what keeps a channel swap from becoming a "white texture" bug.
    return TextureFormatSupportInfo{
        .sampled            = supported,
        .sampledTransferDst = supported,
        .linearSampled      = supported && format != EFormat::R32_UINT,
    };
}

bool GLRender::isImageFormatSupported(EFormat::T format, EImageUsage::T usage, EImageCreateFlag::T flags,
                                      ESampleCount::T samples) const
{
    // Allocation compatibility does not imply arbitrary sampled-view support: a multisample
    // or sparse image is not something this backend can hand out.
    if ((flags & ~static_cast<uint32_t>(EImageCreateFlag::CubeCompatible)) != 0) {
        return false;
    }
    if (samples != ESampleCount::Sample_1) {
        return false;
    }
    GLenum internalFormat = 0;
    GLenum externalFormat = 0;
    GLenum uploadType     = 0;
    if (!glFormatOf(format, internalFormat, externalFormat, uploadType)) {
        return false;
    }
    constexpr uint32_t supportedUsage = EImageUsage::TransferSrc | EImageUsage::TransferDst | EImageUsage::Sampled |
                                        EImageUsage::ColorAttachment | EImageUsage::DepthStencilAttachment |
                                        EImageUsage::TransientAttachment;
    if (usage == EImageUsage::None || (static_cast<uint32_t>(usage) & ~supportedUsage) != 0) {
        return false;
    }
    const bool depth = EFormat::isDepthFormat(format);
    if ((static_cast<uint32_t>(usage) & EImageUsage::ColorAttachment) != 0 && depth) {
        return false;
    }
    if ((static_cast<uint32_t>(usage) & EImageUsage::DepthStencilAttachment) != 0 && !depth) {
        return false;
    }
    return true;
}

bool GLRender::supportsMipGeneration(EFormat::T format) const
{
    GLenum internalFormat = 0;
    GLenum externalFormat = 0;
    GLenum uploadType     = 0;
    if (!glFormatOf(format, internalFormat, externalFormat, uploadType)) {
        return false;
    }
    // A linear blit needs a filtered reduction: depth formats have none, compressed contents
    // cannot be filtered by GL, and an integer format has no filtered sampling at all.
    if (EFormat::isDepthFormat(format) || glFormatIsCompressed(format)) {
        return false;
    }
    return externalFormat != GL_RED_INTEGER && externalFormat != GL_RG_INTEGER &&
           externalFormat != GL_RGB_INTEGER && externalFormat != GL_RGBA_INTEGER;
}

} // namespace ya
