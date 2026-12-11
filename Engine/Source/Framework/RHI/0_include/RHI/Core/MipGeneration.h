#pragma once

#include <cstdint>

namespace ya
{

/// The mip-chain downsampling contract: how a backend reduces each level from the one above it.
///
/// This is a request parameter, not a backend hint. Two backends must build the SAME chain for a
/// given mode, so a caller states the mode and a backend that cannot execute it refuses by name
/// instead of substituting its own default. The two used to differ: Vulkan blitted each level with
/// a linear filter, while OpenGL used the built-in mip-chain helper whose reduction filter the GL
/// spec leaves open -- so the same source cubemap produced two different higher levels, and every
/// material that sampled them differed in colour.
///
/// See .agents/review/2026-12-03-assetclosure-ibl.md.
enum class EMipGenerationMode : uint32_t
{
    /// Not a request. Every sink refuses it, so a caller that forgot to name a mode cannot get a
    /// driver default instead.
    Undefined = 0,
    /// Each level is a linear-filtered half-size blit from the level above:
    /// Vulkan vkCmdBlitImage(VK_FILTER_LINEAR) / GL glBlitFramebuffer(GL_LINEAR).
    LinearBlit,
    /// Each texel of a level is the 2x2 box average of the level above. No backend this build
    /// carries has a specification-guaranteed implementation, so requesting it is refused by name
    /// rather than served by the blit path under another label.
    Box,

    Count,
};

/// The mode name for refusal messages and capability bookkeeping. Never null: an out-of-range
/// value still has to be printable, because that is exactly what a corrupt request looks like.
inline const char* mipGenerationModeName(EMipGenerationMode mode)
{
    switch (mode)
    {
    case EMipGenerationMode::Undefined:  return "Undefined";
    case EMipGenerationMode::LinearBlit: return "LinearBlit";
    case EMipGenerationMode::Box:        return "Box";
    case EMipGenerationMode::Count:      return "Count";
    }
    return "Invalid";
}

/// One bit per mode: the form RenderCapabilities stores its device-wide support in, so a mode the
/// device does not implement is a zero bit rather than a second table that can drift. Undefined and
/// Count are never supported capabilities, so their bit is meaningless.
inline constexpr uint32_t mipGenerationModeBit(EMipGenerationMode mode)
{
    return 1u << static_cast<uint32_t>(mode);
}

} // namespace ya
