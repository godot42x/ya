#pragma once

#include "Core/Base.h"
#include "Core/Common/Types.h"
#include "Core/Common/SamplerEnums.h"


#include "RHI/Core/GpuMemoryClass.h"
#include "RHI/Core/Handle.h"
#include "reflects-core/enum.h"

#include <glm/glm.hpp>
#include <entt/entt.hpp>
#include <memory>
#include <type_traits>

// Single source of truth: MAX_POINT_LIGHTS lives in Engine/Config/Engine.jsonc
// shader.defines. The code generator emits it to
// ya::slang_types::Common::Limits::MAX_POINT_LIGHTS via Engine/Shader/Slang/Common/Limits.slang.
#include "Common.Limits.slang.h"

#ifndef YA_RHI_BACKEND_API
#define YA_RHI_BACKEND_API
#endif

namespace ya
{

struct INativeWindow;
struct INativePresentationSurface;

/// Capacity upper bound of every per-frame ring: UBOs and descriptor sets that
/// change per-frame are allocated in arrays of this size. Shared by the 2D
/// batch renderer and the 3D render stages. It bounds nothing at runtime --
/// `kFramesInFlight` is the ring size; this only promises the tables are big
/// enough for any ring this build can configure.
constexpr uint32_t MAX_FLIGHTS_IN_FLIGHT = 2;

/// How many frames the device actually keeps in flight: the ONE ring-size
/// source for the whole engine. Every per-frame ring derives its size or its
/// slot from this (via `IRender::framesInFlight()` / the device frame ordinal):
/// the device's frame fences and GPU-timing ring, each presentation surface's
/// acquire ring (image-available semaphores), and the Render3D flight slot
/// (`resolveFlightIndex`). One means "beginning frame N waits frame N-1's work
/// on that surface"; it also bounds which slot of any per-frame ring a
/// recording may use, which is why `MAX_FLIGHTS_IN_FLIGHT` tables in
/// production only ever touch slot 0.
///
/// This is NOT the swapchain image count and NOT a per-window quantity: it is
/// the device's CPU/GPU-overlap depth, shared by every window. Swapchain image
/// counts are negotiated with the presentation engine per surface and index
/// images, not frames. Raising this is the overlap decision, not a rename: it
/// must raise every ring above together and verify that the higher slots
/// really rotate (see `.agents/plan/render-view-family/temporal_semantics.md` M4).
constexpr uint32_t kFramesInFlight = 2;

static_assert(kFramesInFlight <= MAX_FLIGHTS_IN_FLIGHT,
              "the device ring must fit inside every per-frame table's capacity");

// using slang_types::Common::Limits::MAX_POINT_LIGHTS;
using slang_types::Common::Limits::MAX_SPOT_LIGHT_SHADOWS;
using slang_types::Common::Limits::MAX_BONE_COUNT;
using slang_types::Common::Limits::MAX_BONE_WEIGHT_PER_VERTEX;
using slang_types::Common::Limits::MAX_DIRECTIONAL_CASCADES;
using slang_types::Common::Limits::MAX_POINT_LIGHTS;

// enum bit flags support
template <typename T>
concept enum_t = std::is_enum_v<T>;
template <enum_t Enum>
constexpr Enum operator|(Enum lhs, Enum rhs) { return static_cast<Enum>(static_cast<std::underlying_type_t<Enum>>(lhs) | static_cast<std::underlying_type_t<Enum>>(rhs)); }
template <enum_t Enum>
constexpr Enum operator&(Enum lhs, Enum rhs) { return static_cast<Enum>(static_cast<std::underlying_type_t<Enum>>(lhs) & static_cast<std::underlying_type_t<Enum>>(rhs)); }
template <enum_t Enum>
constexpr Enum operator^(Enum lhs, Enum rhs) { return static_cast<Enum>(static_cast<std::underlying_type_t<Enum>>(lhs) ^ static_cast<std::underlying_type_t<Enum>>(rhs)); }
template <enum_t Enum>
constexpr Enum operator~(Enum lhs) { return static_cast<Enum>(~static_cast<std::underlying_type_t<Enum>>(lhs)); }
template <enum_t Enum>
constexpr Enum operator|=(Enum& lhs, Enum rhs) { return lhs = lhs | rhs; }

namespace ERenderAPI
{
enum T
{
    None = 0,
    OpenGL,
    Vulkan,
    DirectX12,
    Metal,
    ENUM_MAX,
};

/// The value's name, for a log line or a settings row. Never null: an
/// out-of-range value still has to be printable, since that is exactly what a
/// corrupt request looks like.
inline const char* getName(T api)
{
    switch (api) {
    case None: return "None";
    case OpenGL: return "OpenGL";
    case Vulkan: return "Vulkan";
    case DirectX12: return "DirectX12";
    case Metal: return "Metal";
    case ENUM_MAX: break;
    }
    return "Invalid";
}
}; // namespace ERenderAPI

namespace ERenderingMode
{
enum T
{
    None,
    RenderPass,       // Traditional RenderPass + Subpass
    DynamicRendering, // Vulkan 1.3+ / VK_KHR_dynamic_rendering
    Auto,             // Auto select based on driver support
};
}; // namespace ERenderingMode

namespace EResolveMode
{
enum T
{
    None    = 0,
    Average = 1, // VK_RESOLVE_MODE_AVERAGE_BIT
    Min     = 2, // VK_RESOLVE_MODE_MIN_BIT
    Max     = 4, // VK_RESOLVE_MODE_MAX_BIT
};
}; // namespace EResolveMode



struct ClearColorValue
{
    float r{0.0f};
    float g{0.0f};
    float b{0.0f};
    float a{1.0f};
};

struct ClearDepthStencilValue
{
    float    depth{1.0f};
    uint32_t stencil{0};
};

struct ClearValue
{
    bool isDepthStencil{false};
    union
    {
        ClearColorValue        color;
        ClearDepthStencilValue depthStencil;
    };

    ClearValue() : color{} {}
    explicit ClearValue(float r, float g, float b, float a) : isDepthStencil(false), color{r, g, b, a} {}
    explicit ClearValue(float depth, uint32_t stencil = 0) : isDepthStencil(true), depthStencil{depth, stencil} {}

    [[nodiscard]] static ClearValue black() { return ClearValue(0.0f, 0.0f, 0.0f, 1.0f); }
};


enum class EVertexInputRate : uint8_t
{
    Vertex = 0,
    Instance,
};

struct VertexBufferDescription
{
    uint32_t         slot      = 0;
    uint32_t         pitch     = 0;
    EVertexInputRate inputRate = EVertexInputRate::Vertex;
};

namespace EVertexAttributeFormat
{
enum T
{
    Uint32 = 0,
    Uint32x2,
    Uint32x3,
    Uint32x4,
    Uint  = Uint32,
    Uint2 = Uint32x2,
    Uint3 = Uint32x3,
    Uint4 = Uint32x4,

    Int32,
    Int32x2,
    Int32x3,
    Int32x4,
    Int  = Int32,
    Int2 = Int32x2,
    Int3 = Int32x3,
    Int4 = Int32x4,

    Float16,
    Float16x2,
    Float16x3,
    Float16x4,
    Half  = Float16,
    Half2 = Float16x2,
    Half3 = Float16x3,
    Half4 = Float16x4,

    Float32,
    Float32x2,
    Float32x3,
    Float32x4,
    Float  = Float32,
    Float2 = Float32x2,
    Float3 = Float32x3,
    Float4 = Float32x4,

