#pragma once

#include "Core/Api.h"

namespace ya
{

/// Process-level bootstrap that belongs to the game runtime, not to a GUI host.
/// A standalone GUI application links ya-gui-host and chooses its own file
/// system; the engine/game mounts are composed here where the game shell lives.
class YA_GAME_RUNTIME_API GameRuntimeBootstrap
{
  public:
    static void initializeVirtualFileSystem();
};

} // namespace ya
