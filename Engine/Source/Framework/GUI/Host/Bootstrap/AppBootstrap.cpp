#include "GUI/Host/AppBootstrap.h"
#include "Core/Base.h"

#include "Core/Reflection/DeferredInitializer.h"
#include "Core/System/VirtualFileSystem.h"

#include <filesystem>
#include <string>

#if defined(__APPLE__)
    #include <mach-o/dyld.h>
#elif defined(__linux__)
    #include <limits.h>
    #include <unistd.h>
#elif defined(_WIN32)
    #include <windows.h>
#endif

namespace ya
{

namespace
{

std::filesystem::path getExecutableDir()
{
#if defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
        return {};
    }
    return std::filesystem::weakly_canonical(std::filesystem::path(buffer.c_str())).parent_path();
#elif defined(__linux__)
    char    buffer[PATH_MAX] = {};
    const ssize_t length = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (length <= 0) {
        return {};
    }
    return std::filesystem::weakly_canonical(std::filesystem::path(std::string(buffer, static_cast<size_t>(length)))).parent_path();
#elif defined(_WIN32)
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = ::GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return {};
        }
        if (length < buffer.size() - 1) {
            buffer.resize(length);
            break;
        }
        buffer.resize(buffer.size() * 2);
    }
    return std::filesystem::weakly_canonical(std::filesystem::path(buffer)).parent_path();
#else
    return {};
#endif
}

} // namespace

void AppBootstrap::initializeProcessCore()
{
    configureBundledGraphicsRuntimeEnv();
    ::ya::reflection::DeferredInitializerQueue::instance().executeAll();
}

bool AppBootstrap::isPackagedRuntimeRoot(const std::filesystem::path& executableDir)
{
    if (executableDir.empty()) {
        return false;
    }
    std::error_code ec;
    return std::filesystem::is_regular_file(executableDir / "Assets" / "manifest.json", ec) && !ec;
}

bool AppBootstrap::isEngineTree(const std::filesystem::path& engineDir)
{
    if (engineDir.empty()) {
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(engineDir, ec) || ec) {
        return false;
    }

    // Content is the one marker that is both necessary and unforgeable here: it is
    // what FPaths::EngineContentDir() resolves to, so a tree without it cannot
    // serve any Engine:// path. The logger never creates it, unlike Saved.
    if (!std::filesystem::is_directory(engineDir / "Content", ec) || ec) {
        return false;
    }

    // One more independent marker, so a stray directory that happens to contain a
    // "Content" folder is still rejected. ThirdParty is mounted right after Engine
    // and is absent from any layout a mis-mount could leave behind.
    if (!std::filesystem::is_directory(engineDir / "ThirdParty", ec) || ec) {
        return false;
    }

    return true;
}

void AppBootstrap::initializeVirtualFileSystem()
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
    std::filesystem::path workingRoot = std::filesystem::weakly_canonical(std::filesystem::current_path());
    const std::filesystem::path executableDir = getExecutableDir();
    bool                        packaged      = false;
    if (!executableDir.empty()) {
        // The manifest is the only authority for packaged mode. An Engine tree
        // next to a development build is merely a fallback mount root; it must
        // not enable the package guard and lock the checkout out of its own files.
        packaged = AppBootstrap::isPackagedRuntimeRoot(executableDir);
        if (packaged) {
            workingRoot = executableDir;
            vfs->setPackageRoot(workingRoot);
        } else if (AppBootstrap::isEngineTree(executableDir / "Engine")) {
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

void AppBootstrap::configureBundledGraphicsRuntimeEnv()
{
#if defined(__APPLE__)
    if (std::getenv("VK_ICD_FILENAMES") != nullptr) {
        return;
    }

    const auto executableDir = getExecutableDir();
    if (executableDir.empty()) {
        return;
    }

    std::filesystem::path sdkRoot;
    for (auto current = executableDir; !current.empty(); current = current.parent_path()) {
        const auto candidate = current / "Engine" / "ThirdParty" / "VulkanSDK";
        if (std::filesystem::is_directory(candidate)) {
            sdkRoot = candidate;
            break;
        }
    }
    if (sdkRoot.empty()) {
        return;
    }

    std::filesystem::path selectedSdkDir;
    for (const auto& entry : std::filesystem::directory_iterator(sdkRoot)) {
        if (!entry.is_directory()) {
            continue;
        }
        const auto sdkDir   = entry.path() / "macOS";
        const auto icdJson  = sdkDir / "share" / "vulkan" / "icd.d" / "MoltenVK_icd.json";
        const auto moltenVk = sdkDir / "lib" / "libMoltenVK.dylib";
        if (std::filesystem::is_regular_file(icdJson) && std::filesystem::is_regular_file(moltenVk)) {
            if (selectedSdkDir.empty() || entry.path().filename().string() > selectedSdkDir.parent_path().filename().string()) {
                selectedSdkDir = sdkDir;
            }
        }
    }

    if (selectedSdkDir.empty()) {
        return;
    }

    const auto icdJson  = selectedSdkDir / "share" / "vulkan" / "icd.d" / "MoltenVK_icd.json";
    const auto layerDir = selectedSdkDir / "share" / "vulkan" / "explicit_layer.d";
    const auto sdkPath  = selectedSdkDir.string();
    const auto libPath  = (selectedSdkDir / "lib").string();

    setenv("VULKAN_SDK", sdkPath.c_str(), 0);
    setenv("DYLD_LIBRARY_PATH", libPath.c_str(), 0);
    setenv("VK_ICD_FILENAMES", icdJson.string().c_str(), 0);
    if (std::filesystem::is_directory(layerDir)) {
        setenv("VK_LAYER_PATH", layerDir.string().c_str(), 0);
    }
#endif
}

} // namespace ya
