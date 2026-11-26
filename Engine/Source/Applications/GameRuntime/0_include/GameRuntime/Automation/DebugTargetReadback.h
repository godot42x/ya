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
bool writeImageToPng(IRender& render, IImage& image, EImageAspect::T aspect,
                     const std::string& pngPath, std::string& error);

} // namespace ya
