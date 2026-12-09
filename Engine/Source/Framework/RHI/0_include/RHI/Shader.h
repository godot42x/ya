#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>

#include "RHI/Render.h"


#include "Core/Log.h"

#include "Core/Profiling/Instrumentor.h"
#include "reflects-core/enum.h"
#include <spirv_cross/spirv_cross.hpp>
#include <utility>



namespace std
{


// Add formatter specialization for spirv_cross::SPIRType
template <>
struct formatter<spirv_cross::SPIRType> : formatter<std::string>
{
    auto format(const spirv_cross::SPIRType& type, std::format_context& ctx) const
    {
        return std::format_to(ctx.out(),
                              "[ SPIRType: {}, vecsize: {}, columns: {}, array size: {} ]",
                              static_cast<int>(type.basetype),
                              type.vecsize,
                              type.columns,
                              type.array.size());
    }
};
} // namespace std


namespace ya
{

namespace ShaderReflection
{
enum class DataType
{
    Unknown,
    Bool,
    Int,
    UInt,
    Float,
    Vec2,
    Vec3,
    Vec4,
    Mat3,
    Mat4,
    Sampler2D,
    SamplerCube,
    Sampler3D,
    ENUM_MAX,
};

inline const std::string &toString(DataType value)
{
    auto *enumInfo = EnumRegistry::instance().getEnum(::ya::type_index_v<DataType>);
    YA_CORE_ASSERT(enumInfo != nullptr, "ShaderReflection::DataType enum is not registered");
    return enumInfo->valueToName.at(static_cast<int64_t>(value));
}

struct StageIOData
{
    std::string name;
    DataType     type;
    uint32_t     location;
    uint32_t     offset;
    uint32_t     size;
    uint32_t     vecsize  = 0;  // from SPIRType
    uint32_t     basetype = 0;  // from SPIRType
    uint32_t     bitwidth = 0;  // from SPIRType
};

struct UniformBufferMember
{
    std::string name;
    DataType    type;
    uint32_t    offset;
    uint32_t    size;
};

struct UniformBuffer
{
    std::string                      name;
    uint32_t                         set;
    uint32_t                         binding;
    uint32_t                         size;
    std::vector<UniformBufferMember> members;
};

struct PushConstantBuffer
{
    std::string name;
    uint32_t    size = 0; // Declared struct size in bytes
};

struct Resource
{
    std::string name;
    uint32_t    binding   = 0;
    uint32_t    set       = 0;
    DataType    type      = DataType::Unknown;
    uint32_t    arraySize = 1; // 1 for non-array, >1 for array (e.g. samplerCube[MAX_POINT_LIGHTS])
};

struct ShaderResources
{
    EShaderStage::T            stage;
    std::vector<StageIOData>   inputs;
    std::vector<StageIOData>   outputs;
    std::vector<UniformBuffer> uniformBuffers;
    std::vector<Resource>      sampledImages;
    std::vector<PushConstantBuffer> pushConstantBuffers;

    // Original SPIRV-Cross resources
    spirv_cross::ShaderResources spirvResources;
};

/// Result of merging reflection data from multiple shader stages.
struct MergedResources
{
    /// Push constant ranges (stageFlags merged across stages).
    std::vector<PushConstantRange>                pushConstants;
    /// Descriptor set layouts built from all stages, ordered by set index.
    std::vector<DescriptorSetLayoutDesc>          descriptorSetLayouts;
    /// Vertex attributes extracted from the vertex stage.
    std::vector<StageIOData>                      vertexInputs;
};

/// Merge reflection data from multiple shader stages into a single
/// pipeline-layout description.  Each element in `stageResources` must
/// carry a distinct `stage` value.
YA_RHI_API MergedResources merge(const std::vector<ShaderResources>& stageResources);

/// Reflect SPIR-V binary into ShaderResources using SPIRV-Cross.
/// This is the shared implementation used by all processor backends.
YA_RHI_API ShaderResources reflectSpirvCross(EShaderStage::T stage, const std::vector<uint32_t>& spirvData, std::string_view debugName = {});

// Utility functions for shader reflection
YA_RHI_API DataType SpirType2DataType(const spirv_cross::SPIRType& type);
YA_RHI_API uint32_t getDataTypeSize(DataType type);
} // namespace ShaderReflection

struct YA_RHI_API SPIRVHelper
{
    static uint32_t getVertexAlignedOffset(uint32_t current_offset, const spirv_cross::SPIRType& type);
    static uint32_t getSpirvTypeSize(const spirv_cross::SPIRType& type);
};



struct Shader
{
    std::string           m_Name{};
    std::filesystem::path m_FilePath;
};

enum class EShaderProcessMode
{
    UseCache,
    ForceRecompile,
};

struct ShaderDiskCacheHeader
{
    static constexpr uint32_t MAGIC   = 0x59415343; // YASC
    static constexpr uint32_t VERSION = 1;