    ENUM_MAX,
};

inline const std::string &toString(T value)
{
    auto *enumInfo = EnumRegistry::instance().getEnum(::ya::type_index_v<T>);
    YA_CORE_ASSERT(enumInfo != nullptr, "EVertexAttributeFormat enum is not registered");
    return enumInfo->valueToName.at(static_cast<int64_t>(value));
}
extern std::size_t T2Size(T type);
}; // namespace EVertexAttributeFormat

struct VertexAttribute
{
    uint32_t                  bufferSlot;
    uint32_t                  location;
    EVertexAttributeFormat::T format;
    size_t                    offset;
};

// Each shader header that emits a [YaVertexInput] record defines
// VertexInputScalar in that shader's namespace (Float32 / Int32 / Uint32).
// One template accepts any of those enums; a single shared enum would be a
// second definition next to every generated copy.
template <typename Scalar>
inline EVertexAttributeFormat::T vertexAttributeFormat(Scalar scalar, uint32_t components)
{
    switch (scalar) {
    case Scalar::Float32:
        switch (components) {
        case 1: return EVertexAttributeFormat::Float32;
        case 2: return EVertexAttributeFormat::Float32x2;
        case 3: return EVertexAttributeFormat::Float32x3;
        case 4: return EVertexAttributeFormat::Float32x4;
        default: break;
        }
        break;
    case Scalar::Int32:
        switch (components) {
        case 1: return EVertexAttributeFormat::Int32;
        case 2: return EVertexAttributeFormat::Int32x2;
        case 3: return EVertexAttributeFormat::Int32x3;
        case 4: return EVertexAttributeFormat::Int32x4;
        default: break;
        }
        break;
    case Scalar::Uint32:
        switch (components) {
        case 1: return EVertexAttributeFormat::Uint32;
        case 2: return EVertexAttributeFormat::Uint32x2;
        case 3: return EVertexAttributeFormat::Uint32x3;
        case 4: return EVertexAttributeFormat::Uint32x4;
        default: break;
        }
        break;
    }
    YA_CORE_ASSERT(false, "vertex input field has no attribute format");
    return EVertexAttributeFormat::Float32;
}


namespace EShaderStage
{
enum T
{
    Vertex   = 0x01,
    Geometry = 0x02,
    Fragment = 0x04,
    Compute  = 0x08,
    Task     = 0x10,
    Mesh     = 0x20,
    Count,
    All = 0xFF,
};

inline T fromString(std::string_view str)
{
    if (str == "vertex")
        return Vertex;
    if (str == "fragment")
        return Fragment;
    if (str == "geometry")
        return Geometry;
    if (str == "compute")
        return Compute;
    if (str == "task")
        return Task;
    if (str == "mesh")
        return Mesh;

    UNREACHABLE();
    return {};
}


inline const std::string &toString(T value)
{
    auto *enumInfo = EnumRegistry::instance().getEnum(::ya::type_index_v<T>);
    YA_CORE_ASSERT(enumInfo != nullptr, "EShaderStage enum is not registered");
    return enumInfo->valueToName.at(static_cast<int64_t>(value));
}



}; // namespace EShaderStage

namespace EPipelineStage
{
enum T : uint32_t
{
    None                  = 0,
    ComputeShader         = 1 << 0,
    DrawIndirect          = 1 << 1,
    VertexInput           = 1 << 2,
    VertexShader          = 1 << 3,
    FragmentShader        = 1 << 4,
    Transfer              = 1 << 5,
    AllCommands           = 1 << 6,
    ColorAttachmentOutput = 1 << 7,
    EarlyFragmentTests    = 1 << 8,
    LateFragmentTests     = 1 << 9,
    Host                  = 1 << 10,
};
}

namespace EResourceAccess
{
enum T : uint32_t
{
    None                       = 0,
    ShaderRead                 = 1 << 0,
    ShaderWrite                = 1 << 1,
    IndirectCommandRead        = 1 << 2,
    VertexAttributeRead        = 1 << 3,
    IndexRead                  = 1 << 4,
    TransferRead               = 1 << 5,
    TransferWrite              = 1 << 6,
    ColorAttachmentRead        = 1 << 7,
    ColorAttachmentWrite       = 1 << 8,
    DepthStencilAttachmentRead = 1 << 9,
    DepthStencilAttachmentWrite = 1 << 10,
    HostRead                   = 1 << 11,
    HostWrite                  = 1 << 12,
};
}

struct ShaderReflectionConfig
{
    bool vertexInput       = false;
    bool descriptorLayouts = false;
    bool pushConstants     = false;

    [[nodiscard]] bool hasPipelineLayout() const
    {
        return descriptorLayouts || pushConstants;
    }

    [[nodiscard]] bool any() const
    {
        return vertexInput || hasPipelineLayout();
    }
};


struct ShaderDesc
{
    enum class ESourceMode
    {
        SingleShader, // use shaderName as a logical shader entry (supports combined or auto split by suffix)
        StageFiles,   // use stageFiles as explicit N shader source files
    };

    struct StageFile
    {
        EShaderStage::T stage = EShaderStage::Vertex;
        std::string     file;
        std::string     entryName;
    };

    ESourceMode                          sourceMode = ESourceMode::SingleShader;
    std::string                          shaderName; // single .slang file holding every stage
    std::vector<StageFile>               stageFiles{};
    ShaderReflectionConfig               reflection{};
    std::vector<VertexBufferDescription> vertexBufferDescs{};
    std::vector<VertexAttribute>         vertexAttributes{};
    std::vector<std::string>             defines = {}; // #define in shader

    [[nodiscard]] std::string cacheKey() const
    {
        auto appendDefines = [&](std::string& key)
        {
            if (defines.empty()) {
                return;
            }

            key += "|defines:";
            for (const auto& define : defines) {
                key += define;
                key += ";";
            }
        };

        if (!shaderName.empty()) {
            std::string key = shaderName;
            appendDefines(key);
            return key;
        }
        if (sourceMode != ESourceMode::StageFiles || stageFiles.empty()) {
            return {};
        }

        std::string key = "stage-files:";
        for (const auto& sf : stageFiles) {
            key += std::to_string(static_cast<int>(sf.stage));
            key += ":";
            key += sf.file;
            key += "@";
            key += sf.entryName;
            key += ";";
        }
        appendDefines(key);
        return key;
    }

    // TOD:
    // 1. split the giant header file into each unit(pipe line relates to pipelines),
    //    we are not a fixed API like vulkan api. It's hard to modify and recompile it
    // 2. Make each macro by values m x n (by deps) to do a validation(is it valid to do?)
    // struct Gate
    // {
    //     std::string              define;
    //     std::vector<std::string> values;
    //     std::vector<int>       dependGates;
    // };
    // std::vector<Gate> gates;
};

namespace EFrontFaceType
{
enum T
{
    ClockWise = 0,
    CounterClockWise,
};
};

namespace EAttachmentLoadOp
{
enum T
{
    Load = 0,
    Clear,
    DontCare,
};
};

namespace EAttachmentStoreOp
{
enum T
{
    Store = 0,
    DontCare,
};
};

namespace EFormat
{
enum T
{
    Undefined = 0,
    R8_UNORM,
    R8G8_UNORM,
    R8G8B8A8_UNORM,
    R8G8B8A8_SRGB,
    B8G8R8A8_UNORM,
    B8G8R8A8_SNORM,
    B8G8R8A8_SRGB,
    R32_SFLOAT,
    R32_UINT,
    R16G16B16A16_SFLOAT,
    /// Four float32 channels. A skinning palette packs a 4x4 matrix as four of these texels, so the
    /// format's precision is the matrix's precision.
    R32G32B32A32_SFLOAT,
    D16_UNORM,
    D32_SFLOAT,
    D32_SFLOAT_S8_UINT,
    D24_UNORM_S8_UINT,

