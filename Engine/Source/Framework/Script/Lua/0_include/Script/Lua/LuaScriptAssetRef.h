#pragma once

#include "Core/Common/AssetRef.h"

namespace ya
{

/// The script asset type the Lua backend executes. A `.lua` file is source text
/// the backend reads by path: it owns no resource slot and no identity of its own
/// yet (sidecar identity is separate, deferred work), so this ref carries only the
/// registry row that answers "is this path a script" for pickers, the editor's
/// opener table and the content browser.
struct YA_SCRIPT_LUA_API LuaScriptAssetRef : public AssetRefBase
{
    YA_REFLECT_BEGIN(LuaScriptAssetRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    /// Nothing to bind: the Lua backend reads the file itself, so there is no
    /// resource slot behind this type. The override exists because the base
    /// class requires it; it must stay a no-op rather than guess a slot.
    void rebind() override {}

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{
            .name        = "LuaScript",
            .displayName = "Select Lua Script",
            .extensions  = {".lua"},
            // Authored source the backend reads by path, with a producer that
            // proves the edge set. Its identity is a sidecar the tooling creates:
            // there is no importer to produce one.
            .packing              = EAssetPacking::Shippable,
            .refType              = type_index_v<LuaScriptAssetRef>,
            .needsSidecarIdentity = true,
        };
    }
};

} // namespace ya
