#include "Core/System/Path.h"

#include <algorithm>
#include <cctype>

namespace ya
{
namespace
{

bool isPortableMountNameImpl(std::string_view name)
{
    if (name.empty()) {
        return false;
    }
    const auto isAlpha = [](unsigned char ch) { return std::isalpha(ch) != 0; };
    const auto isAlnum = [](unsigned char ch) { return std::isalnum(ch) != 0; };
    if (!isAlpha(static_cast<unsigned char>(name.front()))) {
        return false;
    }
    for (std::size_t index = 1; index < name.size(); ++index) {
        const unsigned char ch = static_cast<unsigned char>(name[index]);
        if (!isAlnum(ch) && ch != '_' && ch != '-') {
            return false;
        }
    }
    return true;
}

bool isPortablePathSegmentImpl(std::string_view segment)
{
    if (segment.empty()) {
        return true;
    }
    for (const unsigned char ch : segment) {
        if (ch <= 0x1F || ch == 0x7F || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' ||
            ch == '>' || ch == '|' || ch == '\\') {
            return false;
        }
    }
    const char last = segment.back();
    if (last == ' ' || last == '.') {
        return false;
    }
    return true;
}

bool hasParentSegment(const std::filesystem::path& path)
{
    for (const std::filesystem::path& part : path) {
        if (part == "..") {
            return true;
        }
    }
    return false;
}

bool validRelative(const std::filesystem::path& path)
{
    if (path.empty()) {
        return true;
    }
    if (path.is_absolute() || path.has_root_name() || path.has_root_directory()) {
        return false;
    }
    for (const char value : path.generic_string()) {
        if (value == '\0') {
            return false;
        }
    }
    for (const std::filesystem::path& part : path) {
        const std::string segment = part.generic_string();
        if (!segment.empty() && !isPortablePathSegmentImpl(segment)) {
            return false;
        }
    }
    return !hasParentSegment(path);
}

std::string normalizedSpelling(std::string_view value)
{
    std::string text(value);
    std::replace(text.begin(), text.end(), '\\', '/');
    return text;
}

FPathParseResult malformed(std::string_view mount, std::string_view tail)
{
    FPathParseResult result;
    result.issue = EPathIssue::Malformed;
    result.corrected.reserve(mount.size() + 3 + tail.size());
    result.corrected.append(mount);
    result.corrected.append("://");
    std::size_t first = 0;
    while (first < tail.size() && (tail[first] == '/' || tail[first] == '\\')) {
        ++first;
    }
    result.corrected.append(tail.substr(first));
    return result;
}

} // namespace

FPath::FPath(FName mountName, std::filesystem::path relativePath)
    : mount(mountName)
    , relative(std::move(relativePath))
{
    if (!mount.isValid() || !isPortableMountNameImpl(mount.view())) {
        throw std::invalid_argument("FPath requires a portable mount name");
    }
    if (!validRelative(relative)) {
        throw std::invalid_argument("FPath relative path must not be absolute or contain '..'");
    }
    relative = std::filesystem::path(relative.generic_string());
}

FPath FPath::child(std::string_view name) const
{
    if (name.empty()) {
        return *this;
    }
    const std::string text = normalizedSpelling(name);
    if (text.find('\0') != std::string::npos) {
        throw std::invalid_argument("FPath child name contains NUL");
    }
    const std::filesystem::path childPath(text);
    if (!validRelative(childPath)) {
        throw std::invalid_argument("FPath child name must not be absolute or contain '..'");
    }
    return FPath(mount, relative / childPath);
}

FPath FPath::parent() const
{
    if (relative.empty()) {
        return *this;
    }
    return FPath(mount, relative.parent_path());
}

std::string FPath::filename() const
{
    return relative.filename().string();
}

std::string FPath::extension() const
{
    return relative.extension().string();
}

std::string FPath::toString() const
{
    if (!mount.isValid()) {
        return {};
    }
    if (relative.empty()) {
        return mount.toString() + "://";
    }
    return mount.toString() + "://" + relative.generic_string();
}

FPathParseResult FPath::parse(std::string_view spelling)
{
    const std::string text = normalizedSpelling(spelling);

    const std::size_t separator = text.find(':');
    if (separator == std::string::npos) {
        return FPathParseResult{.issue = EPathIssue::MissingMount};
    }
    if (separator == 1 && std::isalpha(static_cast<unsigned char>(text[0])) != 0 && text.size() > 2 &&
        (text[2] == '/' || text[2] == '\\')) {
        return FPathParseResult{.issue = EPathIssue::MissingMount};
    }

    const std::string_view mountName = std::string_view(text).substr(0, separator);
    const std::string_view tail      = std::string_view(text).substr(separator + 1);
    if (mountName.empty() || !tail.starts_with("//")) {
        return malformed(mountName, tail);
    }

    const std::string_view relativeText = tail.substr(2);
    if (relativeText.find('\0') != std::string_view::npos) {
        return malformed(mountName, relativeText);
    }

    FPath path;
    try {
        path = FPath(FName(mountName), std::filesystem::path(relativeText));
    }
    catch (const std::invalid_argument&) {
        FPathParseResult result;
        result.issue = hasParentSegment(std::filesystem::path(relativeText)) ? EPathIssue::OutsideMount
                                                                              : EPathIssue::Malformed;
        return result;
    }

    return FPathParseResult{.issue = EPathIssue::None, .path = std::move(path)};
}

FPath FPaths::ProjectDir()
{
    return FPath(FName(kProjectMountName), {});
}

FPath FPaths::ProjectContentDir()
{
    return FPath(FName(kProjectContentMountName), {});
}

FPath FPaths::EngineDir()
{
    return FPath(FName(kEngineMountName), {});
}

FPath FPaths::EngineContentDir()
{
    return FPath(FName(kEngineMountName), "Content");
}

bool isPortablePathSegment(std::string_view segment)
{
    return isPortablePathSegmentImpl(segment);
}

bool isPortableMountName(std::string_view name)
{
    return isPortableMountNameImpl(name);
}

std::string engineContentSpelling(std::string_view relative)
{
    try {
        return FPaths::EngineContentDir().child(relative).toString();
    }
    catch (const std::invalid_argument&) {
        return {};
    }
}

std::string projectContentSpelling(std::string_view relative)
{
    try {
        return FPaths::ProjectContentDir().child(relative).toString();
    }
    catch (const std::invalid_argument&) {
        return {};
    }
}

} // namespace ya