    // Block Compression (BC) formats
    BC1_RGB_UNORM_BLOCK,
    BC1_RGBA_UNORM_BLOCK,
    BC1_RGB_SRGB_BLOCK,
    BC1_RGBA_SRGB_BLOCK,
    BC3_UNORM_BLOCK,
    BC3_SRGB_BLOCK,
    BC4_UNORM_BLOCK,
    BC4_SNORM_BLOCK,
    BC5_UNORM_BLOCK,
    BC5_SNORM_BLOCK,
    BC7_UNORM_BLOCK,
    BC7_SRGB_BLOCK,

    // ASTC formats
    ASTC_4x4_UNORM_BLOCK,
    ASTC_4x4_SRGB_BLOCK,
    ASTC_5x5_UNORM_BLOCK,
    ASTC_5x5_SRGB_BLOCK,
    ASTC_6x6_UNORM_BLOCK,
    ASTC_6x6_SRGB_BLOCK,
    ASTC_8x8_UNORM_BLOCK,
    ASTC_8x8_SRGB_BLOCK,
    ASTC_10x10_UNORM_BLOCK,
    ASTC_10x10_SRGB_BLOCK,

    // ETC2 formats
    ETC2_R8G8B8_UNORM_BLOCK,
    ETC2_R8G8B8_SRGB_BLOCK,
    ETC2_R8G8B8A1_UNORM_BLOCK,
    ETC2_R8G8B8A1_SRGB_BLOCK,
    ETC2_R8G8B8A8_UNORM_BLOCK,
    ETC2_R8G8B8A8_SRGB_BLOCK,

    ENUM_MAX,
};

struct CompressedBlockExtent
{
    uint32_t width  = 4;
    uint32_t height = 4;
};

inline static bool isSRGB(T format)
{
    static const auto sRGBFormats = std::unordered_set<T>{
        R8G8B8A8_SRGB,
        B8G8R8A8_SRGB,
        BC1_RGB_SRGB_BLOCK,
        BC1_RGBA_SRGB_BLOCK,
        BC3_SRGB_BLOCK,
        BC7_SRGB_BLOCK,
        ASTC_4x4_SRGB_BLOCK,
        ASTC_5x5_SRGB_BLOCK,
        ASTC_6x6_SRGB_BLOCK,
        ASTC_8x8_SRGB_BLOCK,
        ASTC_10x10_SRGB_BLOCK,
        ETC2_R8G8B8_SRGB_BLOCK,
        ETC2_R8G8B8A1_SRGB_BLOCK,
        ETC2_R8G8B8A8_SRGB_BLOCK,
    };

    return sRGBFormats.contains(format);
}

inline static bool isDepthFormat(T format)
{
    return format == D16_UNORM || format == D32_SFLOAT ||
           format == D24_UNORM_S8_UINT || format == D32_SFLOAT_S8_UINT;
}

inline static bool isDepthStencilFormat(T format)
{
    return format == D24_UNORM_S8_UINT || format == D32_SFLOAT_S8_UINT;
}

inline static bool isDepthOnlyFormat(T format)
{
    return isDepthFormat(format) && !isDepthStencilFormat(format);
}

inline constexpr size_t getPixelSize(T format)
{
    switch (format) {
    case R8_UNORM:
        return 1;
    case D16_UNORM:
        return 2;
    case R8G8_UNORM:
        return 2;
    case R32_SFLOAT:
    case R32_UINT:
        return 4;
    case R16G16B16A16_SFLOAT:
        return 8;
    case R32G32B32A32_SFLOAT:
        return 16;
    case R8G8B8A8_UNORM:
    case R8G8B8A8_SRGB:
    case B8G8R8A8_UNORM:
    case B8G8R8A8_SNORM:
    case B8G8R8A8_SRGB:
    case D32_SFLOAT:
    case D24_UNORM_S8_UINT:
        return 4;
    case D32_SFLOAT_S8_UINT:
        return 5;
    case BC1_RGB_UNORM_BLOCK:
    case BC1_RGBA_UNORM_BLOCK:
    case BC1_RGB_SRGB_BLOCK:
    case BC1_RGBA_SRGB_BLOCK:
    case BC4_UNORM_BLOCK:
    case BC4_SNORM_BLOCK:
        return 8;
    case BC3_UNORM_BLOCK:
    case BC3_SRGB_BLOCK:
    case BC5_UNORM_BLOCK:
    case BC5_SNORM_BLOCK:
    case BC7_UNORM_BLOCK:
    case BC7_SRGB_BLOCK:
    case ASTC_4x4_UNORM_BLOCK:
    case ASTC_4x4_SRGB_BLOCK:
    case ASTC_5x5_UNORM_BLOCK:
    case ASTC_5x5_SRGB_BLOCK:
    case ASTC_6x6_UNORM_BLOCK:
    case ASTC_6x6_SRGB_BLOCK:
    case ASTC_8x8_UNORM_BLOCK:
    case ASTC_8x8_SRGB_BLOCK:
    case ASTC_10x10_UNORM_BLOCK:
    case ASTC_10x10_SRGB_BLOCK:
    case ETC2_R8G8B8A8_UNORM_BLOCK:
    case ETC2_R8G8B8A8_SRGB_BLOCK:
        return 16;
    case ETC2_R8G8B8_UNORM_BLOCK:
    case ETC2_R8G8B8_SRGB_BLOCK:
    case ETC2_R8G8B8A1_UNORM_BLOCK:
    case ETC2_R8G8B8A1_SRGB_BLOCK:
        return 8;
    case Undefined:
    case ENUM_MAX:
        break;
    }
    return 4;
}

inline constexpr bool isBlockCompressed(T format)
{
    switch (format) {
    case BC1_RGB_UNORM_BLOCK:
    case BC1_RGBA_UNORM_BLOCK:
    case BC1_RGB_SRGB_BLOCK:
    case BC1_RGBA_SRGB_BLOCK:
    case BC3_UNORM_BLOCK:
    case BC3_SRGB_BLOCK:
    case BC4_UNORM_BLOCK:
    case BC4_SNORM_BLOCK:
    case BC5_UNORM_BLOCK:
    case BC5_SNORM_BLOCK:
    case BC7_UNORM_BLOCK:
    case BC7_SRGB_BLOCK:
    case ASTC_4x4_UNORM_BLOCK:
    case ASTC_4x4_SRGB_BLOCK:
    case ASTC_5x5_UNORM_BLOCK:
    case ASTC_5x5_SRGB_BLOCK:
    case ASTC_6x6_UNORM_BLOCK:
    case ASTC_6x6_SRGB_BLOCK:
    case ASTC_8x8_UNORM_BLOCK:
    case ASTC_8x8_SRGB_BLOCK:
    case ASTC_10x10_UNORM_BLOCK:
    case ASTC_10x10_SRGB_BLOCK:
    case ETC2_R8G8B8_UNORM_BLOCK:
    case ETC2_R8G8B8_SRGB_BLOCK:
    case ETC2_R8G8B8A1_UNORM_BLOCK:
    case ETC2_R8G8B8A1_SRGB_BLOCK:
    case ETC2_R8G8B8A8_UNORM_BLOCK:
    case ETC2_R8G8B8A8_SRGB_BLOCK:
        return true;
    default:
        return false;
    }
}

inline constexpr CompressedBlockExtent getCompressedBlockExtent(T format)
{
    switch (format) {
    case ASTC_5x5_UNORM_BLOCK:
    case ASTC_5x5_SRGB_BLOCK:
        return {.width = 5, .height = 5};
    case ASTC_6x6_UNORM_BLOCK:
    case ASTC_6x6_SRGB_BLOCK:
        return {.width = 6, .height = 6};
    case ASTC_8x8_UNORM_BLOCK:
    case ASTC_8x8_SRGB_BLOCK:
        return {.width = 8, .height = 8};
    case ASTC_10x10_UNORM_BLOCK:
    case ASTC_10x10_SRGB_BLOCK:
        return {.width = 10, .height = 10};
    default:
        return {};
    }
}

/// Bytes of storage an image of this shape occupies on the device.
///
/// A mip chain is summed level by level, a block-compressed level is counted in whole blocks, and
/// array layers and samples multiply the result. Zero for an undefined format, which is a caller
/// that skipped the format. Header-inline: it is a property of the format and the shape, not of a
/// backend, and every backend that has no allocator to ask needs the same answer.
[[nodiscard]] inline uint64_t getImageByteSize(T format, uint32_t width, uint32_t height, uint32_t depth,
                                              uint32_t mipLevels, uint32_t arrayLayers, uint32_t samples)
{
    if (format == Undefined || format == ENUM_MAX) {
        return 0;
    }
    const CompressedBlockExtent block  = getCompressedBlockExtent(format);
    const uint64_t              texel  = getPixelSize(format);
    const uint32_t              levels = mipLevels == 0 ? 1 : mipLevels;
    uint64_t                    total  = 0;
    for (uint32_t level = 0; level < levels; ++level) {
        const uint64_t levelWidth  = std::max(1u, width >> level);
        const uint64_t levelHeight = std::max(1u, height >> level);
        uint64_t       levelBytes  = 0;
        if (isBlockCompressed(format)) {
            const uint64_t blocksX = (levelWidth + block.width - 1) / block.width;
            const uint64_t blocksY = (levelHeight + block.height - 1) / block.height;
            levelBytes             = blocksX * blocksY * texel;
        } else {
            levelBytes = levelWidth * levelHeight * texel;
        }
        total += levelBytes * std::max(1u, depth) * std::max(1u, arrayLayers);
    }
    return total * std::max(1u, samples);
}

}; // namespace EFormat

namespace EImageLayout
{
enum T
{
    Undefined = 0,
    ColorAttachmentOptimal,
    DepthStencilAttachmentOptimal,
    ShaderReadOnlyOptimal,
    TransferSrc /*Optimal*/,
    TransferDst /*Optimal*/,
    PresentSrcKHR,
    General, // Required for storage image read/write
};
} // namespace EImageLayout

namespace ESampleCount
{
enum T
{
    Sample_1  = 1,
    Sample_2  = 2,
    Sample_4  = 4,
    Sample_8  = 8,
    Sample_16 = 16,
    Sample_32 = 32,
    Sample_64 = 64,
};
};

namespace EPresentMode
{
enum T
{
    Immediate = 0,
    Mailbox,
    FIFO,
    FIFO_Relaxed,
};
};

namespace EColorSpace
{
enum T
{
    SRGB_NONLINEAR = 0,
    HDR10_ST2084,
    HDR10_HLG,
};
};

namespace EImageUsage
{
enum T
{
    None                   = 0,
    TransferSrc            = 0x01,
    TransferDst            = 0x02,
    Sampled                = 0x04,
    Storage                = 0x08,
    ColorAttachment        = 0x10,
    DepthStencilAttachment = 0x20,
    TransientAttachment    = 0x40,
    InputAttachment        = 0x80, // 128
};
}; // namespace EImageUsage

namespace EImageCreateFlag
{
enum T : uint32_t
{
    None            = 0,
    CubeCompatible  = 1 << 0, // 支持立方体贴图
    MutableFormat   = 1 << 1, // 可变格式
    SparseBinding   = 1 << 2, // 稀疏绑定
    SparseResidency = 1 << 3, // 稀疏驻留
    SparseAliased   = 1 << 4, // 稀疏别名
    Protected       = 1 << 5, // 受保护图像
    ExtendedUsage   = 1 << 6, // 扩展使用
    Disjoint        = 1 << 7, // 不相关平面

