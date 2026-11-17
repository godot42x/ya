#pragma once

#include "Core/Api.h"

#include <filesystem>
#include <string>
#include <string_view>

namespace ya::sha256
{

[[nodiscard]] YA_CORE_API std::string digest(std::string_view bytes);
[[nodiscard]] YA_CORE_API std::string digestFile(const std::filesystem::path& path, std::string& error);
[[nodiscard]] YA_CORE_API std::string prefixed(std::string_view hex);
[[nodiscard]] YA_CORE_API bool isLowerHexDigest(std::string_view hex);

} // namespace ya::sha256
