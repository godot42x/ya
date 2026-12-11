#include "ECS/Systems/ScriptInstance.h"

#include "Core/Common/AssetRef.h"
#include "ECS/Systems/Components/LuaScriptComponent.h"
#include "ECS/Systems/ScriptPropertyPreview.h"
#include "ECS/Systems/UILogicAuthoring.h"
#include "Resource/AssetManager.h"

#include <optional>
#include <utility>

namespace ya
{
namespace
{

void (*gDropScriptInstance)(uint64_t) = nullptr;

IScriptPropertyPreview* gScriptPropertyPreview = nullptr;
IUILogicAuthoring*      gUILogicAuthoring      = nullptr;

} // namespace

void setDropScriptInstance(void (*fn)(uint64_t runtimeId))
{
    gDropScriptInstance = fn;
}

void dropScriptInstance(uint64_t runtimeId)
{
    if (runtimeId == 0 || !gDropScriptInstance) {
        return;
    }
    gDropScriptInstance(runtimeId);
}

void setScriptPropertyPreview(IScriptPropertyPreview* preview)
{
    gScriptPropertyPreview = preview;
}

IScriptPropertyPreview* scriptPropertyPreview()
{
    return gScriptPropertyPreview;
}

void setUILogicAuthoring(IUILogicAuthoring* authoring)
{
    gUILogicAuthoring = authoring;
}

IUILogicAuthoring* uiLogicAuthoring()
{
    return gUILogicAuthoring;
}

std::string ScriptInstance::path() const
{
    if (!scriptId.isNil())
    {
        if (const IAssetRefResolver* resolver = getAssetRefResolver())
        {
            if (const std::optional<std::string> resolved = resolver->pathForUuid(scriptId))
            {
                return *resolved;
            }
        }
    }
    return scriptHint;
}

void ScriptInstance::setPath(std::string_view path)
{
    scriptHint = normalizeScriptPath(path);
    scriptId   = AssetId{};
    if (scriptHint.empty())
    {
        return;
    }
    if (const IAssetRefResolver* resolver = getAssetRefResolver())
    {
        if (const std::optional<AssetId> id = resolver->uuidForPath(scriptHint))
        {
            scriptId = *id;
        }
    }
}

void ScriptInstance::setAssetId(const AssetId& id, std::string_view hint)
{
    scriptId   = id;
    scriptHint = normalizeScriptPath(hint);
}

std::string ScriptInstance::normalizeScriptPath(std::string_view path)
{
    return AssetManager::normalizeScriptAssetPath(path);
}

void LuaScriptComponent::releaseLuaHandles()
{
    for (auto& script : scripts) {
        if (script.runtimeId == 0) {
            continue;
        }
        dropScriptInstance(script.runtimeId);
        script.bLoaded   = false;
        script.runtimeId = 0;
    }
}

} // namespace ya
