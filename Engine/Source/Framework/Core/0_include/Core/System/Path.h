#pragma once

#include "Core/Api.h"
#include "Core/FName.h"

#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace ya
{

inline constexpr std::string_view kProjectMountName        = "Project";
inline constexpr std::string_view kProjectContentMountName = "ProjectContent";
inline constexpr std::string_view kEngineMountName         = "Engine";

enum class EPathIssue : uint8_t
{
    None = 0,
    MissingMount,
    Malformed,
    OutsideMount,
};

struct FPath;
struct FPathParseResult;

/// A mount plus a mount-relative path. Construction validates the invariant;
/// parsing is only for boundaries (JSON, CLI, saved documents).
struct YA_CORE_API FPath
{
    FName                 mount;
    std::filesystem::path relative;

    FPath() = default;
    FPath(FName mountName, std::filesystem::path relativePath = {});

    [[nodiscard]] bool        empty() const { return !mount.isValid(); }
    [[nodiscard]] FPath       child(std::string_view name) const;
    [[nodiscard]] FPath       parent() const;
    [[nodiscard]] std::string filename() const;
    [[nodiscard]] std::string extension() const;
    [[nodiscard]] std::string toString() const;

    [[nodiscard]] static FPathParseResult parse(std::string_view spelling);

    bool operator==(const FPath&) const = default;
};

struct YA_CORE_API FPathParseResult
{
    EPathIssue issue = EPathIssue::None;
    FPath      path;
    std::string corrected;
};

/// The only place that names the well-known roots. A root has an empty relative
/// path; callers compose with child() from there.
struct YA_CORE_API FPaths
{
    [[nodiscard]] static FPath ProjectDir();
    [[nodiscard]] static FPath ProjectContentDir();
    [[nodiscard]] static FPath EngineDir();
    [[nodiscard]] static FPath EngineContentDir();
};

/// Engine-owned fixed assets that predate AssetRef stay in Core: upper layers
/// get the spelling string, never the path type.
YA_CORE_API std::string engineContentSpelling(std::string_view relative);
YA_CORE_API std::string projectContentSpelling(std::string_view relative);

/// One path segment (filename or directory name) that is safe on every target
/// filesystem. Rejects the Windows-invalid set even on POSIX, because the same
/// repository is opened on Windows and a silently-created 'a:b' file there
/// cannot be checked out. Empty segments are accepted here; callers skip them.
[[nodiscard]] YA_CORE_API bool isPortablePathSegment(std::string_view segment);
/// A mount name is a portable identifier: ASCII letter first, then ASCII
/// letters/digits/underscore/hyphen only.
[[nodiscard]] YA_CORE_API bool isPortableMountName(std::string_view name);

} // namespace ya
