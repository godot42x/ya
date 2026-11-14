#include "Core/System/VirtualFileSystem.h"
#include "Core/Log.h"
#include <cctype>
#include "utility.cc/file_utils.h"

VirtualFileSystem *VirtualFileSystem::instance = nullptr;

void VirtualFileSystem::init()
{
    instance = new VirtualFileSystem();
}

VirtualFileSystem* VirtualFileSystem::get()
{
    return instance;
}

namespace
{

// A mount spelling is `<mount>://<relative>`, one form only: `Engine:/x` and
// `Engine:x` are mistakes the caller reports, not variants the file layer guesses
// at. A path with no `://` is either a plain relative path or an absolute one.
std::pair<ya::FName, std::filesystem::path> splitMountedPath(std::string_view normalizedPath)
{
    const auto mountSeparator = normalizedPath.find("://");
    if (mountSeparator != std::string::npos && mountSeparator > 0) {
        return {
            ya::FName(normalizedPath.substr(0, mountSeparator)),
            std::filesystem::path(normalizedPath.substr(mountSeparator + 3)),
        };
    }

    return {ya::FName{}, std::filesystem::path{}};
}

std::filesystem::path absoluteNormalized(const std::filesystem::path& path)
{
    std::error_code ec;
    const std::filesystem::path absolute = std::filesystem::absolute(path, ec);
    return (ec ? path : absolute).lexically_normal();
}

// Component-wise containment: `/a/b` contains `/a/bc`, not `/a/bc/d`.
// Path containment by component, so `/Content2` is not "inside" `/Content`. A candidate
// that climbs out (`lexically_relative` starting with `..`) or lives on another root name
// is outside. This is the one place the rule lives: `translatePath`, `toVfsPath` and
// `resolveSpelling` all ask it instead of comparing strings.
bool isWithin(const std::filesystem::path& root, const std::filesystem::path& candidate)
{
    const std::filesystem::path relative = candidate.lexically_relative(root);
    if (relative.empty()) {
        return false;
    }
    const auto first = relative.begin();
    return first == relative.end() || *first != "..";
}

// The canonical spelling is the deepest mount that contains the file, and `order`
// breaks a tie between roots of the same length: `Project://Content/x` is stored as
// `ProjectContent://x`, because that is the root the file actually lives under.
// The canonical spelling is the deepest mount that contains the file, and `order`
// breaks a tie between roots of the same length: `Project://Content/x` is stored as
// `ProjectContent://x`, because that is the root the file actually lives under.
std::string deepestSpelling(const VirtualFileSystem& vfs, const std::filesystem::path& resolved)
{
    std::string deepest;
    std::size_t deepestLength = 0;
    int32_t     deepestOrder  = 0;
    std::filesystem::path deepestRoot;
    for (const auto& [name, mount] : vfs.mountsInOrder()) {
        if (!isWithin(mount->root, resolved)) {
            continue;
        }
        const std::size_t rootLength = mount->root.native().size();
        if (rootLength < deepestLength) {
            continue;
        }
        if (rootLength == deepestLength && !deepest.empty() && mount->order >= deepestOrder) {
            continue;
        }
        const std::filesystem::path relative = resolved.lexically_relative(mount->root);
        if (relative.empty()) {
            continue;
        }
        const std::string relativeText = relative.generic_string();
        deepest.clear();
        deepest.reserve(name.toString().size() + 3 + relativeText.size());
        deepest.append(name.toString()).append("://").append(relativeText);
        deepestRoot   = mount->root;
        deepestLength = rootLength;
        deepestOrder  = mount->order;
    }
    return deepest;
}

// The engine directory a project reads `Engine://` through: the mount wins when a
// bootstrap already registered one, otherwise the working tree is the workspace.
// The engine directory a project reads `Engine://` through: the mount wins when a
// bootstrap already registered one, otherwise the working tree is the workspace.
std::filesystem::path engineRootDirectory()
{
    if (const VirtualFileSystem* vfs = VirtualFileSystem::get()) {
        if (const ya::FMountPoint* mounted = vfs->getMountPoint(ya::kEngineMountName)) {
            return mounted->root;
        }
    }
    std::error_code ec;
    const std::filesystem::path fromWorking = std::filesystem::current_path(ec) / "Engine";
    if (ec || !std::filesystem::is_directory(fromWorking, ec) || ec) {
        return {};
    }
    return fromWorking;
}

} // namespace

