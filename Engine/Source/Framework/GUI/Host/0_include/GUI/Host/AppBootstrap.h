#pragma once

#include "Core/Api.h"

#include <filesystem>

namespace ya
{

class YA_GUI_API AppBootstrap
{
  public:
    static void initializeProcessCore();
    static void initializeVirtualFileSystem();

    /// Packaged mode exists only when Assets/manifest.json sits beside the
    /// executable. An Engine/ tree alone is a development fallback root, never
    /// permission to block the checkout's own files.
    [[nodiscard]] static bool isPackagedRuntimeRoot(const std::filesystem::path& executableDir);

  private:
    static void configureBundledGraphicsRuntimeEnv();
};

} // namespace ya
