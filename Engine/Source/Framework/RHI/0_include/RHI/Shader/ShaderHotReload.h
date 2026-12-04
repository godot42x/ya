#pragma once

#include "RHI/Shader.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace ya
{

/// Turns edited shader files into recompiled modules.
///
/// It watches a directory the CALLER names -- the service has no opinion about where shaders live --
/// and recompiles only the descriptions whose files changed. It keeps no register of pipelines: a
/// pipeline learns about the new module from ShaderStorage::generation() on its next frame, so an
/// edit reaches the screen without anyone telling each pipeline to rebuild.
///
/// One poll() is one frame of work, and belongs to the thread that owns the device: recompiling is
/// CPU work, but the rebuild it causes touches GL.
///
/// One service owns its directory: the watcher has no notion of who registered a file, so sharing a
/// directory between two services would handle every edit twice and let either teardown remove the
/// other's watches. The service is safe to destroy at any time -- the storage finalises the detach
/// and waits for a notification already in flight (ShaderStorage::setLoadObserver).
///
/// An edit that lands before a description's first load needs no retry here: that load reads the
/// file as it is now, and the module cache is keyed by the source text, so it compiles the edit.
/// (GLShaderHotReloadTest.FirstLoadAfterAnEditCompilesTheNewText pins this.)
struct YA_RHI_API ShaderHotReload
{
    /// \param storage    the shader service whose modules it recompiles
    /// \param shaderRoot where a description's files resolve from, and the directory watched
    /// \param extension  the file extension to watch, dot included
    ShaderHotReload(std::shared_ptr<ShaderStorage> storage, std::string shaderRoot, std::string extension = ".slang");
    ~ShaderHotReload();

    ShaderHotReload(const ShaderHotReload&)            = delete;
    ShaderHotReload& operator=(const ShaderHotReload&) = delete;

    /// Recompiles whatever changed since the last call. A file that does not compile keeps its
    /// previous module, so a broken edit leaves the last good program on screen.
    void poll();

    /// The descriptions this service would recompile: the ones the storage has loaded.
    [[nodiscard]] std::size_t trackedCount() const;

    /// How many times a module was successfully recompiled.
    [[nodiscard]] uint64_t reloadCount() const { return _reloadCount.load(std::memory_order_relaxed); }

    /// Stops serving before the device this service feeds goes away. Idempotent; the destructor
    /// calls it. A host that tears the render backend down must call this first: a callback that
    /// lands afterwards would recompile against a dead device (see RenderRuntime::shutdown).
    void shutdown();

  private:
    struct FTracked
    {
        ShaderDesc               desc;
        std::vector<std::string> files;
    };

    /// Registers one loaded description: its cache key and the files it reads.
    void track(const ShaderDesc& desc);
    /// The files a description reads, resolved the way the processor resolves them.
    [[nodiscard]] std::vector<std::string> filesOf(const ShaderDesc& desc) const;
    void                                   onFileChanged(const std::string& path);

    std::shared_ptr<ShaderStorage>            _storage;
    std::string                               _root;
    mutable std::mutex                        _mutex;
    std::unordered_map<std::string, FTracked> _tracked;
    std::atomic<uint64_t>                     _reloadCount{0};
    std::atomic<bool>                         _shutdown{false};
};

} // namespace ya
