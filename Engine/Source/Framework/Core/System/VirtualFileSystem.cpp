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
        return candidate == root;
    }
    const auto first = relative.begin();
    return first == relative.end() || *first != "..";
}

std::filesystem::path canonicalRoot(const std::filesystem::path& path)
{
    std::error_code ec;
    const std::filesystem::path canonical = std::filesystem::weakly_canonical(path, ec);
    return absoluteNormalized(ec ? path : canonical);
}

std::string deepestSpellingPath(const VirtualFileSystem& vfs, const std::filesystem::path& resolved)
{
    std::string deepest;
    std::size_t deepestLength = 0;
    int32_t     deepestOrder  = 0;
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
        deepest.clear();
        deepest.append(name.toString()).append("://").append(relative.generic_string());
        deepestLength = rootLength;
        deepestOrder  = mount->order;
    }
    return deepest;
}

} // namespace

std::vector<std::filesystem::path> ya::mountProjectMounts(VirtualFileSystem& vfs,
                                                         const std::filesystem::path& projectRoot,
                                                         const std::filesystem::path& contentRoot,
                                                         const std::filesystem::path& engineRoot)
{
    std::vector<std::filesystem::path> roots;
    if (projectRoot.empty()) {
        return roots;
    }

    const std::filesystem::path project = canonicalRoot(projectRoot);
    vfs.mount(ya::kProjectMountName, project, 1);

    const std::filesystem::path content = contentRoot.empty() ? std::filesystem::path{} : canonicalRoot(contentRoot);
    if (!content.empty() && std::filesystem::is_directory(content)) {
        vfs.mount(ya::kProjectContentMountName, content, 0);
        roots.push_back(content);
    }
    else {
        roots.push_back(project);
    }

    const std::filesystem::path engine = engineRoot.empty() ? std::filesystem::path{} : canonicalRoot(engineRoot);
    if (!engine.empty() && std::filesystem::is_directory(engine) && !isWithin(engine, roots.front())) {
        vfs.mount(ya::kEngineMountName, engine, 2, true);
        roots.push_back(engine);
    }
    return roots;
}

ya::FSpellingResolution VirtualFileSystem::resolveSpelling(std::string_view spelling) const
{
    const ya::FPathParseResult parsed = ya::FPath::parse(spelling);
    ya::FSpellingResolution    resolution;
    resolution.issue     = parsed.issue;
    resolution.corrected = parsed.corrected;
    if (parsed.issue != ya::EPathIssue::None) {
        return resolution;
    }

    const ya::FMountPoint* mount = getMountPoint(parsed.path.mount);
    if (mount == nullptr) {
        resolution.issue = ya::EPathIssue::MissingMount;
        return resolution;
    }

    if (parsed.path.relative.empty()) {
        resolution.path = parsed.path;
        return resolution;
    }

    const std::filesystem::path resolved = (mount->root / parsed.path.relative).lexically_normal();
    if (!isWithin(mount->root, resolved)) {
        resolution.issue = ya::EPathIssue::OutsideMount;
        return resolution;
    }

    const std::string canonical = deepestSpellingPath(*this, resolved);
    if (canonical.empty()) {
        resolution.issue = ya::EPathIssue::OutsideMount;
        return resolution;
    }

    const ya::FPathParseResult canonicalPath = ya::FPath::parse(canonical);
    if (canonicalPath.issue != ya::EPathIssue::None) {
        resolution.issue = canonicalPath.issue;
        return resolution;
    }
    resolution.path = canonicalPath.path;
    return resolution;
}

std::filesystem::path VirtualFileSystem::translatePath(const ya::FPath& virtualPath) const
{
    if (virtualPath.empty()) {
        return {};
    }
    const ya::FMountPoint* mount = getMountPoint(virtualPath.mount);
    if (mount == nullptr) {
        return {};
    }
    const std::filesystem::path candidate = (mount->root / virtualPath.relative).lexically_normal();
    if (!isWithin(mount->root, candidate)) {
        return {};
    }
    if (!packageRoot.empty() && !isWithin(packageRoot, candidate)) {
        YA_CORE_WARN("VirtualFileSystem: refused packaged path '{}' outside package root '{}'",
                     candidate.string(), packageRoot.string());
        return {};
    }
    return candidate;
}

