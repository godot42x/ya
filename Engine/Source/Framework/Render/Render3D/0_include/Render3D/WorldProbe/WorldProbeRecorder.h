#pragma once

#include "Core/Api.h"
#include "Render3D/WorldProbe/WorldProbeTypes.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ya
{

/// The CPU half of the world-space voxel probe: one per process, because a
/// recording is a run-level fact and the frames it observes are spread across
/// many View recordings.
///
/// Lifecycle (automation-driven, in this order):
///   beginRecording(dir, frameCount)  -- arms it; false when config says off
///   requestFrame(index)              -- before the frame with that index renders
///   observeFrame(index, observation) -- after the GPU readback of that frame
///   finishRecording()                -- final drain + `<dir>/voxels.json`
///
/// Nothing here allocates GPU memory; the render-side pass does, and it only
/// does so once a frame has actually been requested.
class YA_RENDER_3D_API WorldProbeRecorder
{
  public:
    static WorldProbeRecorder& get();

    WorldProbeRecorder()                                     = default;
    WorldProbeRecorder(const WorldProbeRecorder&)            = delete;
    WorldProbeRecorder& operator=(const WorldProbeRecorder&) = delete;

    // -- automation side -------------------------------------------------
    bool beginRecording(std::string directory, uint32_t frameCount);
    void requestFrame(uint32_t frameIndex);
    /// Drains the last capture through the registered sink and writes the JSON.
    /// Returns true when a document was written by this call.
    bool finishRecording();
    [[nodiscard]] bool     isRecording() const { return _bRecording; }
    [[nodiscard]] uint32_t frameCount() const { return _frameCount; }

    // -- render side -----------------------------------------------------
    [[nodiscard]] const WorldProbeSettings& settings() const { return _settings; }
    /// The frame index an armed capture belongs to, consumed exactly once.
    [[nodiscard]] std::optional<uint32_t> takeRequestedFrame();

    /// Marks a requested frame that was never measured: the renderer's first
    /// recorded frame has no lit output, so it stays at its "not observed" value.
    void observeUnlitFrame(uint32_t frameIndex);

    void observeFrame(uint32_t frameIndex, WorldProbeFrameObservation observation);
    /// The pass that owns the GPU tables registers here so the export can force a
    /// final drain when the recording ends without another rendered frame.
    void setDrainSink(std::function<void()> sink);
    void clearDrainSink();

  private:
    bool writeJson(std::string& outPath);
    void resetState();

    WorldProbeSettings                                   _settings{};
    bool                                                 _bRecording = false;
    bool                                                 _bFinished  = false;
    std::string                                          _directory;
    uint32_t                                             _frameCount = 0;
    /// A finished recording is sticky: the automation keeps ticking after the
    /// last frame landed, and re-arming the same recording would export an empty
    /// document over the real one.
    bool                                                 _bCompleted = false;
    std::string                                          _completedDirectory;
    uint32_t                                             _completedFrameCount = 0;
    std::optional<uint32_t>                              _requestedFrame{};
    uint32_t                                             _lastRequestedFrame = 0xFFFFFFFFu;
    std::unordered_map<uint32_t, std::vector<float>>     _lums;
    /// Per frame, the luminance spread inside the cell (max - min). A cell that
    /// straddles a shadow edge mixes lit and shadowed pixels, and its mean moves
    /// as the camera resamples it -- that is binning noise, not renderer flicker.
    std::unordered_map<uint32_t, std::vector<float>>     _spreads;
    std::function<void()>                                _drainSink;
};

} // namespace ya