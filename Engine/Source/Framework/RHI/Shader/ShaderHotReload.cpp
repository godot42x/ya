#include "RHI/Shader/ShaderHotReload.h"

#include "Core/Log.h"
#include "Core/System/FileWatcher.h"
#include "RHI/Shader/ShaderInternal.h"

#include <algorithm>
#include <filesystem>
#include <utility>

namespace ya
{

ShaderHotReload::ShaderHotReload(std::shared_ptr<ShaderStorage> storage, std::string shaderRoot, std::string extension)
    : _storage(std::move(storage)), _root(std::move(shaderRoot))
{
    if (_storage == nullptr) {
        YA_CORE_ERROR("Shader hot reload: no shader storage, so nothing can be recompiled");
        return;
    }

    FileWatcher::init();
    FileWatcher* watcher = FileWatcher::get();
    if (watcher == nullptr) {
        YA_CORE_ERROR("Shader hot reload: no file watcher, so edits to '{}' will not be seen", _root);
        return;
    }

    // The scan that registers the files happens here: a shader that appears under this directory
    // later is only watched once the service is recreated. Shader trees are static at startup, and
    // the edit path -- rewriting a file that already exists -- is what this serves.
    watcher->watchDirectory(_root, extension, [this](const FileWatcher::FileEvent& event)
                            {
        if (event.type == FileWatcher::ChangeType::Modified) {
            onFileChanged(event.path);
        } });

    // The storage is the one door a description becomes SPIR-V, so it is also the one place a
    // hot-reload service can learn which descriptions exist without keeping a register of pipelines.
    _storage->setLoadObserver([this](const ShaderDesc& desc)
                              { track(desc); });
}

ShaderHotReload::~ShaderHotReload()
{
    shutdown();
}

void ShaderHotReload::shutdown()
{
    if (_shutdown.exchange(true)) {
        return;
    }
    if (_storage != nullptr) {
        // Detaching is final and waits for a notification that is already running, so a preload
        // thread on the far side of this call cannot reach a destroyed service (see
        // ShaderStorage::setLoadObserver).
        _storage->setLoadObserver({});
    }
    if (FileWatcher* watcher = FileWatcher::get(); watcher != nullptr) {
        // The watcher itself is a process-wide service that the frame loop drives; only this
        // service's registration goes away with it.
        //
        // Note what unwatchDirectory means: it drops EVERY registered file under the prefix. The
        // watcher keeps no owner for a registration, so two services watching one directory would
        // not share it -- the second watchDirectory would register a second callback per file (each
        // edit then handled twice), and either service's teardown would remove the other's watches.
        // One owner per directory is the current arrangement; Lua watches script directories and
        // this watches the shader tree, so they do not overlap. Sharing a directory would need the
        // watcher to count owners.
        watcher->unwatchDirectory(_root);
    }
    {
        std::lock_guard lock(_mutex);
        _tracked.clear();
    }
}

void ShaderHotReload::poll()
{
    if (_shutdown.load(std::memory_order_relaxed)) {
        return;
    }
    if (FileWatcher* watcher = FileWatcher::get(); watcher != nullptr) {
        // Polling here is what makes this service work on a host that does not poll the watcher
        // itself (a test, a tool). A host that does poll it as well costs one extra stat per
        // watched file: the watcher advances a file's timestamp before it calls back, so the
        // second poll in the same frame sees no change.
        watcher->poll();
    }
}

std::size_t ShaderHotReload::trackedCount() const
{
    std::lock_guard lock(_mutex);
    return _tracked.size();
}

std::vector<std::string> ShaderHotReload::filesOf(const ShaderDesc& desc) const
{
    const auto resolve = [this](const std::string& name, bool bAppendExtension) -> std::string
    {
        std::string file = name;
        if (bAppendExtension && !file.ends_with(".slang")) {
            file += ".slang";
        }
        std::filesystem::path path(file);
        if (path.is_relative()) {
            // The same rule the processor uses: a relative name resolves from the shader root.
            path = std::filesystem::path(_root) / path;
        }
        return path.generic_string();
    };

    std::vector<std::string> files;
    if (desc.sourceMode == ShaderDesc::ESourceMode::StageFiles) {
        files.reserve(desc.stageFiles.size());
        for (const ShaderDesc::StageFile& stage : desc.stageFiles) {
            files.push_back(resolve(stage.file, false));
        }
        return files;
    }
    if (!desc.shaderName.empty()) {
        files.push_back(resolve(desc.shaderName, true));
    }
    return files;
}

void ShaderHotReload::track(const ShaderDesc& desc)
{
    const std::string key = desc.cacheKey();
    if (key.empty()) {
        return;
    }
    std::vector<std::string> files = filesOf(desc);

    std::lock_guard lock(_mutex);
    if (_tracked.contains(key)) {
        return;
    }
    for (const std::string& file : files) {
        // The loader's own door, so this diagnostic cannot disagree with what the processor would
        // read: the same question, asked the same way.
        if (!shader_internal::shaderPathExists(file)) {
            // A name that resolves to nothing is the one way this service can be silently useless:
            // the watched root and the loader's shader root disagree. Say so once per description.
            YA_CORE_WARN("Shader hot reload: '{}' reads '{}', which is not on disk; the watched root ('{}') may not be "
                         "the loader's shader root",
                         key,
                         file,
                         _root);
        }
    }
    _tracked.emplace(key, FTracked{.desc = desc, .files = std::move(files)});
}

void ShaderHotReload::onFileChanged(const std::string& path)
{
    if (_shutdown.load(std::memory_order_relaxed))
    {
        return;
    }
    std::vector<ShaderDesc> descriptions;
    {
        std::lock_guard lock(_mutex);
        for (const auto& [key, tracked] : _tracked) {
            if (std::find(tracked.files.begin(), tracked.files.end(), path) != tracked.files.end()) {
                descriptions.push_back(tracked.desc);
            }
        }
    }

    for (const ShaderDesc& desc : descriptions) {
        try {
            _storage->reload(desc);
        }
        catch (const std::exception& error) {
            // The previous module stays in the cache, so the frame keeps the last program that did
            // compile: an edit in progress must not take the picture down with it.
            YA_CORE_ERROR("Shader hot reload: '{}' did not compile, the previous module stays in use: {}",
                          desc.cacheKey(),
                          error.what());
            continue;
        }
        _reloadCount.fetch_add(1, std::memory_order_relaxed);
        YA_CORE_INFO("Shader hot reload: recompiled '{}'", desc.cacheKey());
    }
}

} // namespace ya