    ForCubeMap = CubeCompatible, // 用于立方体贴图
};
} // namespace EImageCreateFlag

namespace ECompareOp
{
enum T
{
    Never = 0,
    Less,
    Equal,
    LessOrEqual,
    Greater,
    NotEqual,
    GreaterOrEqual,
    Always,
};
};

namespace EStencilOp
{
enum T
{
    Keep = 0,
    Zero,
    Replace,
    IncrementAndClamp,
    DecrementAndClamp,
    Invert,
    IncrementAndWrap,
    DecrementAndWrap,
};
};

namespace ELogicOp
{
enum T
{
    Clear = 0,
    And,
    AndReverse,
    Copy,
    AndInverted,
    NoOp,
    Xor,
    Or,
    Nor,
    Equivalent,
    Invert,
    OrReverse,
    CopyInverted,
    OrInverted,
    Nand,
    Set,
};
};

namespace ESurfaceTransform
{
enum T
{
    Identity = 0,
    Rotate90,
    Rotate180,
    Rotate270,
    HorizontalMirror,
    HorizontalMirrorRotate90,
    HorizontalMirrorRotate180,
    HorizontalMirrorRotate270,
    Inherit,
};
};

namespace ECompositeAlpha
{
enum T
{
    Opaque = 0,
    PreMultiplied,
    PostMultiplied,
    Inherit,
};
};

namespace ESharingMode
{
enum T
{
    Exclusive = 0,
    Concurrent,
};
};

namespace EColorComponent
{
enum T
{
    None = 0x0,
    R    = 0x1,
    G    = 0x2,
    B    = 0x4,
    A    = 0x8,
};


} // namespace EColorComponent


namespace EBlendFactor
{
enum T
{
    Zero = 0,
    One,
    SrcColor,
    OneMinusSrcColor,
    DstColor,
    OneMinusDstColor,
    SrcAlpha,
    OneMinusSrcAlpha,
    DstAlpha,
    OneMinusDstAlpha,
};
};

namespace EBlendOp
{
enum T
{
    Add = 0,
    Subtract,
    ReverseSubtract,
    Min,
    Max,
};
};

namespace ECullMode
{
enum T
{
    None = 0,
    Front,
    Back,
    FrontAndBack,
};
};

namespace EPolygonMode
{
enum T
{
    Fill = 0,
    Line,
    Point,
};
};



struct AttachmentDescription
{
    uint32_t              index          = 0;
    EFormat::T            format         = EFormat::Undefined;
    ESampleCount::T       samples        = ESampleCount::Sample_1;
    EAttachmentLoadOp::T  loadOp         = EAttachmentLoadOp::Clear;
    EAttachmentStoreOp::T storeOp        = EAttachmentStoreOp::Store;
    EAttachmentLoadOp::T  stencilLoadOp  = EAttachmentLoadOp::DontCare;
    EAttachmentStoreOp::T stencilStoreOp = EAttachmentStoreOp::DontCare;
    EImageLayout::T       initialLayout  = EImageLayout::Undefined;
    EImageLayout::T       finalLayout    = EImageLayout::ColorAttachmentOptimal;

    // declare here for RT/framebuffer
    EImageUsage::T      usage;
    EImageCreateFlag::T imageCreateFlags = EImageCreateFlag::None;
};


struct RasterizationState
{
    bool              bDepthClampEnable        = false;
    bool              bRasterizerDiscardEnable = false;
    EPolygonMode::T   polygonMode              = EPolygonMode::Fill;
    ECullMode::T      cullMode                 = ECullMode::Back;
    EFrontFaceType::T frontFace                = EFrontFaceType::CounterClockWise;
    bool              bDepthBiasEnable         = false;
    float             depthBiasConstantFactor  = 0.0f;
    float             depthBiasClamp           = 0.0f;
    float             depthBiasSlopeFactor     = 0.0f;
    float             lineWidth                = 1.0f;

