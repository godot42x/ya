#pragma once

#include <cstdint>
#include <string>

namespace ya
{

/// The one place that hands a physical path to a third-party image encoder.
///
/// stb_image_write only accepts a filename, so the path has to be resolved to a
/// physical one first: doing that here keeps `VirtualFileSystem::translatePath`
/// (mount points, the package boundary) in charge of the answer. Everything else
/// asks this function instead of calling stb or the filesystem itself.
bool writePngFile(const std::string& virtualPath,
                  uint32_t           width,
                  uint32_t           height,
                  const unsigned char* rgba,
                  std::string&       error);

} // namespace ya
