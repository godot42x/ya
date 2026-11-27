#include "GameRuntime/Automation/ImageFileWriter.h"

#include "Core/Log.h"
#include "Core/System/VirtualFileSystem.h"

#include "stb_image_write.h"

#include <filesystem>

namespace ya
{

bool writePngFile(const std::string&   virtualPath,
                  uint32_t             width,
                  uint32_t             height,
                  const unsigned char* rgba,
                  std::string&         error)
{
    if (width == 0 || height == 0 || rgba == nullptr) {
        error = "nothing to encode";
        return false;
    }
    // clang-format off
    // vfs-exempt: stb_image_write only accepts a physical path, and this is where
    // translatePath turns the caller's path into one.
    // clang-format on
    const VirtualFileSystem* vfs = VirtualFileSystem::get();
    if (vfs == nullptr) {
        error = "no virtual file system";
        return false;
    }
    const std::filesystem::path physical = vfs->translatePath(virtualPath);
    if (physical.empty()) {
        error = "path does not resolve to a location on disk: " + virtualPath;
        return false;
    }

    std::error_code ec;
    // vfs-exempt: the physical parent of an already-translated path
    if (physical.has_parent_path() && !std::filesystem::exists(physical.parent_path(), ec)) {
        // vfs-exempt: same translated directory, created so the encoder can open the file
        std::filesystem::create_directories(physical.parent_path(), ec);
        if (ec) {
            error = "could not create " + physical.parent_path().string() + ": " + ec.message();
            return false;
        }
    }

    // vfs-exempt: stb_image_write only accepts a physical path (translated above)
    if (stbi_write_png(physical.string().c_str(), static_cast<int>(width), static_cast<int>(height), 4,
                       rgba, static_cast<int>(width) * 4) == 0) {
        error = "could not encode " + virtualPath;
        return false;
    }
    YA_CORE_INFO("wrote image {} ({}x{})", virtualPath, width, height);
    return true;
}

} // namespace ya