    static RasterizationState defaultCullBackWithFrontCCW()
    {
        return RasterizationState{
            .bDepthClampEnable        = false,
            .bRasterizerDiscardEnable = false,
            .polygonMode              = EPolygonMode::Fill,
            .cullMode                 = ECullMode::Back,
            .frontFace                = EFrontFaceType::CounterClockWise,
            .bDepthBiasEnable         = false,
            .depthBiasConstantFactor  = 0.0f,
            .depthBiasClamp           = 0.0f,
            .depthBiasSlopeFactor     = 0.0f,
            .lineWidth                = 1.0f,
        };
    }
};

struct ColorBlendAttachmentState
{
    int                index               = -1; // should be ref to the renderpass's color attachment index?
    bool               bBlendEnable        = false;
    EBlendFactor::T    srcColorBlendFactor = EBlendFactor::One;
    EBlendFactor::T    dstColorBlendFactor = EBlendFactor::Zero;
    EBlendOp::T        colorBlendOp        = EBlendOp::Add;
    EBlendFactor::T    srcAlphaBlendFactor = EBlendFactor::One;
    EBlendFactor::T    dstAlphaBlendFactor = EBlendFactor::Zero;
    EBlendOp::T        alphaBlendOp        = EBlendOp::Add;
    EColorComponent::T colorWriteMask      = (EColorComponent::T)(EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A);

    static ColorBlendAttachmentState defaultEnable(int index)
    {
        return ColorBlendAttachmentState{
            .index               = index,
            .bBlendEnable        = true,
            .srcColorBlendFactor = EBlendFactor::SrcAlpha,
            .dstColorBlendFactor = EBlendFactor::OneMinusSrcAlpha,
            .colorBlendOp        = EBlendOp::Add,
            .srcAlphaBlendFactor = EBlendFactor::One,
            .dstAlphaBlendFactor = EBlendFactor::Zero,
            .alphaBlendOp        = EBlendOp::Add,
            .colorWriteMask      = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A,
        };
    }
};

struct ColorBlendState
{
    bool                                   bLogicOpEnable = false;
    ELogicOp::T                            logicOp        = ELogicOp::Copy;
    std::vector<ColorBlendAttachmentState> attachments;
    float                                  blendConstants[4] = {0.0f, 0.0f, 0.0f, 0.0f};

    static ColorBlendState defaultDisableBlend()
    {
        return ColorBlendState{
            .bLogicOpEnable = false,
            .logicOp        = ELogicOp::Copy,
            .attachments    = {},
            .blendConstants = {0.0f, 0.0f, 0.0f, 0.0f},
        };
    }
};

struct StencilOpState
{
    EStencilOp::T failOp      = EStencilOp::Keep;
    EStencilOp::T passOp      = EStencilOp::Keep;
    EStencilOp::T depthFailOp = EStencilOp::Keep;
    ECompareOp::T compareOp   = ECompareOp::Always;
    uint32_t      compareMask = 0xFF;
    uint32_t      writeMask   = 0xFF;
    uint32_t      reference   = 0;
};

struct DepthStencilState
{
    bool          bDepthTestEnable       = false;
    bool          bDepthWriteEnable      = false;
    ECompareOp::T depthCompareOp         = ECompareOp::Less; // a 0.5, b 1.0, a < b pass write a to depth buffer
    bool          bDepthBoundsTestEnable = false;
    bool          bStencilTestEnable     = false;
    float         minDepthBounds         = 0.0f;
    float         maxDepthBounds         = 1.0f;

    StencilOpState front;
    StencilOpState back;

    static DepthStencilState defaultDrawing()
    {
        return {
            .bDepthTestEnable       = true,
            .bDepthWriteEnable      = true,
            .depthCompareOp         = ECompareOp::Less,
            .bDepthBoundsTestEnable = false,
            .bStencilTestEnable     = false,
            .minDepthBounds         = 0.0f,
            .maxDepthBounds         = 1.0f,
            .front                  = {},
            .back                   = {},
        };
    }
};

struct MultisampleState
{
    ESampleCount::T sampleCount            = ESampleCount::Sample_1;
    bool            bSampleShadingEnable   = false;
    float           minSampleShading       = 1.0f;
    bool            bAlphaToCoverageEnable = false;
    bool            bAlphaToOneEnable      = false;
};

// 把NDC（-1，1） 转化为屏幕坐标
struct Viewport
{
    float           x        = 0.0f;
    float           y        = 0.0f;
    float           width    = 800.0f;
    float           height   = 600.0f;
    /// Vulkan maps clip z onto [minDepth, maxDepth] and the framebuffer clamps
    /// to [0, 1]; the engine's projections are zero-to-one, so anything outside
    /// this range silently clips depth. 5.0f here used to be a trap.
    float           minDepth = 0.0f;
    float           maxDepth = 1.0f;
    static Viewport defaults() { return Viewport{}; }
};

// limit render in specific area, clip
struct Scissor
{
    int32_t  offsetX = 0;
    int32_t  offsetY = 0;
    uint32_t width   = 800;
    uint32_t height  = 600;

    static Scissor defaults() { return Scissor{}; }
};

struct ViewportState
{
    std::vector<Viewport> viewports;
    std::vector<Scissor>  scissors;
};

namespace EPrimitiveType
{
enum T
{
    TriangleList,
    Line,
    ENUM_MAX,
};
}

namespace EPipelineDescriptorType
{
enum T
{
    UniformBuffer = 0,
    StorageBuffer,

    /// A uniform/storage buffer whose bound range starts at a per-draw offset
    /// (`CommandBuffer::bindDescriptorSets(..., dynamicOffsets)`). One buffer then serves many
    /// slots -- a per-model parameter arena is the reason this exists -- instead of one buffer and
    /// one descriptor write per model.
    UniformBufferDynamic,
    StorageBufferDynamic,

    Sampler,
    CombinedImageSampler,
    SampledImage,
    StorageImage,

    ENUM_MAX,
};
};

namespace EPipelineDynamicFeature
{
enum T
{
    DepthTest = 0,
    BlendConstants,
    Viewport,
    Scissor,
    CullMode,
    PolygonMode,
    DepthBias,
    Count
};
}

struct DescriptorSetLayoutBinding
{
    uint32_t                   binding         = 0;
    EPipelineDescriptorType::T descriptorType  = EPipelineDescriptorType::UniformBuffer;
    uint32_t                   descriptorCount = 1;
    EShaderStage::T            stageFlags      = EShaderStage::Vertex | EShaderStage::Fragment;
    /// The shader symbol this binding addresses, as the shader author named it (Slang
    /// reflection fills it; a hand-declared layout may leave it empty).
    ///
    /// A backend whose shading language can state the binding index in the source does
    /// not need it. GL below 4.2 cannot: there is no block-binding qualifier, so a block
    /// or sampler has to be pointed at a binding the backend assigns itself, and the
    /// name is the only thing that identifies which one. A layout that reaches GL with
    /// an empty name is refused there by name rather than guessed at.
    std::string                name;
};

/// One set of a pipeline layout. The index of a set is its position in the layout that
/// IPipelineLayout::create receives -- there is no index stored here, because a stored one
/// is a second answer to the same question as soon as a caller forgets to write it.
struct DescriptorSetLayoutDesc
{
    std::string                             label = "None";
    std::vector<DescriptorSetLayoutBinding> bindings;
};


struct PushConstantRange
{
    uint32_t        offset     = 0;
    uint32_t        size       = 0;
    EShaderStage::T stageFlags = static_cast<EShaderStage::T>(EShaderStage::Vertex | EShaderStage::Fragment); // Default to vertex and fragment stages
};

/// The push-constant range every Vulkan 1.0 device guarantees. A layout that declares more is invalid on devices
/// that report the minimum, even when the desktop driver in front of you accepts it.
inline constexpr uint32_t kPushConstantCapacity = 128;

struct PipelineLayoutDesc
{
    std::string                          label            = "None";
    std::vector<VertexAttribute>         vertexAttributes = {};
    std::vector<PushConstantRange>       pushConstants;
    std::vector<DescriptorSetLayoutDesc> descriptorSetLayouts;
};

struct DescriptorPoolSize
{
    EPipelineDescriptorType::T type;
    uint32_t                   descriptorCount;

