#pragma once

#include "Core/Api.h"
#include "Core/FName.h"
#include "Core/System/System.h"

#include "Core/Delegate.h"
#include "Core/Log.h"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>


struct VirtualFileSystem;

namespace ya
{
using VFS = VirtualFileSystem;

/// One registered mount. A mount is a root plus the two facts the rest of the engine
/// needs from it: how deep it sits in the tree and whether it may be written. Order is
/// not nesting: `ProjectContent` (0) is inside `Project` (1) and both are inside nothing
/// else, while `Engine` (2) is a separate tree. The number decides which spelling is
/// canonical when two roots are the same length, and the order in which a scan visits.
struct FMountPoint
{
    std::filesystem::path root;
    int32_t               order    = 0;
    bool                  readOnly = false;
};

/// Why a declared spelling could not be read. `None` means it is readable.
enum class ESpellingIssue : uint8_t
{
    None = 0,
    MissingMount,   // no mount name, or a disk path instead of a spelling
    Malformed,      // a mount name with an unreadable form; `corrected` says how to write it
    OutsideMount,   // a readable form that climbs out of every mount root
};

/// One spelling resolved against the mount table.
/// `canonical` is the deepest spelling for the file, so an index only ever stores that.
struct FSpellingResolution
{
    ESpellingIssue issue = ESpellingIssue::None;
    FName          mount;
    std::string    relative;  // mount-relative tail, no leading slash
    std::string    canonical; // `<mount>://<relative>`, empty when issue != None
    std::string    corrected; // the readable form, set when issue == Malformed
};

// The three mounts a project reads through. They are names, not a table: the table
// lives in the VFS, and `mountProjectRoots` is the only place that fills it for a project.
inline constexpr std::string_view kProjectMountName        = "Project";
inline constexpr std::string_view kProjectContentMountName = "ProjectContent";
inline constexpr std::string_view kEngineMountName         = "Engine";

/// Register the mounts a project reads through: `Project://` the project root,
/// `ProjectContent://` its content directory, `Engine://` the engine tree (read-only).
/// Returns the roots a scan should walk, the content root first. The engine tree is
/// skipped when the content root already lives inside it, so one file never gets two
/// mounts to be found through.
YA_CORE_API std::vector<std::filesystem::path> mountProjectRoots(VirtualFileSystem& vfs,
                                                          const std::filesystem::path& projectRoot,
                                                          const std::filesystem::path& engineRoot = {});
}


struct VirtualFileSystem
{
    using stdpath = std::filesystem::path;

  private:
    static VirtualFileSystem* instance;

    /// One canonical physical form for roots/mounts so translatePath() output
    /// does not depend on how the path was provided (e.g. symlinked temp dirs:
    /// /var -> /private/var on macOS).
    static stdpath normalizePhysicalPath(const stdpath& path)
    {
        std::error_code ec;
        const stdpath canonicalPath = std::filesystem::weakly_canonical(path, ec);
        return ec ? path.lexically_normal() : canonicalPath;
    }

    stdpath workingRoot;

    std::unordered_map<ya::FName, ya::FMountPoint> mountPoints;  // mount name -> root and its facts
    std::unordered_map<ya::FName, stdpath>         pluginMounts; // plugin name -> root

    Delegate<void(const std::string& filepath)>                     onFileAlreadyExistsOnSave;
    Delegate<void(const std::string& filepath, size_t bytesLoaded)> onFileLoaded;

  public:
    MulticastDelegate<void()> onMountPointChanged;

  public:
    static YA_CORE_API void              init();
    static YA_CORE_API VirtualFileSystem* get();

    VirtualFileSystem()
    {
        workingRoot = normalizePhysicalPath(std::filesystem::current_path());
    }

    const stdpath& getWorkingRoot() const { return workingRoot; }

    // The table is a query target, not a container to hand out: callers get a pointer to a
    // mount and never a copy of its root. A returned pointer is valid until the next mount
    // change, which is why every reader takes it and uses it in the same statement.
    const ya::FMountPoint* getMountPoint(const ya::FName& mountName) const
    {
        const auto it = mountPoints.find(mountName);
        return it == mountPoints.end() ? nullptr : &it->second;
    }
    const ya::FMountPoint* getMountPoint(std::string_view mountName) const
    {
        return getMountPoint(ya::FName(mountName));
    }
    const ya::FMountPoint* getMountPoint(const char* mountName) const
    {
        return getMountPoint(std::string_view(mountName));
    }

    // Every mount, deepest first: `order` is the depth fact, so iteration order is the
    // spelling rule and the scan order at once. A caller that wants "the mounts a project
    // reads" reads this list instead of re-deriving one from root names.
    [[nodiscard]] std::vector<std::pair<ya::FName, const ya::FMountPoint*>> mountsInOrder() const
    {
        std::vector<std::pair<ya::FName, const ya::FMountPoint*>> mounts;
        mounts.reserve(mountPoints.size());
        for (const auto& entry : mountPoints) {
            mounts.emplace_back(entry.first, &entry.second);
        }
        std::ranges::sort(mounts, [](const auto& a, const auto& b) {
            if (a.second->order != b.second->order) {
                return a.second->order < b.second->order;
            }
            return a.second->root.generic_string() > b.second->root.generic_string();
        });
        return mounts;
    }