    uint32_t magic      = MAGIC;
    uint32_t version    = VERSION;
    uint64_t sourceHash = 0;
    uint32_t stageCount = 0;
};

struct ShaderDiskCacheStageHeader
{
    uint32_t stage     = 0;
    uint32_t wordCount = 0;
};

struct IShaderProcessor
{
    friend class ShaderProcessorFactory;
    using stdpath = std::filesystem::path;

  protected:

    stdpath     shaderStoragePath       = "Engine/Shader/";
    stdpath     intermediateStoragePath = "Intermediate/Shader/";
    std::string cachedFileSuffix;

  public:
    std::string           curFileName;
    std::filesystem::path curFilePath;

  public:
    using ir_t          = uint32_t;
    using spirv_ir_t    = std::vector<ir_t>;
    using stage2spirv_t = std::unordered_map<EShaderStage::T, spirv_ir_t>;


  protected:
    // ShaderScriptProcessor() {}
  public:
    virtual ~IShaderProcessor() = default;

  public:

    virtual std::optional<stage2spirv_t>                    process(const ShaderDesc& ci, EShaderProcessMode mode = EShaderProcessMode::UseCache) = 0;
    [[nodiscard]] virtual ShaderReflection::ShaderResources reflect(EShaderStage::T stage, const std::vector<ir_t>& spirvData)                      = 0;
};

// ============================================================
// SlangProcessor: compiles .slang source files to SPIR-V via
// the Slang runtime API, and reflects shader resources using
// SPIRV-Cross.
// ============================================================
// MARK: Slang
struct YA_RHI_API SlangProcessor : public IShaderProcessor
{
    friend class ShaderProcessorFactory;

  public:
    std::optional<stage2spirv_t>      process(const ShaderDesc& ci, EShaderProcessMode mode = EShaderProcessMode::UseCache) override;
    ShaderReflection::ShaderResources reflect(EShaderStage::T stage, const std::vector<ir_t>& spirvData) override;

  private:
    // Compile a single .slang source file + entry point to SPIR-V.
    // `source`    – full source text (read from VFS)
    // `filePath`  – path used for error messages and #include resolution
    // `entryName` – entry point function name (e.g. "vertMain")
    // `stage`     – shader stage
    // `defines`   – preprocessor macro definitions
    // `outSpv`    – output SPIR-V words
    bool compileToSpv(std::string_view source,
                      std::string_view filePath,
                      std::string_view entryName,
                      EShaderStage::T  stage,
                      const std::vector<std::string>& defines,
                      std::vector<ir_t>&              outSpv);
};


// ============================================================
// CacheOnlyProcessor: serves modules from the on-disk cache and
// nothing else. A packaged run ships the cache (and its manifest)
// instead of the compiler, so presenting a frame does not require
// linking Slang.
// ============================================================
struct YA_RHI_API CacheOnlyProcessor : public IShaderProcessor
{
    friend class ShaderProcessorFactory;

  public:
    /// `cacheRoot` is the directory the cache lives under (the processor appends `Slang/`).
    explicit CacheOnlyProcessor(std::filesystem::path cacheRoot = {});

    /// Manifest lines are `cacheKey<TAB>sourceHash` (hex). The writer is the offline precompile
    /// step; a reader never invents a hash, because a wrong hash would serve a module built from
    /// different sources.
    bool loadManifest(std::string_view manifestText);

    std::optional<stage2spirv_t>      process(const ShaderDesc& ci, EShaderProcessMode mode = EShaderProcessMode::UseCache) override;
    ShaderReflection::ShaderResources reflect(EShaderStage::T stage, const std::vector<ir_t>& spirvData) override;

