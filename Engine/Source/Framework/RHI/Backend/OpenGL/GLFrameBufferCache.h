#pragma once

#include "GLFrameBuffer.h"

#include "RHI/Core/FrameBuffer.h"

#include <memory>
#include <vector>

namespace ya
{

struct GLRender;

/// The device's framebuffers, one per distinct attachment set.
///
/// A render pass IS a framebuffer in GL, so a frame with N passes would otherwise create
/// and delete N FBO names per frame. Building one is not free (name, attachments, status
/// check) and the same pass in the next frame describes the same attachments, so the
/// device keeps them and the sink borrows one per pass.
///
/// This is the ONLY owner of the texture -> framebuffer mapping: the device keeps no
/// table of its own, and a sink keeps no cache (GL has one context, so two caches would
/// be two answers to the same question).
///
/// An entry is dropped as soon as one of its attachments is gone: the images are held as
/// weak references, so a destroyed render target invalidates the entry on the next
/// acquire instead of leaving a framebuffer that points at a deleted texture name.
class YA_RHI_BACKEND_API GLFrameBufferCache final
{
  public:
    explicit GLFrameBufferCache(GLRender& render);
    ~GLFrameBufferCache();

    GLFrameBufferCache(const GLFrameBufferCache&)            = delete;
    GLFrameBufferCache& operator=(const GLFrameBufferCache&) = delete;

    /// The framebuffer for these attachments, created on first use and reused after that.
    /// Returns null when it cannot be created (the framebuffer names why). The caller
    /// still calls begin()/end() around its pass: acquiring does not bind.
    GLFrameBuffer* acquire(const FrameBufferCreateInfo& ci);

    /// Drops every entry whose attachments are gone. acquire() does this itself; it is
    /// public so a caller that just released a render target can reclaim at once.
    void purge();

    [[nodiscard]] std::size_t size() const { return _entries.size(); }
    /// How many framebuffers this cache has created. A test can prove reuse with it: a
    /// reused entry does not change it.
    [[nodiscard]] uint64_t createdCount() const { return _created; }

  private:
    struct Entry
    {
        std::vector<std::weak_ptr<IImage>> colors;
        std::weak_ptr<IImage>              depth;
        std::vector<uint32_t>              colorLayers;
        uint32_t                           depthLayer = 0;
        std::vector<uint32_t>              colorMips;
        uint32_t                           depthMip = 0;
        std::weak_ptr<IImage>              resolve;
        /// An empty weak_ptr is "expired" too, so whether an attachment was stated has to
        /// be recorded rather than inferred from the reference.
        bool     bHasDepth   = false;
        bool     bHasResolve = false;
        Extent2D extent{};
        std::unique_ptr<GLFrameBuffer>     framebuffer;
        uint64_t                           lastUsed = 0;
    };

    /// Whether \p entry stands for exactly \p ci: same live attachments, same extent.
    [[nodiscard]] bool matches(const Entry& entry, const FrameBufferCreateInfo& ci) const;

    /// What a frame is expected to need at once. Past it the least recently used entry is
    /// dropped: a resize would otherwise leave one dead-extent entry per size.
    static constexpr std::size_t kMaxEntries = 16;

    GLRender&                           _render;
    std::vector<std::unique_ptr<Entry>> _entries;
    uint64_t                            _tick    = 0;
    uint64_t                            _created = 0;
};

} // namespace ya