    bool operator==(const DescriptorPoolSize&) const = default;
};

struct DescriptorPoolCreateInfo
{
    std::string                     label   = "None";
    uint32_t                        maxSets = 0;
    std::vector<DescriptorPoolSize> poolSizes;
};


struct IImage;
struct IImageView;
struct IRenderPass;

struct RenderAttachment
{
    IImage*     image     = nullptr;
    IImageView* imageView = nullptr;

    IImage*          resolveImage     = nullptr;
    IImageView*      resolveImageView = nullptr;
    EResolveMode::T  resolveMode      = EResolveMode::None;

    EAttachmentLoadOp::T  loadOp  = EAttachmentLoadOp::Clear;
    EAttachmentStoreOp::T storeOp = EAttachmentStoreOp::Store;
    ClearValue             clearValue{};

    EImageLayout::T initialLayout = EImageLayout::Undefined;
    EImageLayout::T finalLayout   = EImageLayout::Undefined;
    uint32_t        subresourceAspectMask     = 0;
    uint32_t        subresourceBaseMipLevel   = 0;
    uint32_t        subresourceLevelCount     = 0;
    uint32_t        subresourceBaseArrayLayer = 0;
    uint32_t        subresourceLayerCount     = 0;
    bool            bHasSubresourceRange      = false;
};

struct RenderAttachmentSet
{
    Rect2D                          renderArea{};
    uint32_t                        layerCount = 1;
    std::vector<RenderAttachment>   colors{};
    std::optional<RenderAttachment> depth = std::nullopt;
};

/**
 * @brief Pure data structure for rendering info (supports both RenderPass and Dynamic Rendering modes)
 * Use RenderingInfoBuilder to construct instances
 */
struct RenderingInfo
{
    std::string label = "None";
    bool        bExternalTransitionManagement = false;

    // or an explicit non-owning attachment set
    RenderAttachmentSet attachments{};
};


struct PipelineRenderingInfo
{
    std::string label    = "None";
    uint32_t    viewMask = 0; // View mask for multiview rendering

    // Color attachments (can have multiple for MRT)
    std::vector<EFormat::T> colorAttachmentFormats;

    // Depth attachment (optional)
    EFormat::T depthAttachmentFormat = EFormat::Undefined;

    // Stencil attachment (optional, can be same as depth)
    EFormat::T stencilAttachmentFormat = EFormat::Undefined;
};

struct IPipelineLayout;

struct ComputePipelineCreateInfo
{
    IPipelineLayout* pipelineLayout = nullptr;
    ShaderDesc       shaderDesc;
};

struct MeshPipelineCreateInfo
{
    IPipelineLayout*      pipelineLayout = nullptr;
    ShaderDesc            shaderDesc;
    PipelineRenderingInfo pipelineRenderingInfo;
    RasterizationState    rasterizationState;
    MultisampleState      multisampleState{};
    DepthStencilState     depthStencilState;
    ColorBlendState       colorBlendState;
};

struct GraphicsPipelineCreateInfo
{
    // Subpass mode fields
    int32_t      subPassRef = -1;
    IRenderPass* renderPass;

    // Dynamic Rendering mode fields (ignored if rendering not nullptr)
    PipelineRenderingInfo pipelineRenderingInfo;

    // common payloads
    IPipelineLayout*                        pipelineLayout;
    ShaderDesc                              shaderDesc;
    std::vector<EPipelineDynamicFeature::T> dynamicFeatures = {};
    EPrimitiveType::T                       primitiveType   = EPrimitiveType::TriangleList;
    RasterizationState                      rasterizationState;
    MultisampleState                        multisampleState{};
    DepthStencilState                       depthStencilState;
    ColorBlendState                         colorBlendState;
    ViewportState                           viewportState;
};

struct RenderPassCreateInfo
{
    struct SubpassDependency
    {
        bool     bSrcExternal = false; // If true, srcSubpass is VK_SUBPASS_EXTERNAL
        uint32_t srcSubpass   = 0;
        uint32_t dstSubpass   = 0;
        // Simplified for basic usage - can be expanded later
    };

    struct AttachmentRef
    {
        int32_t         ref    = -1;
        EImageLayout::T layout = EImageLayout::Undefined;
    };

    // Simplified subpass configuration - single subpass for now
    struct SubpassInfo
    {
        uint32_t                    subpassIndex = 0;
        std ::vector<AttachmentRef> inputAttachments;       // Single color attachment for now
        std::vector<AttachmentRef>  colorAttachments;       // Single color attachment for now
        AttachmentRef               depthAttachment   = {}; // optional, Single depth attachment for now
        AttachmentRef               resolveAttachment = {}; // optional, Single resolve attachment for now
    };

    std::string       label         = "None";
    ERenderingMode::T renderingMode = ERenderingMode::Auto; // Rendering mode

    std::vector<AttachmentDescription> attachments; // all attachment
    std::vector<SubpassInfo>           subpasses;   // Multiple subpasses can be defined, but currently we use a single subpass
    std::vector<SubpassDependency>     dependencies;

    [[nodiscard]] uint32_t getSubpassCount() const { return static_cast<uint32_t>(subpasses.size()); }
    [[nodiscard]] bool     isValidSubpassIndex(uint32_t index) const { return index < subpasses.size(); }
};



/**
 * @brief Image subresource range for layout transitions
 */
struct ImageSubresourceRange
{
    uint32_t aspectMask     = 1; // Aspect mask (color, depth, stencil)
    uint32_t baseMipLevel   = 0; // Base mip level
    uint32_t levelCount     = 1; // Mip level count
    uint32_t baseArrayLayer = 0; // Base array layer
    uint32_t layerCount     = 1; // Layer count
};

struct BufferResourceState
{
    EPipelineStage::T  stages = EPipelineStage::None;
    EResourceAccess::T access = EResourceAccess::None;
    uint64_t           offset = 0;
    uint64_t           size   = 0;

    [[nodiscard]] bool isDefined() const
    {
        return stages != EPipelineStage::None || access != EResourceAccess::None || offset != 0 || size != 0;
    }
};

struct ImageResourceState
{
    EPipelineStage::T    stages           = EPipelineStage::None;
    EResourceAccess::T   access           = EResourceAccess::None;
    EImageLayout::T      layout           = EImageLayout::Undefined;
    ImageSubresourceRange subresourceRange = {};

    [[nodiscard]] bool isDefined() const
    {
        return stages != EPipelineStage::None || access != EResourceAccess::None || layout != EImageLayout::Undefined;
    }
};

/**
 * @brief Image subresource layers for copy operations
 */
struct ImageSubresourceLayers
{
    uint32_t aspectMask     = 1; // Aspect mask (color, depth, stencil)
    uint32_t mipLevel       = 0; // Mip level
    uint32_t baseArrayLayer = 0; // Base array layer
    uint32_t layerCount     = 1; // Layer count
};

/**
 * @brief Buffer to image copy region (RHI layer)
 */
struct BufferImageCopy
{
    uint64_t               bufferOffset      = 0;  // Offset in bytes from start of buffer
    uint32_t               bufferRowLength   = 0;  // Buffer row length (0 = tightly packed)
    uint32_t               bufferImageHeight = 0;  // Buffer image height (0 = tightly packed)
    ImageSubresourceLayers imageSubresource  = {}; // Image subresource to copy to
    int32_t                imageOffsetX      = 0;  // X offset in image
    int32_t                imageOffsetY      = 0;  // Y offset in image
    int32_t                imageOffsetZ      = 0;  // Z offset in image
    uint32_t               imageExtentWidth  = 0;  // Width of region to copy
    uint32_t               imageExtentHeight = 0;  // Height of region to copy
    uint32_t               imageExtentDepth  = 1;  // Depth of region to copy
};

/**
 * @brief Image to image copy region (RHI layer)
 */
struct ImageCopy
{
    ImageSubresourceLayers srcSubresource = {};
    int32_t                srcOffsetX     = 0;
    int32_t                srcOffsetY     = 0;
    int32_t                srcOffsetZ     = 0;
    ImageSubresourceLayers dstSubresource = {};
    int32_t                dstOffsetX     = 0;
    int32_t                dstOffsetY     = 0;
    int32_t                dstOffsetZ     = 0;
    uint32_t               extentWidth    = 0;
    uint32_t               extentHeight   = 0;
    uint32_t               extentDepth    = 1;
};


struct SwapchainCreateInfo
{
    // Surface and format configuration
    EFormat::T      imageFormat = EFormat::R8G8B8A8_UNORM; // TODO: rename to surfaceFormat
    EColorSpace::T  colorSpace  = EColorSpace::SRGB_NONLINEAR;
    EPresentMode::T presentMode = EPresentMode::FIFO; // V-Sync by default
    bool            bVsync      = true;               // V-Sync enabled by default

