#pragma once

#include "Core/Api.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace ya::Os
{

enum class EFileReadResult : uint8_t
{
    Read,
    Missing,
    Error,
};

enum class EFileWriteResult : uint8_t
{
    Written,
    Error,
};

/// Reads one complete regular file. Symbolic links to regular files are
/// followed; a directory, FIFO, socket or other non-regular target is Error and
/// is never opened as a blocking stream. On Read the output is replaced; on
/// Missing or Error it is left untouched. \p error is cleared first and stays
/// empty for Read/Missing; it carries a path and native error for Error.
[[nodiscard]] YA_CORE_API EFileReadResult readFile(const std::filesystem::path& path, std::string& output,
                                                   std::string& error);

/// Writes \p bytes to \p path atomically. The bytes are staged in the same
/// directory under a unique name, flushed, read back and verified, then renamed
/// over the target so a reader sees either the previous bytes or the complete
/// new bytes, never a partial file. The parent directory must already exist.
/// Only byte publication is promised: metadata, mode and ACL preservation are
/// not, and no fsync/power-loss durability is promised.
[[nodiscard]] YA_CORE_API EFileWriteResult writeFileAtomically(const std::filesystem::path& path,
                                                              std::string_view bytes, std::string& error);

} // namespace ya::Os
