#pragma once

#include "Core/Api.h"
#include "Core/Reflection/Reflection.h"
#include "Core/TypeIndex.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <type_traits>
#include <stdexcept>
#include <string>
#include <utility>

namespace ya::script
{

/// A script-held reference to an engine object. It never stores the object's
/// address: `kind` names the provider that can find the object again and
/// `a` / `b` are that provider's own identity for it (a scene instance id plus
/// an entity handle, for example). An object that is gone resolves to nothing
/// instead of dangling.
struct ScriptRef
{
    type_index_t type = 0;
    uint32_t     kind = 0;
    uint64_t     a    = 0;
    uint64_t     b    = 0;

    explicit operator bool() const { return kind != 0; }
    bool     operator==(const ScriptRef&) const = default;
};

/// A Lua function the backend keeps. 0 is empty. Only the Lua backend mints
/// one, from `toScriptValue` of a `LUA_TFUNCTION`.
struct ScriptFnHandle
{
    uint64_t id = 0;
    bool     operator==(const ScriptFnHandle&) const = default;
};

/// One load's `self` table. Pushed back to Lua as that table, not userdata.
/// Compared by `runtimeId` only.
struct ScriptSelfHandle
{
    uint64_t runtimeId = 0;
    bool     operator==(const ScriptSelfHandle&) const = default;
};

/// `{x,y,w,h}` widget rect. It is an ordinary reflected struct: the script
/// layer copies it and projects whatever fields reflection registered. An
/// arbitrary Lua table is not read back as this struct.
struct ScriptRect
{
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    bool  operator==(const ScriptRect&) const = default;

    YA_REFLECT_BEGIN_NAMED(ScriptRect, "script::ScriptRect")
    YA_REFLECT_FIELD(x)
    YA_REFLECT_FIELD(y)
    YA_REFLECT_FIELD(w)
    YA_REFLECT_FIELD(h)
    YA_REFLECT_END()
    YA_REFLECT_VALUE_STRUCT()
};

/// Values that cross between the engine and a script language. This is the
/// reflection value (`refl::MetaValue`): builtins keep their kind, and every
/// other crossing type is a registered value. Enums travel as integers.
/// `ScriptFnHandle` and `ScriptSelfHandle` are Lua-facing; JS
/// rejects them. A borrowed reference must not be handed to a language.
using ScriptValue = refl::MetaValue;
using ScriptArgs  = std::span<const ScriptValue>;

template <class T>
[[nodiscard]] const T* scriptIf(const ScriptValue& value)
{
    return value.tryGet<T>();
}

template <class T>
[[nodiscard]] ScriptValue scriptMake(T&& value)
{
    using U = std::decay_t<T>;
    if constexpr (std::is_same_v<U, ScriptValue>) {
        return std::forward<T>(value);
    }
    else {
        return refl::MetaValue::make(std::forward<T>(value));
    }
}

/// Anything a script did wrong: unknown member, wrong argument, an object that
/// no longer exists. Backends turn it into their language's error.
///
/// The destructor is declared here and defined in ScriptValue.cpp, which makes
/// it the class's key function: the type_info is then emitted once, in Core, and
/// every image that throws or catches a `ScriptError` binds to that one. Without
/// it clang gives a class with no key function a private type_info per image, so
/// a caller's `catch (const ScriptError&)` silently misses the backend's own
/// exception -- it still matches `std::exception`, which reads as "the message
/// is there but the type is not".
struct YA_CORE_API ScriptError : std::runtime_error
{
    using std::runtime_error::runtime_error;
    ~ScriptError();
};

[[nodiscard]] YA_CORE_API const char* scriptValueTypeName(const ScriptValue& value);
[[nodiscard]] YA_CORE_API bool        scriptToBool(const ScriptValue& value);
/// Integers, and floats with no fractional part.
[[nodiscard]] YA_CORE_API int64_t     scriptToInteger(const ScriptValue& value);
[[nodiscard]] YA_CORE_API double      scriptToNumber(const ScriptValue& value);
[[nodiscard]] YA_CORE_API std::string scriptToString(const ScriptValue& value);
/// An enum value from its integer or its reflected name.
[[nodiscard]] YA_CORE_API int64_t     scriptToEnum(type_index_t enumType, const ScriptValue& value);

} // namespace ya::script
