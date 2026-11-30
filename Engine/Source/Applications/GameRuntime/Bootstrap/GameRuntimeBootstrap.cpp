#include "GameRuntime/Bootstrap/GameRuntimeBootstrap.h"

#include "Core/Log.h"
#include "Core/System/VirtualFileSystem.h"
#include "GUI/Host/AppBootstrap.h"

#include <filesystem>

namespace ya
{

void GameRuntimeBootstrap::initializeVirtualFileSystem()
{
    if (VirtualFileSystem::get() != nullptr) {
        return;
    }

    VirtualFileSystem::init();
    auto* vfs = VirtualFileSystem::get();
    YA_CORE_ASSERT(vfs != nullptr, "VirtualFileSystem init failed");

    // A packaged runtime is moved away from the checkout: cwd is then the
    // caller's directory, not the package. Anchor mounts at the executable's
    // directory when that directory carries a package manifest or Engine tree.
    std::filesystem::path       workingRoot   = std::filesystem::weakly_canonical(std::filesystem::current_path());
    const std::filesystem::path executableDir = AppBootstrap::executableDir();
    bool                        packaged      = false;
    if (!executableDir.empty()) {
        // The manifest is the only authority for packaged mode. An Engine tree
        // next to a development build is merely a fallback mount root; it must
        // not enable the package guard and lock the checkout out of its own files.
        packaged = AppBootstrap::isPackagedRuntimeRoot(executableDir);
        if (packaged) {
            workingRoot = executableDir;
            vfs->setPackageRoot(workingRoot);
        }
        else if (AppBootstrap::isEngineTree(executableDir / "Engine")) {
            // Only a directory that carries the content the mounts need is a
            // fallback root. Testing existence here accepted a leftover
            // <Engine>/Saved/Logs that the logger itself had created during an
            // earlier mis-mount, which pinned Engine: to a stub with no Content and
            // broke every Engine:// path from then on.
            workingRoot = executableDir;
        }
    }

    const std::filesystem::path engineDir = workingRoot / "Engine";
    if (!AppBootstrap::isEngineTree(engineDir)) {
        YA_CORE_ERROR("Engine tree not found at '{}': Engine:// and ThirdParty:// would resolve to nothing. "
                      "Point the executable at a checkout or a package with Engine/Content and Engine/ThirdParty.",
                      engineDir.string());
    }

    vfs->mount(ya::kEngineMountName, engineDir);
    vfs->mount("ThirdParty", engineDir / "ThirdParty");
}

} // namespace ya