std::filesystem::path VirtualFileSystem::translatePath(std::string_view virtualPath) const
{
    // Boundary: an absolute disk path is already a file, not a spelling.
    std::string normalizedPath(virtualPath);
    std::replace(normalizedPath.begin(), normalizedPath.end(), '\\', '/');
    const std::filesystem::path inputPath(normalizedPath);
    if (inputPath.is_absolute()) {
        const std::filesystem::path candidate = inputPath.lexically_normal();
        if (!packageRoot.empty() && !isWithin(packageRoot, candidate)) {
            YA_CORE_WARN("VirtualFileSystem: refused packaged path '{}' outside package root '{}'",
                         candidate.string(), packageRoot.string());
            return {};
        }
        return candidate;
    }
    const ya::FPathParseResult parsed = ya::FPath::parse(virtualPath);
    if (parsed.issue == ya::EPathIssue::None) {
        return translatePath(parsed.path);
    }
    if (parsed.issue != ya::EPathIssue::MissingMount) {
        return {};
    }
    // A legacy relative path is still a boundary value; reject climbs here too.
    for (const std::filesystem::path& part : inputPath) {
        if (part == "..") {
            return {};
        }
    }
    const std::filesystem::path candidate = (workingRoot / inputPath).lexically_normal();
    if (!isWithin(workingRoot, candidate)) {
        return {};
    }
    if (!packageRoot.empty() && !isWithin(packageRoot, candidate)) {
        YA_CORE_WARN("VirtualFileSystem: refused packaged path '{}' outside package root '{}'",
                     candidate.string(), packageRoot.string());
        return {};
    }
    return candidate;
}

std::string VirtualFileSystem::toVfsPath(std::string_view path) const
{
    if (path.empty()) {
        return {};
    }
    std::string normalized(path);
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    const std::filesystem::path inputPath(normalized);
    if (!inputPath.is_absolute()) {
        return normalized;
    }

    std::error_code ec;
    const std::filesystem::path absoluteInput = std::filesystem::absolute(inputPath, ec).lexically_normal();
    if (ec) {
        return normalized;
    }
    const std::string spelling = deepestSpellingPath(*this, absoluteInput);
    return spelling.empty() ? normalized : spelling;
}

std::vector<uint8_t> VirtualFileSystem::loadFileToMemory(const ya::FPath& filepath) const
{
    const std::filesystem::path fullPath = translatePath(filepath).string();
    auto                        ret      = ut::file::read_all(fullPath);
    if (!ret) {
        YA_CORE_ERROR("Failed to read file: {}", fullPath.string());
        return {};
    }
    std::string& data = ret.value();
    return std::vector<uint8_t>(data.begin(), data.end());
}

bool VirtualFileSystem::readFileToString(const ya::FPath& filepath, std::string& output) const
{
    const std::filesystem::path fullPath = translatePath(filepath);
    auto                        opt      = ut::file::read_all(fullPath);
    if (!opt) {
        YA_CORE_ERROR("Failed to read file: {}", std::filesystem::absolute(fullPath).string());
        return false;
    }
    output = *opt;
    return true;
}

std::vector<uint8_t> VirtualFileSystem::loadFileToMemory(std::string_view filepath) const
{
    const ya::FPathParseResult parsed = ya::FPath::parse(filepath);
    if (parsed.issue == ya::EPathIssue::None) {
        return loadFileToMemory(parsed.path);
    }
    const std::filesystem::path fullPath = translatePath(filepath);
    auto                        ret      = ut::file::read_all(fullPath.string());
    if (!ret) {
        YA_CORE_ERROR("Failed to read file: {}", fullPath.string());
        return {};
    }
    return std::vector<uint8_t>(ret.value().begin(), ret.value().end());
}

bool VirtualFileSystem::readFileToString(std::string_view filepath, std::string& output) const
{
    const ya::FPathParseResult parsed = ya::FPath::parse(filepath);
    if (parsed.issue == ya::EPathIssue::None) {
        return readFileToString(parsed.path, output);
    }
    const std::filesystem::path fullPath = translatePath(filepath);
    auto                        opt      = ut::file::read_all(fullPath);
    if (!opt) {
        YA_CORE_ERROR("Failed to read file: {}", std::filesystem::absolute(fullPath).string());
        return false;
    }
    output = *opt;
    return true;
}