    // Image configuration
    uint32_t minImageCount      = 2; // Double buffering by default
    uint32_t imageArrayLayers   = 1;
    bool     bEnableTransferSrc = false;
    // std::vector<EImageUsage::T> imageUsageFlags  = {EImageUsage::ColorAttachment}; // Default usage

    // Transform and composite
    // ESurfaceTransform::T preTransform   = ESurfaceTransform::Identity;
    // ECompositeAlpha::T   compositeAlpha = ECompositeAlpha::Opaque;

    // Clipping and sharing
    bool bClipped                = true;
    bool preferredDifferentQueue = true; // Use different queues for graphics and present if possible

    uint32_t width  = 800;
    uint32_t height = 600;
};


struct DeviceFeature
{
    std::string name;
    bool        bRequired;

    bool operator==(const DeviceFeature& other) const
    {
        return name == other.name;
    }

    bool operator<(const DeviceFeature& other) const
    {
        return name < other.name;
    }
};


/// One presentation surface whose present requirements must hold from the
/// moment the device exists.
///
/// Startup is a *timing* fact, not a rank: these surfaces are known before
/// there is a device to register them on, so the device creates and registers
/// their surfaces while it is being created, and the app asks for the id back
/// (`IRender::findSurface`). A surface opened later registers through the same
/// call (`IRender::createSurfaceContext`) -- the only difference is that the
/// device already fixed its queue plan, so a later surface must fit it.
struct StartupSurfaceDesc
{
    /// The narrow presentation contract, not INativeWindow: a device must be
    /// creatable for a popup-only product, and a tray popup has no window policy
    /// to offer. The device only asks this for a VkSurfaceKHR and the drawable
    /// size while it is being created.
    INativePresentationSurface* surface = nullptr;
    SwapchainCreateInfo         swapchainCI{};
};

struct RenderCreateInfo
{
    ERenderAPI::T renderAPI = ERenderAPI::Vulkan;

    /// Presentation surfaces the device must be able to present to (a window
    /// or a popup). The backend creates one surface per entry before it picks
    /// the physical device and enables queues, so its queue plan covers this
    /// whole set; see `IRender::createSurfaceContext` for what that means for
    /// surfaces registered later. An empty set is an offscreen-only device:
    /// the queue plan then has no present family, and nothing is presented.
    std::vector<StartupSurfaceDesc> startupSurfaces;

    /// Graphics cards excluded from physical-device selection by name
    /// (host-provided; consumed by the backend during device picking).
    std::vector<std::string> disabledGraphicsCards;

    /// Hash of the pipeline-shape facts the host declares and shader reflection
    /// cannot see (see `materialParamBindingFingerprint`). The backend namespaces
    /// its persisted driver cache with it, so a blob written for one shape is
    /// never read for another. Zero means the host supplied none: the backend then
    /// keeps the cache in memory only, because guessing a namespace is what let a
    /// static-layout pipeline be reused for a dynamic-layout one.
    uint64_t pipelineShapeFingerprint = 0;
};



struct ImageCreateInfo
{
    std::string label  = "None";
    EFormat::T  format = EFormat::Undefined;
    struct
    {
        uint32_t width  = 0;
        uint32_t height = 0;
        uint32_t depth  = 1;
    } extent;
    uint32_t            mipLevels             = 1;
    uint32_t            arrayLayers           = 1;
    /// The storage is a 2D array even when it has one layer.
    ///
    /// `arrayLayers > 1` already allocates array storage; this states the intent for the one-layer
    /// case, which is the common shape of a texture page. It has to be stated at creation because GL
    /// fixes the texture target then: a plain 2D texture cannot later be sampled by a sampler2DArray.
    /// The default view must agree (`EImageViewType::View2DArray`); Vulkan needs no storage change,
    /// because there the array-ness is the view's.
    bool                isArrayTexture        = false;
    ESampleCount::T     samples               = ESampleCount::Sample_1;
    EImageUsage::T      usage                 = static_cast<EImageUsage::T>(EImageUsage::Sampled | EImageUsage::TransferDst);
    uint32_t            queueFamilyIndexCount = 0;
    const uint32_t*     pQueueFamilyIndices   = nullptr;
    EImageLayout::T     initialLayout         = EImageLayout::Undefined;
    EImageCreateFlag::T flags                 = EImageCreateFlag::None;
    /// Which memory report bucket this image is charged to. `Auto` lets the
    /// backend derive it from `usage` (see `resolveGpuMemoryClass`); state it
    /// when the usage does not say -- a graph attachment that only lives for
    /// the frame, for instance. Accounting only: it changes which row of the
    /// memory report the image lands in, never what is allocated, which is
    /// why `isSameImageCreateInfo` ignores it.
    EGpuMemoryClass::T memoryClass            = EGpuMemoryClass::Auto;
    // TODO: manual conversion
    // EImageLayout::T finalLayout           = EImageLayout::ShaderReadOnlyOptimal;
};

/// Immutable image creation spec.
///
/// `isSameImageCreateInfo` compares the resource identity/spec only. The
/// queue-family sharing configuration is excluded from the comparison: it is
/// transient creation context (raw pointer identity, not a comparable spec).
/// Replacement must create a new IImage and retire the old owner
/// completion-safely, never mutate an existing image in place.
inline bool isSameImageCreateInfo(const ImageCreateInfo& lhs, const ImageCreateInfo& rhs)
{
    return lhs.label == rhs.label &&
           lhs.format == rhs.format &&
           lhs.extent.width == rhs.extent.width &&
           lhs.extent.height == rhs.extent.height &&
           lhs.extent.depth == rhs.extent.depth &&
           lhs.mipLevels == rhs.mipLevels &&
           lhs.arrayLayers == rhs.arrayLayers &&
           lhs.isArrayTexture == rhs.isArrayTexture &&
           lhs.samples == rhs.samples &&
           lhs.usage == rhs.usage &&
           lhs.initialLayout == rhs.initialLayout &&
           lhs.flags == rhs.flags;
}



namespace ESamplerMipmapMode
{
enum T
{
    Nearest,
    Linear,
};
} // namespace ESamplerMipmapMode

// Component swizzle for image view channel remapping
namespace EComponentSwizzle
{
enum T : uint32_t
{
    Identity = 0, // Use the original channel
    Zero     = 1, // Always output 0
    One      = 2, // Always output 1
    R        = 3, // Use the R channel
    G        = 4, // Use the G channel
    B        = 5, // Use the B channel
    A        = 6, // Use the A channel
};
} // namespace EComponentSwizzle

// Predefined component mapping presets
struct ComponentMapping
{
    EComponentSwizzle::T r = EComponentSwizzle::Identity;
    EComponentSwizzle::T g = EComponentSwizzle::Identity;
    EComponentSwizzle::T b = EComponentSwizzle::Identity;
    EComponentSwizzle::T a = EComponentSwizzle::Identity;

