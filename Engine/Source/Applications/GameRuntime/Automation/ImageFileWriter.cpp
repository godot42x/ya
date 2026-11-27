#include "GameRuntime/Automation/ImageFileWriter.h"

#include "Core/Log.h"
#include "Core/System/VirtualFileSystem.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace ya
{

namespace
{

void appendToBuffer(void* context, void* data, int size)
{
    auto* out = static_cast<std::string*>(context);
    out->append(static_cast<const char*>(data), static_cast<size_t>(size));
}

} // namespace

bool writePngFile(const std::string& virtualPath, const ImagePixels& image, std::string& error)
{
    if (image.width == 0 || image.height == 0 || image.data == nullptr) {
        error = "nothing to encode";
        return false;
    }
    if (image.channels != 4) {
        error = "only RGBA8 images are written today";
        return false;
    }

    std::string encoded;
    const int stride = image.strideBytes != 0 ? image.strideBytes : static_cast<int>(image.width * image.channels);
    if (stbi_write_png_to_func(appendToBuffer, &encoded, static_cast<int>(image.width),
                               static_cast<int>(image.height), static_cast<int>(image.channels),
                               image.data, stride) == 0) {
        error = "could not encode " + virtualPath;
        return false;
    }

    const VirtualFileSystem* vfs = VirtualFileSystem::get();
    if (vfs == nullptr) {
        error = "no virtual file system";
        return false;
    }
    if (!vfs->saveToFile(virtualPath, encoded)) {
        error = "could not write " + virtualPath;
        return false;
    }
    YA_CORE_INFO("wrote image {} ({}x{})", virtualPath, image.width, image.height);
    return true;
}

} // namespace ya
