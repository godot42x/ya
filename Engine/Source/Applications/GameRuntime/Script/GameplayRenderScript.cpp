#include "GameplayRenderScript.h"

#include "Core/Reflection/Reflection.h"
#include "Core/Scripting/ScriptBindings.h"
#include "Render3D/Common/PostProcessingState.h"

#include <format>

namespace ya
{

namespace
{

using script::ScriptArgs;
using script::ScriptError;
using script::ScriptValue;

// `render.setLook{ ... }`: write the pipeline's post-processing look. The
// options type is the engine's look projection and `PostProcessingState::applyLook`
// owns the field mapping and the enum clamps, so this layer only hands the value
// over. No renderer (a headless run) is a silent no-op so scripts stay runnable
// in tests.
ScriptValue setLookFn(const GameplayScriptContext& ctx, ScriptArgs args)
{
    if (args.size() != 1) {
        throw ScriptError(std::format("expects 1 argument(s), got {}", args.size()));
    }
    const PostProcessingLookOptions* options = script::scriptIf<PostProcessingLookOptions>(args[0]);
    if (options == nullptr) {
        throw ScriptError("expects setLook{ exposure, bloom, grayscale, kernel, ... }");
    }
    if (!ctx.mutatePostProcessing) {
        return {};
    }
    const PostProcessingLookOptions look = *options;
    ctx.mutatePostProcessing([look](PostProcessingState& post) { post.applyLook(look); });
    return {};
}

} // namespace

void registerRenderScriptFunctions(GameplayScriptContext ctx)
{
    script::registerModuleFunction("render", "setLook", [ctx](ScriptArgs args) { return setLookFn(ctx, args); },
                                   {type_index_v<PostProcessingLookOptions>},
                                   YA_SCRIPT_DOC("Changes post-processing look options.", "options"));
}

} // namespace ya
