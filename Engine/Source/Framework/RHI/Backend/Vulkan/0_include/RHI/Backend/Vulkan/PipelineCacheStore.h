#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "Core/System/VirtualFileSystem.h"

namespace ya::rhi::pipeline_cache
{
/// Where the driver's blob lives: the run's own Saved tree, the same place logs
/// and traces go. A packaged run keeps its Saved tree inside the package, so the
/// blob travels with it and the next launch of that bundle starts warm.
inline std::filesystem::path cacheDirectory()
{
    if (auto* vfs = VirtualFileSystem::get()) {
        if (const FMountPoint* engineMount = vfs->getMountPoint(kEngineMountName); engineMount != nullptr) {
            return engineMount->root / "Saved" / "PipelineCache";
        }
    }
    return std::filesystem::current_path() / "Engine" / "Saved" / "PipelineCache";
}

/// The driver's own name for the blob: pipelineCacheUUID changes with the GPU,
/// the driver version and the pipeline-cache format, so one blob is never handed
/// to a driver that did not produce it. The shape is the caller's namespace over
/// the pipeline definitions the blob was built from -- the UUID alone cannot tell
/// two shapes apart, because the driver's key leaves out a binding's descriptor
/// type and then hands a pipeline built for a static layout to a dynamic one
/// (see the RHI contract, `RHI-INV-03`). Empty is not a name: a caller with no
/// shape has nowhere safe to keep the blob and must not persist at all.
inline std::string blobFileName(std::span<const uint8_t> uuid, std::string_view shape)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string           name   = "pipelineCache-";
    name.reserve(name.size() + uuid.size() * 2 + shape.size() + 5);
    for (const uint8_t byte : uuid) {
        name.push_back(kHex[byte >> 4]);
        name.push_back(kHex[byte & 0x0f]);
    }
    name += '-';
    name += shape;
    name += ".bin";
    return name;
}

/// Bytes of a previously written blob, or empty when there is nothing usable to
/// hand the driver: missing, unreadable, emptied, or larger than any driver blob
/// has a reason to be. A file that is merely corrupt comes back as-is -- this is
/// the file layer, and judging a cache blob is the driver's job.
inline std::vector<uint8_t> readBlob(const std::filesystem::path& directory, const std::string& fileName,
                                     size_t maxBytes = 64ull * 1024ull * 1024ull)
{
    const std::filesystem::path path = directory / fileName;
    std::error_code             ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        return {};
    }
    const uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec || size == 0 || size > maxBytes) {
        return {};
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    std::vector<uint8_t> data(static_cast<size_t>(size));
    in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!in) {
        return {};
    }
    return data;
}

/// Writes one blob, replacing the file for this driver and dropping the files for
/// drivers that are no longer used. A blob shorter than a header is not a cache:
/// writing it would only make the directory look warm. The write goes through a
/// temporary file and a rename so an interrupted run cannot leave a truncated
/// blob behind, which the next launch would hand to the driver.
inline bool writeBlob(const std::filesystem::path& directory, const std::string& fileName,
                      std::span<const uint8_t> data, size_t minBytes = 512)
{
    std::error_code ec;
    const std::filesystem::path path = directory / fileName;
    if (data.size() < minBytes) {
        std::filesystem::remove(path, ec);
        return false;
    }
    std::filesystem::create_directories(directory, ec);
    if (ec) {
        return false;
    }
    for (const auto& entry : std::filesystem::directory_iterator(directory, ec)) {
        if (!entry.is_regular_file(ec)) {
            continue;
        }
        const std::string sibling = entry.path().filename().string();
        if (sibling.rfind("pipelineCache-", 0) == 0 && entry.path() != path) {
            std::filesystem::remove(entry.path(), ec);
        }
    }
    const std::filesystem::path temporary = path.string() + ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!out) {
            std::filesystem::remove(temporary, ec);
            return false;
        }
    }
    std::filesystem::rename(temporary, path, ec);
    if (ec) {
        std::filesystem::remove(temporary, ec);
        return false;
    }
    return true;
}

/// The two-call shape vkGetPipelineCacheData requires: the first call reports a
/// size, the second fills it, and the driver may report a smaller size than the
/// first call promised (the cache is allowed to shrink between them). Kept here
/// so the fill uses exactly the size the second call returned.
template <typename Query>
std::vector<uint8_t> collectData(Query&& query)
{
    size_t size = 0;
    if (!query(size, nullptr) || size == 0) {
        return {};
    }
    std::vector<uint8_t> data(size);
    if (!query(size, data.data())) {
        return {};
    }
    data.resize(std::min(size, data.size()));
    return data;
}
} // namespace ya::rhi::pipeline_cache
