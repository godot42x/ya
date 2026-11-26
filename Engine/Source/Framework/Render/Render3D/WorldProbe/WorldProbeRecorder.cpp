#include "Render3D/WorldProbe/WorldProbeRecorder.h"

#include "Render3D/WorldProbe/WorldProbeSettings.h"

#include "Core/Config/ConfigManager.h"
#include "Core/Log.h"
#include "Core/System/VirtualFileSystem.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <nlohmann/json.hpp>
#include <utility>

namespace ya
{

namespace
{
constexpr const char* PROBE_CONFIG_DOC_NAME = "runtime";

float sanitiseVoxelSizeMm(float millimetres)
{
    if (!std::isfinite(millimetres) || millimetres < 1.0f) {
        return 1.0f;
    }
    // A 10 m voxel is a sanity ceiling, not a design limit: the table is sized
    // from the extent, and a voxel bigger than the ground patch is not a grid.
    return std::min(millimetres, 10000.0f);
}

float sanitiseExtent(float metres)
{
    if (!std::isfinite(metres) || metres <= 0.0f) {
        return 1.0f;
    }
    return std::min(metres, 1000.0f);
}

uint32_t nextPowerOfTwo(uint64_t value)
{
    uint32_t result = 1;
    while (result < value && result < (1u << 30u)) {
        result <<= 1u;
    }
    return result;
}
} // namespace

// ===========================================================================
// WorldProbeSettings
// ===========================================================================

int32_t WorldProbeSettings::cellCountX() const
{
    return std::max(1, static_cast<int32_t>(std::ceil(sanitiseExtent(extentX) / voxelSizeMeters())));
}

int32_t WorldProbeSettings::cellCountZ() const
{
    return std::max(1, static_cast<int32_t>(std::ceil(sanitiseExtent(extentZ) / voxelSizeMeters())));
}

int32_t WorldProbeSettings::cellMinX() const
{
    return -cellCountX() / 2;
}

int32_t WorldProbeSettings::cellMaxX() const
{
    return cellMinX() + cellCountX() - 1;
}

int32_t WorldProbeSettings::cellMinZ() const
{
    return -cellCountZ() / 2;
}

int32_t WorldProbeSettings::cellMaxZ() const
{
    return cellMinZ() + cellCountZ() - 1;
}

uint32_t WorldProbeSettings::tableSlotCount() const
{
    // Three y-layers' worth of the footprint: the ground filter keeps a thin
    // vertical band and the shader clamps it further. Loading the table at one
    // third is what keeps linear probing to a probe or two.
    const uint64_t expected = static_cast<uint64_t>(cellCountX()) *
                              static_cast<uint64_t>(cellCountZ()) * 3ull;
    return nextPowerOfTwo(std::clamp<uint64_t>(expected, 65536ull, 1ull << 21ull));
}

WorldProbeSettings WorldProbeSettings::fromConfig()
{
    WorldProbeSettings settings{};
    auto&              config = ConfigManager::get();

    settings.bEnabled = config.getOr<bool>(PROBE_CONFIG_DOC_NAME, "render.worldProbe.enabled", settings.bEnabled);

    settings.voxelSizeMm = sanitiseVoxelSizeMm(
        config.getOr<float>(PROBE_CONFIG_DOC_NAME, "render.worldProbe.voxelSizeMm", settings.voxelSizeMm));

    settings.originX = config.getOr<float>(PROBE_CONFIG_DOC_NAME, "render.worldProbe.originX", settings.originX);
    settings.originZ = config.getOr<float>(PROBE_CONFIG_DOC_NAME, "render.worldProbe.originZ", settings.originZ);
    settings.extentX =
        sanitiseExtent(config.getOr<float>(PROBE_CONFIG_DOC_NAME, "render.worldProbe.extentX", settings.extentX));
    settings.extentZ =
        sanitiseExtent(config.getOr<float>(PROBE_CONFIG_DOC_NAME, "render.worldProbe.extentZ", settings.extentZ));
    return settings;
}

// ===========================================================================
// WorldProbeRecorder
// ===========================================================================

WorldProbeRecorder& WorldProbeRecorder::get()
{
    static WorldProbeRecorder recorder;
    return recorder;
}

void WorldProbeRecorder::resetState()
{
    _bFinished          = false;
    _frameCount         = 0;
    _requestedFrame.reset();
    _lastRequestedFrame = 0xFFFFFFFFu;
    _lums.clear();
    _spreads.clear();
    _directory.clear();
}

bool WorldProbeRecorder::beginRecording(std::string directory, uint32_t frameCount)
{
    if (_bCompleted && directory == _completedDirectory && frameCount == _completedFrameCount) {
        return false; // this run already recorded and exported the probe
    }

    _settings   = WorldProbeSettings::fromConfig();
    _bRecording = _settings.bEnabled && !directory.empty() && frameCount > 0;
    resetState();
    if (!_bRecording) {
        return false;
    }

    _directory  = std::move(directory);
    _frameCount = frameCount;

    YA_CORE_INFO("[WorldProbe] recording {} frames into {} (voxel {:.1f} mm, origin ({:.3f}, 0, {:.3f}), "
                 "extent ({:.2f} x {:.2f}) m, grid {} x {} cells in [{}, {}] x [{}, {}], table {} slots)",
                 _frameCount,
                 _directory,
                 static_cast<double>(_settings.voxelSizeMm),
                 static_cast<double>(_settings.originX),
                 static_cast<double>(_settings.originZ),
                 static_cast<double>(_settings.extentX),
                 static_cast<double>(_settings.extentZ),
                 _settings.cellCountX(),
                 _settings.cellCountZ(),
                 _settings.cellMinX(),
                 _settings.cellMaxX(),
                 _settings.cellMinZ(),
                 _settings.cellMaxZ(),
                 _settings.tableSlotCount());
    return true;
}

void WorldProbeRecorder::requestFrame(uint32_t frameIndex)
{
    if (!_bRecording || _bFinished || frameIndex >= _frameCount) {
        return;
    }
    // The automation pacing may name the same recorded frame on several host
    // ticks (a stride, or a tick without a render). The probe captures at most
    // once per recorded frame, and always at the first tick that asked.
    if (frameIndex == _lastRequestedFrame) {
        return;
    }
    _lastRequestedFrame = frameIndex;
    _requestedFrame     = frameIndex;
}

std::optional<uint32_t> WorldProbeRecorder::takeRequestedFrame()
{
    if (!_requestedFrame.has_value()) {
        return std::nullopt;
    }
    const uint32_t frameIndex = *_requestedFrame;
    _requestedFrame.reset();
    return frameIndex;
}

void WorldProbeRecorder::observeUnlitFrame(uint32_t frameIndex)
{
    if (!_bRecording || frameIndex >= _frameCount) {
        return;
    }
    YA_CORE_WARN("[WorldProbe] frame {} was requested on the renderer's first recorded frame, which has no lit output "
                 "yet; it is exported as not observed (-1) instead of as a black measurement",
                 frameIndex);
}

void WorldProbeRecorder::observeFrame(uint32_t frameIndex, WorldProbeFrameObservation observation)
{
    if (!_bRecording || frameIndex >= _frameCount) {
        return;
    }

    const auto& stats = observation.stats;
    // The one-line acceptance: what share of the pixels that have geometry
    // reproject into the ground band, and the band pixel count / world-y range
    // of every pixel. A wrong depth or projection convention cannot produce a
    // high share, so this line is the evidence, not a decoration.
    const double groundShare = stats.validPixels > 0
                                   ? 100.0 * static_cast<double>(stats.groundBandPixels) /
                                         static_cast<double>(stats.validPixels)
                                   : 0.0;
    YA_CORE_INFO("[WorldProbe] frame {}: ground band |y| <= {:.0f} mm holds {}/{} pixels ({:.2f}%), "
                 "y all [{:.4f}, {:.4f}]; grid pixels {} with y [{:.4f}, {:.4f}] mean {:.4f}; {} cells",
                 frameIndex,
                 static_cast<double>(kWorldProbeGroundBandM) * 1000.0,
                 stats.groundBandPixels,
                 stats.validPixels,
                 groundShare,
                 static_cast<double>(stats.validMinY),
                 static_cast<double>(stats.validMaxY),
                 stats.acceptedPixels,
                 static_cast<double>(stats.acceptedMinY),
                 static_cast<double>(stats.acceptedMaxY),
                 static_cast<double>(stats.acceptedMeanY),
                 observation.cells.size());

    if (stats.insertFailures > 0 || stats.touchedOverflow > 0) {
        YA_CORE_WARN("[WorldProbe] frame {}: {} hash insert failures, {} touched-list overflows",
                     frameIndex,
                     stats.insertFailures,
                     stats.touchedOverflow);
    }

    if (stats.validPixels > 0 && groundShare < 50.0) {
        YA_CORE_ERROR("[WorldProbe] frame {}: only {:.2f}% of the pixels with geometry reproject into the ground band "
                      "|y| <= {:.0f} mm (y range [{:.4f}, {:.4f}]) -- the depth/projection convention is wrong",
                      frameIndex,
                      groundShare,
                      static_cast<double>(kWorldProbeGroundBandM) * 1000.0,
                      static_cast<double>(stats.validMinY),
                      static_cast<double>(stats.validMaxY));
    }

    for (const auto& cell : observation.cells) {
        const uint32_t key       = worldProbePackKey(cell.cell);
        auto [it, inserted]      = _lums.try_emplace(key);
        if (inserted) {
            it->second.assign(_frameCount, -1.0f);
        }
        it->second[frameIndex] = cell.lum;

        auto [spreadIt, spreadInserted] = _spreads.try_emplace(key);
        if (spreadInserted) {
            spreadIt->second.assign(_frameCount, -1.0f);
        }
        spreadIt->second[frameIndex] = cell.maxLum - cell.minLum;
    }
}

void WorldProbeRecorder::setDrainSink(std::function<void()> sink)
{
    _drainSink = std::move(sink);
}

void WorldProbeRecorder::clearDrainSink()
{
    _drainSink = nullptr;
}

bool WorldProbeRecorder::finishRecording()
{
    if (!_bRecording || _bFinished) {
        return false;
    }
    _bFinished = true;

    // The last captured frame may still be in flight: no further frame was
    // rendered for the pass to consume it at graph-build time.
    if (_drainSink) {
        _drainSink();
    }

    _bRecording = false;
    _requestedFrame.reset();
    _bCompleted          = true;
    _completedDirectory  = _directory;
    _completedFrameCount = _frameCount;

    std::string path;
    const bool  bWritten = writeJson(path);
    if (bWritten) {
        YA_CORE_INFO("[WorldProbe] wrote {}", path);
    }
    else {
        YA_CORE_ERROR("[WorldProbe] could not write voxels.json under {}", _directory);
    }
    return bWritten;
}

bool WorldProbeRecorder::writeJson(std::string& outPath)
{
    if (_directory.empty() || _frameCount == 0) {
        return false;
    }

    struct ExportCell
    {
        glm::i32vec3              cell{0};
        const std::vector<float>* lums    = nullptr;
        const std::vector<float>* spreads = nullptr;
    };

    std::vector<ExportCell> cells;
    cells.reserve(_lums.size());
    uint32_t varyingCells = 0;
    for (const auto& [key, lums] : _lums) {
        float    minObserved = 0.0f;
        float    maxObserved = 0.0f;
        uint32_t observed    = 0;
        for (const float lum : lums) {
            if (lum < 0.0f) {
                continue;
            }
            minObserved = observed == 0 ? lum : std::min(minObserved, lum);
            maxObserved = observed == 0 ? lum : std::max(maxObserved, lum);
            ++observed;
        }
        if (observed >= 2 && maxObserved > minObserved) {
            ++varyingCells;
        }
        const auto spreadIt  = _spreads.find(key);
        const auto* spreads  = spreadIt == _spreads.end() ? nullptr : &spreadIt->second;
        cells.push_back(ExportCell{.cell = worldProbeUnpackKey(key), .lums = &lums, .spreads = spreads});
    }

    // Deterministic order: a diff of two runs has to be a diff of the data, not
    // of hash-table iteration.
    std::sort(cells.begin(), cells.end(), [](const ExportCell& lhs, const ExportCell& rhs)
              {
                  if (lhs.cell.x != rhs.cell.x) {
                      return lhs.cell.x < rhs.cell.x;
                  }
                  if (lhs.cell.z != rhs.cell.z) {
                      return lhs.cell.z < rhs.cell.z;
                  }
                  return lhs.cell.y < rhs.cell.y;
              });

    nlohmann::json root;
    root["voxelSizeMm"] = static_cast<double>(_settings.voxelSizeMm);
    root["origin"]      = nlohmann::json::array(
        {static_cast<double>(_settings.originX), 0.0, static_cast<double>(_settings.originZ)});
    root["frameCount"] = _frameCount;

    nlohmann::json voxels = nlohmann::json::array();
    for (const auto& entry : cells) {
        nlohmann::json lum = nlohmann::json::array();
        for (const float value : *entry.lums) {
            lum.push_back(static_cast<double>(value));
        }
        nlohmann::json spread = nlohmann::json::array();
        if (entry.spreads != nullptr) {
            for (const float value : *entry.spreads) {
                spread.push_back(static_cast<double>(value));
            }
        }
        voxels.push_back(nlohmann::json{
            {"cell", nlohmann::json::array({entry.cell.x, entry.cell.y, entry.cell.z})},
            {"lum", std::move(lum)},
            {"spread", std::move(spread)},
        });
    }
    root["voxels"] = std::move(voxels);

    // Through the VirtualFileSystem, not std::ofstream: a dump path may be a mount
    // spelling (`Content:...`), a relative path resolved against the working root, or
    // a packaged path that must stay inside the package root. Writing the filesystem
    // directly bypasses all three rules and lands the file somewhere else.
    const std::string path =
        (std::filesystem::path(_directory) / "voxels.json").generic_string();
    VirtualFileSystem* vfs = VirtualFileSystem::get();
    if (vfs == nullptr) {
        YA_CORE_ERROR("[WorldProbe] no VirtualFileSystem, cannot write {}", path);
        return false;
    }
    vfs->saveToFile(path, root.dump());
    if (!vfs->isFileExists(path)) {
        YA_CORE_ERROR("[WorldProbe] {} was not written", path);
        return false;
    }
    outPath = path;

    YA_CORE_INFO("[WorldProbe] {} cells over {} frames ({} cells whose luminance varies between frames)",
                 cells.size(),
                 _frameCount,
                 varyingCells);
    return true;
}

} // namespace ya