    // Register custom mount point: "MyData" -> "path/to/data"
    void mount(const ya::FName& mountName, const stdpath& physicalPath, int32_t order = 0, bool readOnly = false)
    {
        mountPoints[mountName] = ya::FMountPoint{normalizePhysicalPath(physicalPath), order, readOnly};
        YA_CORE_INFO("VirtualFileSystem::mount - Mounted {} -> {}", mountName, mountPoints[mountName].root.string());
        onMountPointChanged.broadcast();
    }
    void mount(std::string_view mountName, const stdpath& physicalPath, int32_t order = 0, bool readOnly = false)
    {
        mount(ya::FName(mountName), physicalPath, order, readOnly);
    }
    void mount(const char* mountName, const stdpath& physicalPath, int32_t order = 0, bool readOnly = false)
    {
        mount(std::string_view(mountName), physicalPath, order, readOnly);
    }

    void mountPlugin(const ya::FName& mountName, const stdpath& physicalPath)
    {
        pluginMounts[mountName] = physicalPath;
        mount(mountName, physicalPath);
        YA_CORE_INFO("VirtualFileSystem::mountPlugin - Mounted {} -> {}", mountName, physicalPath.string());
    }
    void mountPlugin(std::string_view mountName, const stdpath& physicalPath)
    {
        mountPlugin(ya::FName(mountName), physicalPath);
    }
    void mountPlugin(const char* mountName, const stdpath& physicalPath)
    {
        mountPlugin(std::string_view(mountName), physicalPath);
    }
    void unmountPlugin(const ya::FName& mountName)
    {
        pluginMounts.erase(mountName);
    }
    void unmountPlugin(std::string_view mountName)
    {
        unmountPlugin(ya::FName(mountName));
    }
    void unmountPlugin(const char* mountName)
    {
        unmountPlugin(std::string_view(mountName));
    }

    // Unmount a mount point
    void unmount(const ya::FName& mountName)
    {
        mountPoints.erase(mountName);
    }
    void unmount(std::string_view mountName)
    {
        unmount(ya::FName(mountName));
    }
    void unmount(const char* mountName)
    {
        unmount(std::string_view(mountName));
    }

    // from abs path to VFS mounted path?
    // stdpath resolvePath(std::string_view absPath) const
    // {
    //     auto abs = stdpath(absPath);
    //     if (abs.is_absolute() == false) {
    //         return abs;
    //     }

    //     if (abs.string().starts_with(projectRoot.string())) {
    //         return abs.relative_path();
    //     }

    //     return abs;
    // }

    auto relativeTo(std::string_view path, const stdpath& to) const
    {
        auto p = stdpath(path);
        return std::filesystem::relative(p, to);
    }

    YA_CORE_API stdpath translatePath(std::string_view virtualPath) const;
    YA_CORE_API std::string toVfsPath(std::string_view path) const;

    /// Read one declared spelling against this table: `<mount>://<relative>`, one form only.
    /// The canonical form is the deepest mount, so `Project://Content/x` reads as
    /// `ProjectContent://x`. A wrong form is reported with the readable one; it is not
    /// repaired, because a guess turns a typo into a different file.
    ///
    /// This reads spellings, not disk paths: `C:/Work/x.png` is a path, so it answers
    /// `MissingMount` instead of reading `C` as a mount. Disk paths go through `toVfsPath`.
    /// A spelling that climbs out of every mount root is `OutsideMount`, not a success.
    YA_CORE_API ya::FSpellingResolution resolveSpelling(std::string_view spelling) const;


    YA_CORE_API std::vector<uint8_t> loadFileToMemory(std::string_view filepath) const;
    YA_CORE_API bool                 readFileToString(std::string_view filepath, std::string& output) const;

    bool isFileExists(const std::string& filepath) const
    {
        return std::filesystem::exists(translatePath(filepath));
    }
    bool isDirectoryExists(const std::string& filepath) const
    {
        return std::filesystem::is_directory(translatePath(filepath));
    }

    void saveToFile(std::string_view filepath, const std::string& data) const
    {
        auto fp = translatePath(filepath);

        if (std::filesystem::is_directory(fp.parent_path()) == false)
        {
            std::filesystem::create_directories(fp.parent_path());
        }
        if (std::filesystem::exists(fp))
        {
            std::filesystem::remove(fp);
        }

        std::ofstream file(fp.c_str(), std::ios::binary);
        if (!file.is_open())
        {
            YA_CORE_ERROR("VirtualFileSystem::saveToFile - Failed to open file for writing: {}", filepath);
            return;
        }
        file.write(data.data(), data.size());
        file.close();
    }
};
