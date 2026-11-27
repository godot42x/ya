#pragma once

#include "RHI/Core/Image.h"

#include <string>

namespace ya
{

struct IRender;
struct IImage;

/// Write one image into the given png path at its own resolution.
///
/// A diagnostic path, not a per-frame one: it waits for the GPU, copies through
/// an isolated command buffer and maps a readback buffer. Targets that are not
/// 8-bit colour are reduced to 8 bits with the range the format implies (unorm
/// and float both read as 0..1); depth stays the raw value rather than being
/// linearised into a distance, because "what the buffer holds" is the question.
/// layerIndex selects the array layer to read; a slot whose view resolves to one
/// cascade or one cube face reads that layer. Reading layer 0 for everything
/// makes distinct targets look identical.
bool writeImageToPng(IRender& render, IImage& image, EImageAspect::T aspect,
                     const std::string& pngPath, std::string& error,
                     uint32_t layerIndex = 0);

} // namespace ya
