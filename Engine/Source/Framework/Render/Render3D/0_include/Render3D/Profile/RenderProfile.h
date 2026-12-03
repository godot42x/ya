#pragma once
#include "Core/Base.h"

#include <cstdint>
#include <string_view>

namespace ya
{

/// A named capability bundle plus the pass/variant set it implies. Tiers are baked together: one
/// binary carries every row below and the runtime picks one by name, so switching a tier never
/// asks for a second build (Godot picks its renderer the same way).
enum class ERenderTier : uint8_t
{
    Frontier   = 0,
    Compatible = 1,
};

/// How a batch hands its vertex base to the device: `Uniform32` writes indices that already
/// include the base, `RebaseOffset` relies on the draw's base-vertex argument.
enum class EIndexEncoding : uint8_t
{
    Uniform32    = 0,
    RebaseOffset = 1,
};

struct RenderProfile
{
    ERenderTier    tier           = ERenderTier::Frontier;
    const char*    name           = "frontier";
    EIndexEncoding indexEncoding  = EIndexEncoding::Uniform32;
    /// Width of one index. The batch ceiling is not a separate number to maintain: it is what
    /// this width can address, so a tier cannot claim more vertices than its encoding can name.
    uint8_t        indexWidthBits = 32;

    [[nodiscard]] constexpr uint32_t maxBatchVertices() const
    {
        return indexWidthBits >= 32 ? 0xFFFFFFFFu : ((1u << indexWidthBits) - 1u);
    }
    [[nodiscard]] constexpr uint32_t maxBatchQuads() const { return maxBatchVertices() / 4u; }
};

/// Every baked tier, in table order.
[[nodiscard]] YA_RENDER_3D_API const RenderProfile* renderProfiles();
[[nodiscard]] YA_RENDER_3D_API size_t renderProfileCount();

/// Picks the row this process runs. Unknown names are refused by name; nothing silently falls
/// back, because a typo would otherwise look like a tier that behaves like the default.
[[nodiscard]] YA_RENDER_3D_API bool selectRenderTier(std::string_view name);

/// The selected row, and the name it was selected with.
[[nodiscard]] YA_RENDER_3D_API const RenderProfile& currentRenderProfile();
[[nodiscard]] YA_RENDER_3D_API std::string_view currentRenderTierName();

} // namespace ya