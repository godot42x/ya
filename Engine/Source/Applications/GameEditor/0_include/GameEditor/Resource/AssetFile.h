#pragma once

#include "Core/Base.h"
#include "Core/System/VirtualFileSystem.h"

namespace ya
{


struct FAssetFile
{
    std::string _filepath;
    std::string _filename;
    std::string _extension;

    static constexpr uint32_t MAGIC_NUMBER = 0xDEADBEEF; // Optional: for simple file validation
    std::string               fileType;

    std::string _data; // Optional: raw file data for in-memory assets

    FAssetFile() = default;

    explicit FAssetFile(std::string_view filepath)
        : _filepath(filepath)
    {
        parseFilepath();
    }

  private:
    void parseFilepath()
    {
        size_t lastSlash = _filepath.find_last_of("/\\");
        size_t lastDot   = _filepath.find_last_of('.');

        if (lastSlash != std::string::npos) {
            _filename = _filepath.substr(lastSlash + 1, lastDot - lastSlash - 1);
        }
        else {
            _filename = _filepath.substr(0, lastDot);
        }

        if (lastDot != std::string::npos) {
            _extension = _filepath.substr(lastDot + 1);
        }
        else {
            _extension.clear();
        }
    }

  public:
    /// Serialize the header through the VFS door (the same save path every asset write uses). The byte layout is
    /// unchanged from the old raw stream: just the MAGIC_NUMBER prefix.
    bool writeToFile() const
    {
        const std::string buffer(reinterpret_cast<const char*>(&MAGIC_NUMBER), sizeof(MAGIC_NUMBER));
        VirtualFileSystem* vfs = VirtualFileSystem::get();
        return vfs != nullptr && vfs->saveToFile(_filepath, buffer);
    }
};

} // namespace ya