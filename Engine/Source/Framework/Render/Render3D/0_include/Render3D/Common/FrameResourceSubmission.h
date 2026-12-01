#pragma once

#include "RHI/Core/FrameUploadArena.h"
#include "RHI/Render.h"
#include "Render3D/Common/FrameRecording.h"
#include "Render3D/Common/RenderViewBindingTable.h"

#include <algorithm>
#include <optional>

namespace ya
{

/// The alignment a uniform-block upload must use: the backend uniform-buffer
/// offset alignment, never alignof(T). Vulkan requires
/// minUniformBufferOffsetAlignment and desktop GL requires
/// GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT (256 on Apple GL); alignof is a C++ layout
/// fact and satisfies neither. One function so a stage cannot pick its own.
[[nodiscard]] inline uint32_t uniformUploadAlignment(const IRender* render)
{
    return render != nullptr ? std::max(render->getUniformBufferOffsetAlignment(), 1u) : 1u;
}

/// Open this resource set's View slot table for the live submission token.
/// Same token is idempotent; a new token rewinds live View count.
template <typename Binding>
[[nodiscard]] inline bool beginViewBindingTable(
    RenderViewBindingTable<Binding>& views,
    const FrameRecording&          submission)
{
    if (!submission.isRecording()) {
        return false;
    }
    return views.beginSubmission(submission.flightSlot(), submission.frameToken());
}

[[nodiscard]] inline std::optional<FrameUploadArena::Allocation> writeUploadSlice(
    FrameUploadArena& arena,
    uint32_t          flightSlot,
    uint32_t          alignment,
    const void*       data,
    uint32_t          size)
{
    if (alignment == 0 || data == nullptr || size == 0) {
        return std::nullopt;
    }
    auto slice = arena.allocate(flightSlot, size, alignment);
    if (!slice.has_value() || !slice->write(data, size)) {
        return std::nullopt;
    }
    return slice;
}

[[nodiscard]] inline std::optional<FrameUploadArena::Allocation> writeUploadSlice(
    FrameRecording& submission,
    uint32_t          alignment,
    const void*       data,
    uint32_t          size)
{
    auto slice = submission.allocateUpload(size, alignment);
    if (!slice.has_value() || !slice->write(data, size)) {
        return std::nullopt;
    }
    return slice;
}

} // namespace ya