  private:
    std::unordered_map<std::string, uint64_t> _sourceHashes;
};

struct YA_RHI_API ShaderStorage
{
    // Not copyable: the preload thread and shader cache are not shareable. Naming the
    // deletion stops MSVC from instantiating a copy that could never compile.
    ShaderStorage(const ShaderStorage&) = delete;
    ShaderStorage& operator=(const ShaderStorage&) = delete;

    using stage2spirv_t = IShaderProcessor::stage2spirv_t;
    using cache_value_t = std::shared_ptr<stage2spirv_t>;
    /// Called once per successfully loaded description, on the thread that loaded it. It is how a
    /// hot-reload service learns which descriptions exist -- from the one door a description becomes
    /// SPIR-V -- instead of re-deriving them from the pipelines it cannot see.
    using load_observer_t = std::function<void(const ShaderDesc&)>;

    std::shared_ptr<IShaderProcessor>               _processor;
    std::unordered_map<std::string, cache_value_t>  _shaderCache;
    mutable std::mutex                              _cacheMutex;
    std::unique_ptr<std::thread>                    _preloadThread;
    load_observer_t                                 _loadObserver;
    // Bumped whenever a module is stored, replaced or removed, so a consumer that built something
    // from a module can ask "is what I built from still what is here?" for one atomic load.
    std::atomic<uint64_t>                           _generation{0};

    ShaderStorage(std::shared_ptr<IShaderProcessor> processor)
        : _processor(std::move(processor)) {}

    /// The single processor behind this storage. Shader sources are Slang only;
    /// the GLSL/shaderc backend was retired, so there is no per-ShaderDesc
    /// backend selection any more.
    [[nodiscard]] std::shared_ptr<IShaderProcessor> getProcessor() const { return _processor; }

    [[nodiscard]] std::shared_ptr<const stage2spirv_t> getCache(const std::string& key) const
    {
        std::lock_guard lock(_cacheMutex);
        auto it = _shaderCache.find(key);
        if (it == _shaderCache.end()) {
            YA_CORE_WARN("Shader not found in cache: {}", key);
            return {};
        }
        return it->second;
    }

    void removeCache(const std::string& key)
    {
        std::lock_guard lock(_cacheMutex);
        auto it = _shaderCache.find(key);
        if (it != _shaderCache.end()) {
            _shaderCache.erase(it);
            _generation.fetch_add(1, std::memory_order_relaxed);
            YA_CORE_INFO("Removed shader from cache: {}", key);
        }
    }

    /// The number of times a module in this cache was stored, replaced or removed. A cheap staleness
    /// probe: equal to the number a consumer built under means nothing it built from has moved.
    [[nodiscard]] uint64_t generation() const { return _generation.load(std::memory_order_relaxed); }

    /// Registers the observer notified once per successfully loaded description. Passing an empty
    /// function detaches it, and that detach is final: the notification runs under the cache lock
    /// and clearing the observer takes the same lock, so a description is never handed to an
    /// observer after setLoadObserver({}) returns -- an in-flight notification finishes first. That
    /// is what lets a consumer (a hot-reload service) be destroyed while a preload thread is still
    /// loading.
    void setLoadObserver(load_observer_t observer)
    {
        std::lock_guard lock(_cacheMutex);
        _loadObserver = std::move(observer);
    }

    [[nodiscard]] std::shared_ptr<const stage2spirv_t> load(const ShaderDesc& ci, EShaderProcessMode mode = EShaderProcessMode::UseCache)
    {
        const auto cacheKey = ci.cacheKey();
        YA_CORE_ASSERT(!cacheKey.empty(), "Shader cache key is empty");

        if (mode == EShaderProcessMode::UseCache) {
            cache_value_t cached;
            {
                std::lock_guard lock(_cacheMutex);
                auto it = _shaderCache.find(cacheKey);
                if (it != _shaderCache.end()) {
                    cached = it->second;
                }
            }
            if (cached != nullptr) {
                // A second caller for a description that is already loaded still has to be
                // registered with the observer: it may be the first one that builds a pipeline
                // from it.
                notifyLoaded(ci);
                return cached;
            }
        }

        YA_PROFILE_SCOPE_LOG(std::format("ShaderStorage::load {}", cacheKey).c_str());
        auto opt = _processor->process(ci, mode);
        if (!opt.has_value()) {
            throw std::runtime_error(std::format("Failed to process shader: {}", cacheKey));
        }

        auto compiled = std::make_shared<stage2spirv_t>(std::move(*opt));
        {
            std::lock_guard lock(_cacheMutex);
            _shaderCache[cacheKey] = compiled;
            _generation.fetch_add(1, std::memory_order_relaxed);
        }
        notifyLoaded(ci);
        return compiled;
    }

