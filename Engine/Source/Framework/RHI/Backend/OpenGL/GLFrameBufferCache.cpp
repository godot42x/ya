#include "GLFrameBufferCache.h"

#include "GLRender.h"

#include "Core/Log.h"

#include <algorithm>

namespace ya
{

GLFrameBufferCache::GLFrameBufferCache(GLRender& render) : _render(render) {}

GLFrameBufferCache::~GLFrameBufferCache()
{
    // Every entry owns one FBO name; releasing them here is what makes the deletion count
    // match the creation count once the device is gone.
    _entries.clear();
}

bool GLFrameBufferCache::matches(const Entry& entry, const FrameBufferCreateInfo& ci) const
{
    if (entry.framebuffer == nullptr || entry.colors.size() != ci.colorImages.size()) {
        return false;
    }
    if (entry.extent.width != ci.width || entry.extent.height != ci.height) {
        return false;
    }
    for (std::size_t index = 0; index < entry.colors.size(); ++index) {
        const std::shared_ptr<IImage> live = entry.colors[index].lock();
        if (live == nullptr || live.get() != ci.colorImages[index].get()) {
            return false;
        }
    }
    if (entry.depth.lock().get() != ci.depthImages.get()) {
        return false;
    }
    if (entry.depthLayer != ci.depthLayer || entry.colorLayers != ci.colorLayers ||
        entry.depthMip != ci.depthMip || entry.colorMips != ci.colorMips) {
        return false;
    }
    return entry.resolve.lock().get() == ci.resolveImage.get();
}

void GLFrameBufferCache::purge()
{
    // A destroyed attachment must not survive as an FBO: the texture name it referred to
    // is gone, and GL would happily draw into that name for some other image.
    std::erase_if(_entries,
                  [](const std::unique_ptr<Entry>& entry) {
                      if (entry->framebuffer == nullptr) {
                          return true;
                      }
                      for (const std::weak_ptr<IImage>& color : entry->colors) {
                          if (color.expired()) {
                              return true;
                          }
                      }
                      return (entry->bHasDepth && entry->depth.expired()) ||
                             (entry->bHasResolve && entry->resolve.expired());
                  });
}

GLFrameBuffer* GLFrameBufferCache::acquire(const FrameBufferCreateInfo& ci)
{
    purge();

    for (const std::unique_ptr<Entry>& entry : _entries) {
        if (!matches(*entry, ci)) {
            continue;
        }
        entry->lastUsed = ++_tick;
        return entry->framebuffer.get();
    }

    auto entry      = std::make_unique<Entry>();
    entry->extent   = Extent2D{.width = ci.width, .height = ci.height};
    entry->colors.reserve(ci.colorImages.size());
    for (const std::shared_ptr<IImage>& image : ci.colorImages) {
        entry->colors.emplace_back(image);
    }
    entry->colorLayers = ci.colorLayers;
    entry->depthLayer  = ci.depthLayer;
    entry->colorMips   = ci.colorMips;
    entry->depthMip    = ci.depthMip;
    entry->bHasDepth   = ci.depthImages != nullptr;
    entry->bHasResolve = ci.resolveImage != nullptr;
    entry->depth       = ci.depthImages;
    entry->resolve     = ci.resolveImage;
    entry->framebuffer = std::make_unique<GLFrameBuffer>(_render);
    if (!entry->framebuffer->recreate(ci)) {
        return nullptr;
    }
    entry->lastUsed = ++_tick;
    ++_created;

    _entries.push_back(std::move(entry));
    while (_entries.size() > kMaxEntries) {
        const auto oldest = std::min_element(_entries.begin(), _entries.end(),
                                             [](const std::unique_ptr<Entry>& lhs, const std::unique_ptr<Entry>& rhs) {
                                                 return lhs->lastUsed < rhs->lastUsed;
                                             });
        _entries.erase(oldest);
    }
    return _entries.back()->framebuffer.get();
}

} // namespace ya