bool VirtualFileSystem::isFileExists(const std::string& filepath) const
{
    return std::filesystem::exists(translatePath(filepath));
}

bool VirtualFileSystem::isDirectoryExists(const std::string& filepath) const
{
    return std::filesystem::is_directory(translatePath(filepath));
}

bool VirtualFileSystem::statPath(std::string_view virtualPath, FEntryInfo& out) const
{
    const std::filesystem::path physical = translatePath(virtualPath);
    std::error_code             ec;
    if (physical.empty() || !std::filesystem::exists(physical, ec)) {
        return false;
    }
    out.isDirectory = std::filesystem::is_directory(physical, ec);
    out.size        = out.isDirectory ? 0 : std::filesystem::file_size(physical, ec);
    return !ec;
}

bool VirtualFileSystem::createDirectory(std::string_view virtualPath) const
{
    const std::filesystem::path physical = translatePath(virtualPath);
    if (physical.empty()) {
        YA_CORE_ERROR("VirtualFileSystem::createDirectory - unresolved path: {}", virtualPath);
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(physical, ec);
    if (ec) {
        YA_CORE_ERROR("VirtualFileSystem::createDirectory - {}: {}", virtualPath, ec.message());
        return false;
    }
    return true;
}

bool VirtualFileSystem::removeFile(std::string_view virtualPath) const
{
    const std::filesystem::path physical = translatePath(virtualPath);
    if (physical.empty()) {
        return false;
    }
    std::error_code ec;
    const bool      removed = std::filesystem::remove(physical, ec);
    return removed && !ec;
}

bool VirtualFileSystem::renameFile(std::string_view from, std::string_view to) const
{
    const std::filesystem::path source      = translatePath(from);
    const std::filesystem::path destination = translatePath(to);
    if (source.empty() || destination.empty()) {
        return false;
    }
    std::error_code ec;
    std::filesystem::rename(source, destination, ec);
    if (ec) {
        YA_CORE_ERROR("VirtualFileSystem::renameFile - {} -> {}: {}", from, to, ec.message());
        return false;
    }
    return true;
}

std::vector<VirtualFileSystem::FDirectoryEntry> VirtualFileSystem::listDirectory(std::string_view virtualPath) const
{
    std::vector<FDirectoryEntry> entries;
    const std::filesystem::path  physical = translatePath(virtualPath);
    if (physical.empty()) {
        return entries;
    }
    std::error_code ec;
    for (const auto& item : std::filesystem::directory_iterator(physical, ec)) {
        std::error_code itemEc;
        FDirectoryEntry entry;
        entry.name        = item.path().filename().string();
        entry.isDirectory = item.is_directory(itemEc);
        entry.size        = entry.isDirectory ? 0 : item.file_size(itemEc);
        entries.push_back(std::move(entry));
    }
    std::ranges::sort(entries, [](const FDirectoryEntry& lhs, const FDirectoryEntry& rhs) { return lhs.name < rhs.name; });
    return entries;
}

bool VirtualFileSystem::saveToFile(std::string_view filepath, std::string_view data) const
{
    return saveBytes(translatePath(filepath), filepath, data);
}

bool VirtualFileSystem::saveBytes(const stdpath& physicalPath, std::string_view spelling, std::string_view data) const
{
    if (physicalPath.empty()) {
        YA_CORE_ERROR("VirtualFileSystem::saveBytes - unresolved path: {}", spelling);
        return false;
    }
    const std::filesystem::path parent = physicalPath.parent_path();
    if (!parent.empty() && !std::filesystem::is_directory(parent)) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            YA_CORE_ERROR("VirtualFileSystem::saveBytes - cannot create {}: {}", parent.string(), ec.message());
            return false;
        }
    }
    std::ofstream file(physicalPath.c_str(), std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        YA_CORE_ERROR("VirtualFileSystem::saveBytes - failed to open {} for writing", spelling);
        return false;
    }
    file.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!file.good()) {
        YA_CORE_ERROR("VirtualFileSystem::saveBytes - failed to write {}", spelling);
        return false;
    }
    return true;
}