    [[nodiscard]] std::shared_ptr<const stage2spirv_t> reload(const ShaderDesc& ci)
    {
        return load(ci, EShaderProcessMode::ForceRecompile);
    }

    /// Single entry point for the render layer: loads from cache or recompiles.
    /// Encapsulates all cache-check / reload logic so callers don't need to manage it.
    [[nodiscard]] std::shared_ptr<const stage2spirv_t> getOrLoad(const ShaderDesc& ci, bool forceReload = false)
    {
        return load(ci, forceReload ? EShaderProcessMode::ForceRecompile : EShaderProcessMode::UseCache);
    }

    void validate(const ShaderDesc& ci)
    {
        const auto cacheKey = ci.cacheKey();
        YA_CORE_ASSERT(!cacheKey.empty(), "Shader cache key is empty");

        YA_PROFILE_SCOPE_LOG(std::format("ShaderStorage::validate {}", cacheKey).c_str());
        auto opt = _processor->process(ci, EShaderProcessMode::ForceRecompile);
        if (!opt.has_value()) {
            throw std::runtime_error(std::format("Failed to process shader: {}", cacheKey));
        }
    }

    /// Launch a background thread that loads all given shaders.
    /// Call waitForPreload() before any code that depends on the results.
    void preloadAsync(std::vector<ShaderDesc> shaders);

    /// Block until the background preload thread completes.
    void waitForPreload();

  private:
    /// Hands a description to the observer under the cache lock, which is what makes detaching
    /// memory-safe: setLoadObserver({}) waits for a notification already running and no later one
    /// can start. An observer therefore must not call back into this storage -- none does: the
    /// notification body only records what was loaded.
    void notifyLoaded(const ShaderDesc& ci) const
    {
        std::lock_guard lock(_cacheMutex);
        if (_loadObserver) {
            _loadObserver(ci);
        }
    }
};


class ShaderProcessorFactory
{
  public:
    using Self = ShaderProcessorFactory;

    std::string cachedStoragePath;
    std::string shaderStoragePath;

    /// A packaged run injects the processor that reads the shipped cache; without this seam the
    /// only processor a build can have is the one that links the compiler.
    using processor_factory_t = std::function<std::shared_ptr<IShaderProcessor>()>;
    processor_factory_t processorFactory;

    Self& withCachedStoragePath(std::string_view dirPath)
    {
        cachedStoragePath = dirPath;
        return *this;
    }

    Self& withShaderStoragePath(std::string_view dirPath)
    {
        shaderStoragePath = dirPath;
        return *this;
    }

    Self& withProcessorFactory(processor_factory_t factory)
    {
        processorFactory = std::move(factory);
        return *this;
    }

    /// Construct the engine's shader processor. Slang is the default; an injected factory
    /// replaces it (the packaged cache-only run does exactly that).
    std::shared_ptr<IShaderProcessor> FactoryNew()
    {
        auto processor = processorFactory ? processorFactory() : std::make_shared<SlangProcessor>();
        if (processor) {
            processor->shaderStoragePath       = shaderStoragePath;
            processor->intermediateStoragePath = cachedStoragePath;
        }
        return processor;
    }
};

} // namespace ya

YA_REFLECT_ENUM_BEGIN(ya::ShaderReflection::DataType)
YA_REFLECT_ENUM_VALUE(Unknown)
YA_REFLECT_ENUM_VALUE(Bool)
YA_REFLECT_ENUM_VALUE(Int)
YA_REFLECT_ENUM_VALUE(UInt)
YA_REFLECT_ENUM_VALUE(Float)
YA_REFLECT_ENUM_VALUE(Vec2)
YA_REFLECT_ENUM_VALUE(Vec3)
YA_REFLECT_ENUM_VALUE(Vec4)
YA_REFLECT_ENUM_VALUE(Mat3)
YA_REFLECT_ENUM_VALUE(Mat4)
YA_REFLECT_ENUM_VALUE(Sampler2D)
YA_REFLECT_ENUM_VALUE(SamplerCube)
YA_REFLECT_ENUM_VALUE(Sampler3D)
YA_REFLECT_ENUM_END()