std::vector<std::filesystem::path> ya::mountProjectRoots(VirtualFileSystem& vfs,
                                                        const std::filesystem::path& projectRoot,
                                                        const std::filesystem::path& engineRoot)
{
    std::vector<std::filesystem::path> roots;
    if (projectRoot.empty()) {
        return roots;
    }

    // Canonical disk paths go in and come back: the scan keys files by their physical form,
    // and a symlinked temp root must not produce two keys for one file.
    std::error_code ec;
    const std::filesystem::path project = absoluteNormalized(std::filesystem::weakly_canonical(projectRoot, ec));
    vfs.mount(ya::kProjectMountName, project, 1);

    const std::filesystem::path content = absoluteNormalized(std::filesystem::weakly_canonical(project / "Content", ec));
    if (std::filesystem::is_directory(content, ec) && !ec) {
        vfs.mount(ya::kProjectContentMountName, content, 0);
        roots.push_back(content);
    }
    else {
        // No content directory yet: the project root is what a scan can read.
        roots.push_back(project);
    }

    const std::filesystem::path engine = engineRoot.empty() ? engineRootDirectory()
                                                           : absoluteNormalized(std::filesystem::weakly_canonical(engineRoot, ec));
    if (!engine.empty() && !isWithin(engine, roots.front())) {
        vfs.mount(ya::kEngineMountName, engine, 2, true);
        roots.push_back(engine);
    }
    return roots;
}

ya::FSpellingResolution VirtualFileSystem::resolveSpelling(std::string_view spelling) const
{
    ya::FSpellingResolution resolution;

    const auto separator = spelling.find(':');
    if (separator == std::string_view::npos) {
        resolution.issue = ya::ESpellingIssue::MissingMount;
        return resolution;
    }

    // A disk path is not a declared spelling: `C:/Work/x.png` would otherwise read as mount
    // `C` with an unreadable tail and get a "write C://Work/x.png" suggestion.
    const bool isDiskPath = separator == 1 && std::isalpha(static_cast<unsigned char>(spelling[0])) != 0 &&
                            spelling.size() > 2 && (spelling[2] == '/' || spelling[2] == '\\');
    if (isDiskPath) {
        resolution.issue = ya::ESpellingIssue::MissingMount;
        return resolution;
    }

    const std::string_view name = spelling.substr(0, separator);
    const std::string_view tail = spelling.substr(separator + 1);
    if (!tail.starts_with("//")) {
        const std::size_t first = tail.find_first_not_of("/\\");
        const std::string_view rest = first == std::string_view::npos ? std::string_view{} : tail.substr(first);
        resolution.issue = ya::ESpellingIssue::Malformed;
        resolution.corrected.reserve(name.size() + 3 + rest.size());
        resolution.corrected.append(name).append("://").append(rest);
        return resolution;
    }

    const ya::FMountPoint* mount = getMountPoint(name);
    if (mount == nullptr) {
        resolution.issue = ya::ESpellingIssue::MissingMount;
        return resolution;
    }

    const std::filesystem::path resolved = (mount->root / std::filesystem::path(tail.substr(2))).lexically_normal();
    if (!isWithin(mount->root, resolved)) {
        resolution.issue = ya::ESpellingIssue::OutsideMount;
        return resolution;
    }

    const std::string canonical = deepestSpelling(*this, resolved);
    if (canonical.empty()) {
        // The tail normalised outside every root: an empty mount here would let a caller
        // treat the read as a success.
        resolution.issue = ya::ESpellingIssue::OutsideMount;
        return resolution;
    }

    resolution.mount     = ya::FName(name);
    resolution.relative  = resolved.lexically_relative(mount->root).generic_string();
    resolution.canonical = canonical;
    return resolution;
}

