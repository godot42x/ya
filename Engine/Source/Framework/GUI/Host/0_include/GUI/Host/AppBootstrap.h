#pragma once

#include "Core/Api.h"

#include <filesystem>

namespace ya
{

/// Process-local bootstrap for a GUI host. It deliberately chooses no file
/// system: VFS mounts are composed by the game/editor runtime, so a standalone
/// GUI application links ya-gui-host without an asset-provider dependency.
class YA_GUI_HOST_API AppBootstrap
{
  public:
    static void initializeProcessCore();

    /// Directory that contains the running executable. Empty when the platform
    /// cannot report it; callers that mount paths choose their own fallback.
    [[nodiscard]] static std::filesystem::path executableDir();

    /// Packaged mode exists only when Assets/manifest.json sits beside the
    /// executable. An Engine/ tree alone is a development fallback root, never
    /// permission to block the checkout's own files.
    [[nodiscard]] static bool isPackagedRuntimeRoot(const std::filesystem::path& executableDir);

    /// Whether c engineDir really is an engine tree, judged by the content every
    /// mount consumer needs rather than by the directory existing.
    ///
    /// Existence alone is not evidence: the logger creates <Engine>/Saved/Logs on
    /// any launch whose mount already points somewhere wrong, so a bare directory
    /// can be a leftover of the previous mis-mount. Accepting it then makes the
    /// mistake permanent -- the mount is pinned to a stub that has no Content, and
    /// every Engine:// path fails from then on.
    [[nodiscard]] static bool isEngineTree(const std::filesystem::path& engineDir);

  private:
    static void configureBundledGraphicsRuntimeEnv();
};

} // namespace ya
