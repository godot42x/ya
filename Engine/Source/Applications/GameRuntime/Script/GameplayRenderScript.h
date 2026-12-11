#pragma once

#include "GameRuntime/Script/GameplayScriptFunctions.h"

namespace ya
{

/// `render.*`: the look projection (`render.setLook`) and any later render
/// module function. Called from `registerGameplayScriptFunctions` at the point
/// the render export used to live, so registration order -- and therefore the
/// generated API dump -- keeps the order it had.
void registerRenderScriptFunctions(GameplayScriptContext ctx);

} // namespace ya