    bool isIdentity() const
    {
        return r == EComponentSwizzle::Identity &&
               g == EComponentSwizzle::Identity &&
               b == EComponentSwizzle::Identity &&
               a == EComponentSwizzle::Identity;
    }

    // Extract RGB channels, force alpha to 1 (opaque)
    [[nodiscard]] static ComponentMapping rgbOnly()
    {
        return {EComponentSwizzle::R, EComponentSwizzle::G, EComponentSwizzle::B, EComponentSwizzle::One};
    }

    // Extract alpha channel as grayscale (A → R,G,B), alpha = 1
    [[nodiscard]] static ComponentMapping alphaToGrayscale()
    {
        return {.r = EComponentSwizzle::A, .g = EComponentSwizzle::A, .b = EComponentSwizzle::A, .a = EComponentSwizzle::One};
    }
};

struct SamplerDesc
{
    std::string label; // (debug) name

    EFilter::T             minFilter               = EFilter::Linear;
    EFilter::T             magFilter               = EFilter::Linear;
    ESamplerMipmapMode::T  mipmapMode              = ESamplerMipmapMode::Linear;
    ESamplerAddressMode::T addressModeU            = ESamplerAddressMode::Repeat;
    ESamplerAddressMode::T addressModeV            = ESamplerAddressMode::Repeat;
    ESamplerAddressMode::T addressModeW            = ESamplerAddressMode::Repeat;
    float                  mipLodBias              = 0.0f;
    bool                   anisotropyEnable        = false;
    float                  maxAnisotropy           = 1.0f;
    bool                   compareEnable           = false;
    ECompareOp::T          compareOp               = ECompareOp::Always;
    float                  minLod                  = 0.0f;
    float                  maxLod                  = 0.0f; // VK_LOD_CLAMP_NONE: clamped by image view's levelCount, safe for single-mip RTs
    bool                   unnormalizedCoordinates = false;

    enum EBorderColor
    {
        FloatTransparentBlack,
        IntTransparentBlack,
        FloatOpaqueBlack,
        IntOpaqueBlack,
        FloatOpaqueWhite,
        IntOpaqueWhite,
        Custom,
    };
    struct BorderColor
    {
        EBorderColor type;
        glm::vec4    color = glm::vec4(0.0f); // Used if type == Custom
    };

    BorderColor borderColor = {.type = EBorderColor::IntOpaqueBlack, .color = glm::vec4(1.0f)};

    /// Immutable sampler spec comparison. `label` is included (consistent with
    /// buffer/image specs); borderColor affects actual sampling and is part of
    /// the spec. Replacement creates a new Sampler, never mutates one in place.
    bool operator==(const SamplerDesc& other) const
    {
        return label == other.label &&
               minFilter == other.minFilter &&
               magFilter == other.magFilter &&
               mipmapMode == other.mipmapMode &&
               addressModeU == other.addressModeU &&
               addressModeV == other.addressModeV &&
               addressModeW == other.addressModeW &&
               mipLodBias == other.mipLodBias &&
               anisotropyEnable == other.anisotropyEnable &&
               maxAnisotropy == other.maxAnisotropy &&
               compareEnable == other.compareEnable &&
               compareOp == other.compareOp &&
               minLod == other.minLod &&
               maxLod == other.maxLod &&
               unnormalizedCoordinates == other.unnormalizedCoordinates &&
               borderColor.type == other.borderColor.type &&
               borderColor.color == other.borderColor.color;
    }
};



/**
 * @brief Type-safe command buffer handle
 */
struct CommandBufferHandleTag
{};
using CommandBufferHandle = Handle<CommandBufferHandleTag>;


/**
 * @brief Frame context containing per-frame camera data
 */
struct ViewRenderData; // forward declaration

struct FrameContext
{
    // camera
    glm::mat4 view           = glm::mat4(1.0f);
    glm::mat4 projection     = glm::mat4(1.0f);
    glm::mat4 viewProjection = glm::mat4(1.0f);
    glm::vec3 cameraPos      = glm::vec3(0.0f);

    entt::entity viewOwner = entt::null;
    Extent2D     extent    = {.width = 640, .height = 480};

    /// Points to the current frame's render snapshot (nullptr if not yet migrated).
    ViewRenderData* frameData = nullptr;
};

} // namespace ya


YA_REFLECT_ENUM_BEGIN(ya::ECullMode::T)
YA_REFLECT_ENUM_VALUE(None)
YA_REFLECT_ENUM_VALUE(Front)
YA_REFLECT_ENUM_VALUE(Back)
YA_REFLECT_ENUM_VALUE(FrontAndBack)
YA_REFLECT_ENUM_END()

YA_REFLECT_ENUM_BEGIN(ya::ESampleCount::T)
YA_REFLECT_ENUM_VALUE(Sample_1)
YA_REFLECT_ENUM_VALUE(Sample_2)
YA_REFLECT_ENUM_VALUE(Sample_4)
YA_REFLECT_ENUM_VALUE(Sample_8)
YA_REFLECT_ENUM_VALUE(Sample_16)
YA_REFLECT_ENUM_VALUE(Sample_32)
YA_REFLECT_ENUM_VALUE(Sample_64)
YA_REFLECT_ENUM_END()

YA_REFLECT_ENUM_BEGIN(ya::EFilter::T)
YA_REFLECT_ENUM_VALUE(Nearest)
YA_REFLECT_ENUM_VALUE(Linear)
YA_REFLECT_ENUM_VALUE(CubicExt)
YA_REFLECT_ENUM_VALUE(CubicImg)
YA_REFLECT_ENUM_END()

YA_REFLECT_ENUM_BEGIN(ya::ESamplerAddressMode::T)
YA_REFLECT_ENUM_VALUE(Repeat)
YA_REFLECT_ENUM_VALUE(MirroredRepeat)
YA_REFLECT_ENUM_VALUE(ClampToEdge)
YA_REFLECT_ENUM_VALUE(ClampToBorder)
YA_REFLECT_ENUM_END()

YA_REFLECT_ENUM_BEGIN(ya::EVertexAttributeFormat::T)
YA_REFLECT_ENUM_VALUE(Uint32)
YA_REFLECT_ENUM_VALUE(Uint32x2)
YA_REFLECT_ENUM_VALUE(Uint32x3)
YA_REFLECT_ENUM_VALUE(Uint32x4)
YA_REFLECT_ENUM_VALUE(Int32)
YA_REFLECT_ENUM_VALUE(Int32x2)
YA_REFLECT_ENUM_VALUE(Int32x3)
YA_REFLECT_ENUM_VALUE(Int32x4)
YA_REFLECT_ENUM_VALUE(Float16)
YA_REFLECT_ENUM_VALUE(Float16x2)
YA_REFLECT_ENUM_VALUE(Float16x3)
YA_REFLECT_ENUM_VALUE(Float16x4)
YA_REFLECT_ENUM_VALUE(Float32)
YA_REFLECT_ENUM_VALUE(Float32x2)
YA_REFLECT_ENUM_VALUE(Float32x3)
YA_REFLECT_ENUM_VALUE(Float32x4)
YA_REFLECT_ENUM_END()

YA_REFLECT_ENUM_BEGIN(ya::EShaderStage::T)
YA_REFLECT_ENUM_VALUE(Vertex)
YA_REFLECT_ENUM_VALUE(Geometry)
YA_REFLECT_ENUM_VALUE(Fragment)
YA_REFLECT_ENUM_VALUE(Compute)
YA_REFLECT_ENUM_VALUE(Task)
YA_REFLECT_ENUM_VALUE(Mesh)
YA_REFLECT_ENUM_VALUE(Count)
YA_REFLECT_ENUM_VALUE(All)
YA_REFLECT_ENUM_END()
