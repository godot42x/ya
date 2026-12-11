#pragma once

#include "Core/Api.h"
#include "Core/Common/AssetId.h"
#include "Core/Scripting/ScriptValue.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ya
{

/// One editable script property: the C++ copy of a `_PROPERTIES` row, safe to
/// keep after the Lua state that produced it is gone.
struct ScriptProperty
{
    std::string         name;
    script::ScriptValue value;
    std::string         typeHint;
    float               min             = 0.0f;
    float               max             = 100.0f;
    std::string         tooltip         = "";
};

/// One script attached to one host. The authored half (path, enabled, order
/// override, property overrides) is what hosts serialize. Live Lua tables and
/// callbacks are not stored here: the Lua backend keeps them on the system
/// that loaded the instance, keyed by `runtimeId`. `runtimeId == 0` means no
/// live table. The editor preview never assigns an id.
struct ScriptInstance
{
    /// Authored identity: the script asset's uuid. The file path is derived from
    /// it through the installed asset-ref resolver, so a moved script keeps its
    /// reference. `scriptHint` is the display fallback stored beside the uuid.
    AssetId     scriptId;
    std::string scriptHint;

    bool        bLoaded                    = false;
    bool        bAuthoringPreviewAttempted = false;
    bool        bAuthoringPreviewLoaded    = false;
    /// Key in the runtime's live registry; 0 while not loaded by a runtime.
    uint64_t runtimeId = 0;

    std::vector<ScriptProperty>                       properties;
    std::unordered_map<std::string, script::ScriptValue> propertyOverrides;

    bool enabled = true;

    /// `executionOrder` declared by the script table; read on load, not serialized.
    int scriptExecutionOrder = 0;
    /// Per-instance override, serialized only when set.
    std::optional<int> executionOrderOverride;

    /// Lower runs first. Ties fall back to the host's own order.
    [[nodiscard]] int executionOrder() const { return executionOrderOverride.value_or(scriptExecutionOrder); }

    /// Current path: the resolver's answer for `scriptId`, or the hint when the
    /// catalog cannot answer (no resolver yet, or an unregistered file). This is
    /// derived data; never serialize it as the reference.
    [[nodiscard]] YA_ECS_SYSTEMS_API std::string path() const;

    /// Authoring entry point: resolve `path` to an identity through the installed
    /// resolver. A path the catalog does not know keeps a nil id and stays
    /// display-only until an identity is created for it.
    YA_ECS_SYSTEMS_API void setPath(std::string_view path);

    /// Deserialization / picker entry point: bind an identity directly.
    YA_ECS_SYSTEMS_API void setAssetId(const AssetId& id, std::string_view hint);

    [[nodiscard]] bool hasScript() const { return !scriptId.isNil() || !scriptHint.empty(); }

    static YA_ECS_SYSTEMS_API std::string normalizeScriptPath(std::string_view path);
};

/// Installed by the Lua backend. ECS can drop a live table by id (component
/// release, an editor path change) without including a Lua header. The
/// function itself lives in the Lua module; this pointer lives in
/// ya-ecs-systems so there is one copy across DLLs. Sol tables are not
/// stored here.
YA_ECS_SYSTEMS_API void setDropScriptInstance(void (*fn)(uint64_t runtimeId));

/// No-op for 0, an unknown id, or before a backend installs the hook.
/// Does not run onDestroy.
YA_ECS_SYSTEMS_API void dropScriptInstance(uint64_t runtimeId);

} // namespace ya
