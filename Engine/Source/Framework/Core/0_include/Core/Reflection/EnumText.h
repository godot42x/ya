#pragma once

#include "Core/Api.h"
#include "Core/Reflection/Reflection.h"

#include <cstdint>
#include <string_view>

namespace ya::reflection
{

/// The registered name of one reflected enum value.
///
/// This exists so an enum used by automation or config has exactly one spelling, the one
/// YA_REFLECT_ENUM_VALUE registered, instead of a hand-kept switch that can drift from it.
/// Returns an empty view when the value is not registered.
template <typename EnumT>
[[nodiscard]] std::string_view enumText(EnumT value)
{
    if (const Enum* info = EnumRegistry::instance().getEnum(::ya::type_index_v<EnumT>))
    {
        const int64_t raw = static_cast<int64_t>(value);
        for (const EnumValue& entry : info->getValues())
        {
            if (entry.value == raw)
            {
                return entry.name;
            }
        }
    }
    return {};
}

/// Parse a registered enum name, case-insensitively. False leaves `out` untouched:
/// an unknown string is the caller's to report, not to guess.
template <typename EnumT>
[[nodiscard]] bool tryEnumFromText(std::string_view text, EnumT& out)
{
    const Enum* info = EnumRegistry::instance().getEnum(::ya::type_index_v<EnumT>);
    if (!info)
    {
        return false;
    }
    const auto equalsIgnoreCase = [](std::string_view value, std::string_view expected)
    {
        if (value.size() != expected.size())
        {
            return false;
        }
        for (size_t index = 0; index < value.size(); ++index)
        {
            const char left = value[index] >= 'A' && value[index] <= 'Z'
                                  ? static_cast<char>(value[index] - 'A' + 'a')
                                  : value[index];
            const char right = expected[index] >= 'A' && expected[index] <= 'Z'
                                   ? static_cast<char>(expected[index] - 'A' + 'a')
                                   : expected[index];
            if (left != right)
            {
                return false;
            }
        }
        return true;
    };
    for (const EnumValue& entry : info->getValues())
    {
        if (equalsIgnoreCase(text, entry.name))
        {
            out = static_cast<EnumT>(entry.value);
            return true;
        }
    }
    return false;
}

} // namespace ya::reflection

