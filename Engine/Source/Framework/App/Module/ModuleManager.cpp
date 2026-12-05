#include "App/Module/ModuleManager.h"

#include "Core/Os/Os.h"

#include <algorithm>
#include <format>
#include <unordered_set>

namespace ya
{

struct ModuleManager::Context final : FModuleContext
{
    const ModuleManager& manager;

    explicit Context(const ModuleManager& manager) : manager(manager) {}

    void* queryInterface(std::string_view moduleName, FInterfaceId interfaceId) const override
    {
        return manager.queryInterface(moduleName, interfaceId);
    }
};

struct ModuleManager::LoadedModule
{
    Os::SharedLibrary           handle;
    const FYaModuleApi*         api    = nullptr;
    IModule*                    instance = nullptr;
    std::unique_ptr<Context>    context;
    uint32_t                    reflectionModule = 0;
};

ModuleManager::ModuleManager() = default;

void ModuleManager::setReflectionBridge(FReflectionModuleBridge bridge)
{
    _bridge = bridge;
}

ModuleManager::~ModuleManager()
{
    stopAll();
    unloadAll();
}

bool ModuleManager::fail(std::string message)
{
    _lastError = std::move(message);
    return false;
}

bool ModuleManager::addManifest(const std::filesystem::path& path)
{
    try {
        return addManifest(FModuleManifest::load(path));
    }
    catch (const std::exception& exception) {
        return fail(exception.what());
    }
}

bool ModuleManager::addManifest(FModuleManifest manifest)
{
    if (_manifests.contains(manifest.name)) {
        return fail("Duplicate module manifest: " + manifest.name);
    }
    _manifests.emplace(manifest.name, std::move(manifest));
    return true;
}

bool ModuleManager::visit(const std::string& name,
                          std::unordered_map<std::string, uint8_t>& states,
                          std::vector<std::string>& stack)
{
    const auto manifestIt = _manifests.find(name);
    if (manifestIt == _manifests.end()) {
        return fail("Required module is not registered: " + name);
    }

    if (states[name] == 2) {
        return true;
    }
    if (states[name] == 1) {
        auto cycleBegin = std::find(stack.begin(), stack.end(), name);
        std::string cycle;
        for (auto it = cycleBegin; it != stack.end(); ++it) {
            cycle += (cycle.empty() ? "" : " -> ") + *it;
        }
        cycle += " -> " + name;
        return fail("Module dependency cycle: " + cycle);
    }

    states[name] = 1;
    stack.push_back(name);
    const auto& manifest = manifestIt->second;
    for (const auto& dependency : manifest.dependencies) {
        const auto dependencyIt = _manifests.find(dependency.name);
        if (dependencyIt == _manifests.end()) {
            if (dependency.required) {
                return fail("Module " + name + " requires missing module " + dependency.name);
            }
            continue;
        }
        if (manifest.kind != EModuleKind::Editor && dependencyIt->second.kind == EModuleKind::Editor) {
            return fail("Non-editor module " + name + " cannot depend on editor module " + dependency.name);
        }
        if (!visit(dependency.name, states, stack)) {
            return false;
        }
    }
    stack.pop_back();
    states[name] = 2;
    _resolvedOrder.push_back(name);
    return true;
}

bool ModuleManager::resolve(const std::vector<std::string>& roots)
{
    _lastError.clear();
    _resolvedOrder.clear();
    std::unordered_map<std::string, uint8_t> states;
    std::vector<std::string>                 stack;
    for (const auto& root : roots) {
        if (!visit(root, states, stack)) {
            _resolvedOrder.clear();
            return false;
        }
    }
    return true;
}

std::filesystem::path ModuleManager::resolveBinaryPath(const FModuleManifest& manifest) const
{
    auto makePlatformPath = [](std::filesystem::path path) {
        if (path.has_extension()) {
            return path;
        }
#if defined(_WIN32)
        path += ".dll";
#elif defined(__APPLE__)
        path = path.parent_path() / ("lib" + path.filename().string() + ".dylib");
#else
        path = path.parent_path() / ("lib" + path.filename().string() + ".so");
#endif
        return path;
    };

    const auto binary = makePlatformPath(manifest.binary);
    const auto besideManifest = manifest.sourcePath.parent_path() / binary;
    if (std::filesystem::exists(besideManifest)) {
        return besideManifest;
    }
    const auto manifestBinaries = manifest.sourcePath.parent_path() / "Binaries" / binary.filename();
    if (std::filesystem::exists(manifestBinaries)) {
        return manifestBinaries;
    }
    if (const auto executableRoot = Os::executableBasePath(); !executableRoot.empty()) {
        const auto besideExecutable = executableRoot / binary;
        if (std::filesystem::exists(besideExecutable)) {
            return besideExecutable;
        }
        const auto engineBinariesPath = executableRoot / "Engine" / "Binaries" / binary.filename();
        if (std::filesystem::exists(engineBinariesPath)) {
            return engineBinariesPath;
        }
        const auto legacyBinariesPath = executableRoot / "Binaries" / binary.filename();
        if (std::filesystem::exists(legacyBinariesPath)) {
            return legacyBinariesPath;
        }
        if (auto relativeManifest = std::filesystem::relative(manifest.sourcePath.parent_path(), executableRoot);
            !relativeManifest.empty() && relativeManifest.generic_string().front() != '.') {
            const auto topLevel = *relativeManifest.begin();
            const auto packagedProjectBinary = executableRoot / topLevel / "Binaries" / binary.filename();
            if (std::filesystem::exists(packagedProjectBinary)) {
                return packagedProjectBinary;
            }
        }
        const auto modulesPath = executableRoot / "Modules" / binary.filename();
        if (std::filesystem::exists(modulesPath)) {
            return modulesPath;
        }
    }
    return manifestBinaries;
}

bool ModuleManager::loadAll()
{
    for (const auto& name : _resolvedOrder) {
        const auto& manifest  = _manifests.at(name);
        const auto  binaryPath = resolveBinaryPath(manifest);
        uint32_t    moduleId   = 0;
        if (_bridge.allocate && _bridge.bind) {
            moduleId = _bridge.allocate();
            _bridge.bind(moduleId);
        }
        auto releaseModule = [&](bool bKeep) {
            if (_bridge.unbind) {
                _bridge.unbind();
            }
            if (!bKeep && moduleId != 0 && _bridge.unregister) {
                _bridge.unregister(moduleId);
            }
        };
        Os::SharedLibrary handle = Os::loadLibrary(binaryPath);
        if (!handle.isValid()) {
            releaseModule(false);
            unloadAll();
            return fail(std::format("Failed to load module {} from {}: {}", name, binaryPath.string(), Os::lastError()));
        }

        auto getApi = reinterpret_cast<FGetModuleApi>(Os::loadSymbol(handle, "yaGetModuleApi"));
        if (!getApi) {
            releaseModule(false);
            unloadAll();
            return fail("Module " + name + " does not export yaGetModuleApi");
        }
        const FYaModuleApi* api = getApi(YA_MODULE_ABI_VERSION);
        if (!api || api->structSize < sizeof(FYaModuleApi) || api->abiVersion != YA_MODULE_ABI_VERSION ||
            !api->toolchain || std::string_view(api->toolchain) != YA_MODULE_TOOLCHAIN ||
            !api->architecture || std::string_view(api->architecture) != YA_MODULE_ARCHITECTURE ||
            !api->buildMode || std::string_view(api->buildMode) != YA_MODULE_BUILD_MODE ||
            api->buildFingerprint != YA_MODULE_BUILD_FINGERPRINT ||
            !api->name || manifest.name != api->name || manifest.kind != api->kind ||
            !api->createModule || !api->destroyModule) {
            releaseModule(false);
            unloadAll();
            return fail("Module ABI or manifest mismatch: " + name);
        }

        auto loaded     = std::make_unique<LoadedModule>();
        loaded->handle  = handle;
        loaded->api     = api;
        loaded->instance = api->createModule();
        loaded->context = std::make_unique<Context>(*this);
        if (!loaded->instance || !loaded->instance->onLoad(*loaded->context)) {
            if (loaded->instance) {
                loaded->api->destroyModule(loaded->instance);
            }
            releaseModule(false);
            unloadAll();
            return fail("Module onLoad failed: " + name);
        }
        loaded->reflectionModule = moduleId;
        releaseModule(true);
        _loaded.emplace(name, std::move(loaded));
    }
    return true;
}

bool ModuleManager::startAll(const FEngineContext& context)
{
    for (const auto& name : _resolvedOrder) {
        if (!_loaded.at(name)->instance->onStart(context)) {
            stopAll();
            return fail("Module onStart failed: " + name);
        }
    }
    _started = true;
    return true;
}

void ModuleManager::stopAll()
{
    if (!_started) {
        return;
    }
    for (auto it = _resolvedOrder.rbegin(); it != _resolvedOrder.rend(); ++it) {
        if (const auto loaded = _loaded.find(*it); loaded != _loaded.end()) {
            loaded->second->instance->onStop();
        }
    }
    _started = false;
}

void ModuleManager::unloadAll()
{
    stopAll();
    for (auto it = _resolvedOrder.rbegin(); it != _resolvedOrder.rend(); ++it) {
        const auto loadedIt = _loaded.find(*it);
        if (loadedIt == _loaded.end()) {
            continue;
        }
        auto& loaded = *loadedIt->second;
        loaded.instance->onUnload();
        if (loaded.reflectionModule != 0 && _bridge.unregister) {
            _bridge.unregister(loaded.reflectionModule);
        }
        loaded.api->destroyModule(loaded.instance);
        // ponytail: keep module images resident until process exit. Reflection records
        // for this module are dropped above, while the image is still mapped.
        _loaded.erase(loadedIt);
    }
}

std::vector<IModule*> ModuleManager::getLoadedModules() const
{
    std::vector<IModule*> modules;
    modules.reserve(_resolvedOrder.size());
    for (const auto& name : _resolvedOrder) {
        if (const auto loaded = _loaded.find(name); loaded != _loaded.end()) {
            modules.push_back(loaded->second->instance);
        }
    }
    return modules;
}

void* ModuleManager::queryInterface(std::string_view moduleName, FInterfaceId interfaceId) const
{
    const auto it = _loaded.find(std::string(moduleName));
    return it == _loaded.end() ? nullptr : it->second->instance->queryInterface(interfaceId);
}

std::vector<void*> ModuleManager::queryInterfaces(FInterfaceId interfaceId) const
{
    std::vector<void*> interfaces;
    for (const auto& name : _resolvedOrder) {
        if (const auto loaded = _loaded.find(name); loaded != _loaded.end()) {
            if (void* interfacePtr = loaded->second->instance->queryInterface(interfaceId)) {
                interfaces.push_back(interfacePtr);
            }
        }
    }
    return interfaces;
}

} // namespace ya
