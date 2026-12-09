#pragma once

#include <cstdint>

namespace ya
{

class CommandBuffer;

/// What one completed recording produced: the command buffer the host submits,
/// and the identity of the recording it belongs to.
///
/// The recording result is a value rather than a bare command-buffer pointer
/// because "did anything get recorded" and "which recording is this" are the
/// questions the host actually asks. A null command buffer is not an error: it
/// means the recording was refused (unpresentable surface, no live submission,
/// or a recording that could not be sealed), and the host then submits an empty
/// frame, which still legalizes the acquired image.
///
/// flightSlot and frameToken are that recording's identity, not new state to
/// store: they name the fence slot and the submission serial that the kept
/// resources are bound to.
struct RecordedFrame
{
    CommandBuffer* commandBuffer = nullptr;
    uint32_t        flightSlot    = 0;
    uint64_t        frameToken    = 0;
    /// True when this frame was skipped because a staged backend switch was applied at its
    /// boundary. It is not an error and not the same as a refused recording: the frame produced
    /// nothing because the device it would have recorded against was replaced, and the next frame
    /// starts from state that belongs to the device actually running.
    bool            bSkippedForBackendSwitch = false;

    [[nodiscard]] bool valid() const { return commandBuffer != nullptr; }
};

} // namespace ya
