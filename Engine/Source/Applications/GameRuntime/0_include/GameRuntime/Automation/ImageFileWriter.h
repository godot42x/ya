#pragma once

#include <cstdint>
#include <string>

namespace ya
{

/// A borrowed view of pixels: the caller keeps ownership, the writer only reads.
struct ImagePixels
{
    uint32_t    width    = 0;
    uint32_t    height   = 0;
    uint32_t    channels = 4;   // 4 = RGBA8
    const void* data     = nullptr;
    int         strideBytes = 0; // 0 = tightly packed
};

/// Encode and write a PNG to a virtual path.
///
/// The buffer is the entire interface: no caller spells a physical path, and the
/// encoder never sees one either -- it fills a memory buffer that
/// `VirtualFileSystem::saveToFile` then writes, so mounts and the package
/// boundary apply to images exactly as they do to every other file.
bool writePngFile(const std::string& virtualPath, const ImagePixels& image, std::string& error);

} // namespace ya
