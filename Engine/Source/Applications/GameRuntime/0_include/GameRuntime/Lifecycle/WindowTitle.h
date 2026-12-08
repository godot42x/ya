#pragma once

// The window label a runtime window carries: the product title plus the two facts the process
// actually came up with. The device name alone cannot tell a reader which backend ran, and the
// backend is the half that decides what the frame can contain.

#include "RHI/RenderDefines.h"

#include <format>
#include <string>
#include <string_view>

namespace ya
{

[[nodiscard]] inline std::string runtimeWindowTitle(std::string_view title, ERenderAPI::T api,
                                                    std::string_view deviceName)
{
    std::string facts(ERenderAPI::getName(api));
    if (!deviceName.empty()) {
        facts += ", ";
        facts += deviceName;
    }
    return std::format("{}({})", title, facts);
}

} // namespace ya