std::filesystem::path VirtualFileSystem::translatePath(std::string_view virtualPath) const
{
    // The common case needs no copy: normalise backslashes only when one is present.
    std::string      storage;
    std::string_view normalizedPath = virtualPath;
    if (virtualPath.find('\\') != std::string_view::npos) {
        storage.assign(virtualPath);
        std::replace(storage.begin(), storage.end(), '\\', '/');
        normalizedPath = storage;
    }

    const stdpath inputPath(normalizedPath);
    if (inputPath.is_absolute()) {
        return inputPath.lexically_normal();
    }

    if (const auto [mountName, physicalPath] = splitMountedPath(normalizedPath); mountName.isValid()) {
        if (const ya::FMountPoint* mount = getMountPoint(mountName)) {
            // A spelling only reads inside its own root: `ProjectContent://../x` would
            // otherwise leave the project. Outside means "no such file", not an escape.
            const stdpath candidate = (mount->root / physicalPath).lexically_normal();
            return isWithin(mount->root, candidate) ? candidate : stdpath{};
        }
    }

    const stdpath candidate = (workingRoot / stdpath(normalizedPath)).lexically_normal();
    return isWithin(workingRoot, candidate) ? candidate : stdpath{};
}

std::string VirtualFileSystem::toVfsPath(std::string_view path) const
{
    if (path.empty()) {
        return {};
    }

    std::string      storage;
    std::string_view normalized = path;
    if (path.find('\\') != std::string_view::npos) {
        storage.assign(path);
        std::replace(storage.begin(), storage.end(), '\\', '/');
        normalized = storage;
    }

    const std::filesystem::path inputPath(normalized);
    if (!inputPath.is_absolute()) {
        return std::string(normalized);
    }

    // `absolute()` depends on the caller, not on a mount: compute it once, outside the loop.
    std::error_code ec;
    const std::filesystem::path absoluteInput = std::filesystem::absolute(inputPath, ec).lexically_normal();
    if (ec) {
        return std::string(normalized);
    }

    const ya::FMountPoint* bestMount     = nullptr;
    std::string            bestName;
    std::string            bestRelative;
    std::size_t            bestLength = 0;
    int32_t                bestOrder  = 0;
    for (const auto& [name, mount] : mountsInOrder()) {
        if (!isWithin(mount->root, absoluteInput)) {
            continue;
        }
        const std::size_t rootLength = mount->root.native().size();
        if (bestMount != nullptr) {
            if (rootLength < bestLength || (rootLength == bestLength && mount->order >= bestOrder)) {
                continue;
            }
        }
        const std::filesystem::path relative = absoluteInput.lexically_relative(mount->root);
        if (relative.empty()) {
            continue;
        }
        bestMount    = mount;
        bestName     = name.toString();
        bestRelative = relative.generic_string();
        bestLength   = rootLength;
        bestOrder    = mount->order;
    }
    if (bestMount == nullptr) {
        return std::string(normalized);
    }

    std::string result;
    result.reserve(bestName.size() + 3 + bestRelative.size());
    result.append(bestName).append("://").append(bestRelative);
    return result;
}
std::vector<uint8_t> VirtualFileSystem::loadFileToMemory(std::string_view filepath) const
{
    std::string fullPath = translatePath(filepath).string();
    auto        ret      = ut::file::read_all(fullPath);
    if (!ret) {
        YA_CORE_ERROR("Failed to read file: {}", fullPath);
        return {};
    }
    std::string& data = ret.value();
    return std::vector<uint8_t>(data.begin(), data.end());
}


bool VirtualFileSystem::readFileToString(std::string_view filepath, std::string &output) const
{
    std::filesystem::path fullPath = translatePath(filepath);

    auto opt = ut::file::read_all(fullPath);
    if (!opt) {
        YA_CORE_ERROR("Failed to read file: {}", std::filesystem::absolute(fullPath).string());
        return false;
    }
    output = *opt;
    return true;
}
