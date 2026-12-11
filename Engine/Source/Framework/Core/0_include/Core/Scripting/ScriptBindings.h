#pragma once

#include "Core/Scripting/ScriptValue.h"

#include <reflects-core/lib.h>

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

/// The one reflection -> script export shared by every script language.
///
/// A type shows scripts every reflected, non-static member whose value can
/// cross (see ScriptValue), under its reflected name without leading
/// underscores; fields that are const or have no mutable accessor are
/// read-only. Members are found through the reflection plugin's own
/// Class / Property / Function and methods run through `Function::invoker`.
/// This layer adds only what the plugin has no notion of: script values,
/// references that survive their object, native methods a module supplies
/// for things that are not reflected members, and module functions that
/// belong to no object (`world.find`). How a value or an object looks in Lua
/// or JS is the backend's business.
///
/// Gameplay scripts call through this layer every frame with live objects.
/// Authoring and automation commands with structured JSON arguments and
/// results (`component.get`, `scene.save`...) live in ScriptApiRegistry.
namespace ya::script
{

/// A method a module supplies in code (entity component access, for one).
/// `self` is the resolved object.
using ScriptNativeFn = std::function<ScriptValue(void* self, const ScriptRef& selfRef, ScriptArgs args)>;

/// Answers method names a type cannot list up front (per-component accessors
/// on entities depend on which components are registered at call time).
using ScriptMethodResolver = std::function<std::optional<ScriptNativeFn>(std::string_view methodName)>;

/// A provider of script references: finds the object again from the ids it
/// put into the reference, or returns null when the object is gone.
struct ScriptRefKind
{
    std::string                                  name;
    std::function<void*(const ScriptRef& ref)>   resolve;
    /// Runs after a script wrote a field of the resolved object.
    std::function<void(const ScriptRef&, void*)> afterWrite;
    /// Runs after a script called a non-const method on the resolved object.
    /// Const methods and resolver natives do not reach it.
    std::function<void(const ScriptRef&, void*)> afterCall;
    /// True: a missing object reads as nil and ignores writes and calls,
    /// instead of throwing ScriptError. Entity kinds leave this false.
    bool missingIsNil = false;
};

/// A field a module supplies in code. `property == nullptr` on the found
/// field means these run. An empty `write` is read-only.
struct ScriptNativeField
{
    std::function<ScriptValue(void* self, const ScriptRef&)>                         read;
    std::function<void(void* self, const ScriptRef&, const ScriptValue&)>            write;
};

/// A function a module offers scripts as `<module>.<name>(...)`.
using ScriptFunction = std::function<ScriptValue(ScriptArgs args)>;

/// Author-facing documentation for one module function. The Lua stub generator turns it into editor
/// annotations, so a wrong name or argument shows up as a squiggle instead of a ScriptError on a
/// branch a test never runs. Compiled out in distribution builds -- see YA_SCRIPT_DOC.
struct ScriptDoc
{
    std::string              summary;
    std::vector<std::string> params;
};

struct ScriptModuleFunction
{
    std::string               module;
    std::string               name;
    ScriptFunction            fn;
    ScriptDoc                 doc;
    /// Parallel to the script arguments. 0 means "no expected type". A plain
    /// Lua table is read into a value struct only when that argument's type
    /// carries `FValueStruct`.
    std::vector<type_index_t> argumentTypes;
    /// Trailing parameters a script may omit. Direct registrations handle the
    /// missing values in the function body; reflected projections use the
    /// function's optionalInvoker. Documented as `minArity` by script.apiList,
    /// which synthesizes `argN` names when the docs declare fewer names than
    /// the signature has parameters.
    std::size_t               optionalTail = 0;
};

/// A member found by name once. Handles stay valid for the whole process, so
/// backends may cache them per type; a method a resolver answered keeps its
/// first answer.
struct ScriptField;
struct ScriptMethod;

/// Returns the kind id put into references of this provider (never 0).
YA_CORE_API uint32_t registerRefKind(ScriptRefKind kind);
/// No `ScriptSelfHandle` parameter.
inline constexpr std::size_t kNoOwnerSlot = static_cast<std::size_t>(-1);

/// Types a script argument may be. The compile-time check follows `ScriptValue`'s
/// variant arms, plus arithmetic types and enums (`scriptToEnum`). `ScriptValue`
/// itself is not an arm, so it cannot be a parameter; a `ScriptValue` return is
/// allowed separately. `ScriptSelfHandle` is the owner slot and still counts:
/// the adapter pulls it out of `ScriptArgs`.
template <typename T>
constexpr bool crossesToScripts();

/// Runtime check: a value codec or a reflected enum is registered for `type`.
[[nodiscard]] YA_CORE_API bool crossesToScripts(type_index_t type);

template <typename... Params>
constexpr std::size_t nativeOwnerCount();

/// Index of the `ScriptSelfHandle` parameter among script arguments (object
/// receivers are not script arguments), or `kNoOwnerSlot`.
template <typename... Params>
constexpr std::size_t nativeOwnerSlot();

/// True when `fn` can bind `Ret(Params...)`: at most one object receiver, at
/// most one `ScriptSelfHandle`, and every other parameter crosses.
template <typename Ret, typename... Params>
constexpr bool nativeSignatureOk();

/// Typed native method. `args` is the script-facing signature (no object
/// receiver). `invoker` is the MetaValue `Function` path installed by addMethod.
struct NativeMethod
{
    std::vector<refl::ParamDesc>                                         args;
    std::vector<std::string>                                             argTypeNames;
    refl::ParamDesc                                                      ret;
    std::string                                                          returnTypeName;
    std::size_t                                                          ownerSlot = kNoOwnerSlot;
    bool                                                                 bConst    = false;
    /// Declared `args` are a prefix. Further arguments are forwarded as
    /// already-built MetaValues; `callMethod` does not box them again and
    /// does not enforce `args.size()`.
    bool                                                                 bVariadic = false;
    std::function<refl::MetaValue(void*, std::span<refl::MetaValue>)>    invoker;
};

/// Deduce a free function. A reference or pointer to a class that does not
/// cross is the C++ object (`Entity&` from `void* self`). A `ScriptSelfHandle`
/// parameter is the owner slot. Every other parameter is converted from
/// `ScriptValue` before the body runs.
template <typename Ret, typename... Params>
[[nodiscard]] NativeMethod fn(Ret (*function)(Params...));

/// Deduce a lambda or functor with one `operator()`.
template <typename F>
    requires requires { &std::remove_cvref_t<F>::operator(); }
[[nodiscard]] NativeMethod fn(F&& functor);

/// Variadic native. `Prefix` is the declared signature Lua converts against;
/// the body sees every argument, including ones past that prefix, as the
/// MetaValues the language backend already built. `Receiver` is the C++
/// object (`const TilemapComponent&`, `Entity&`).
template <typename Receiver, typename... Prefix, typename F>
[[nodiscard]] NativeMethod fnVariadic(F&& functor);

/// Inject `method` into `ClassRegistry::functions` (first name wins; a later
/// reflected registration does not replace it). The method is an ordinary
/// Function whose invoker speaks MetaValue. Before the type's first export,
/// `collectMembers` publishes it. After export, a free name is published
/// immediately; a taken name keeps the first registration.
YA_CORE_API void addMethod(type_index_t type, std::string name, NativeMethod method);

/// Documentation attached to a registration. Off in shipping configurations
/// (`YA_SCRIPT_DOC_ENABLED=0`): the macro's arguments are discarded before compilation, so the
/// summary and parameter-name strings never reach the object file.
#ifndef YA_SCRIPT_DOC_ENABLED
#define YA_SCRIPT_DOC_ENABLED 1
#endif

#if YA_SCRIPT_DOC_ENABLED
#define YA_SCRIPT_DOC(Summary, ...) ::ya::script::ScriptDoc{Summary, {__VA_ARGS__}}
#else
#define YA_SCRIPT_DOC(Summary, ...) ::ya::script::ScriptDoc{}
#endif

/// The filter a restriction plugs into: `(class, member name) -> may scripts see it?`.
using ScriptExportFilter = std::function<bool(const Class&, std::string_view)>;

/// Installs the filter the bindings ask for every member of every type. Without one everything
/// that crosses to a script value is visible -- the default this engine ships. A future
/// annotation (one that marks a member as callable from scripts) replaces this instead of
/// touching the member collection or any language backend.
YA_CORE_API void setScriptExportFilter(ScriptExportFilter filter);

/// Asked once per reflected member while a type's script table is built. This is the only place
/// a "may scripts call this" decision is made.
[[nodiscard]] YA_CORE_API bool isScriptExportable(const Class& cls, std::string_view memberName);

/// Lua annotation stubs built from the registry itself: every class a script can reach, its
/// methods, their parameter and return type names, plus the module functions that belong to no
/// object. The registry IS the documentation -- nothing here is written by hand, so a registered
/// member cannot be missing from the stubs because someone forgot to update a second file.
[[nodiscard]] YA_CORE_API std::string buildLuaAnnotationStubs();

/// Names the registry refused because two functions claimed one script name, as "Type::method".
/// A script name has no overload resolution, so a second registration would silently pick one and
/// leave the other unreachable from every language; the first stays and the conflict is reported
/// here and by an ERROR line. Empty in a healthy build.
[[nodiscard]] YA_CORE_API std::vector<std::string> duplicateMethodNames();
/// A native field hides a reflected field of the same name. The existing
/// entry is updated in place, so a handle already handed to a backend stays
/// valid. A second native registration of `name` does not replace the first.
YA_CORE_API void     addNativeField(type_index_t type, std::string name, ScriptNativeField field);
/// `derived`'s lookup continues into `base` when its own table misses.
/// The first base wins; a later call does not replace it. A member registered
/// on `derived` hides the same name on `base`.
YA_CORE_API void     addScriptBase(type_index_t derived, type_index_t base);
/// `scriptTypeName` for a type with no reflected class, or an override of one.
YA_CORE_API void     setScriptTypeName(type_index_t type, std::string name);
YA_CORE_API void     setMethodResolver(type_index_t type, ScriptMethodResolver resolver);

/// Backends project module functions when they build a script state, so a
/// module registers before the states it serves are created. Registering
/// the same module and name again replaces the function.
YA_CORE_API void registerModuleFunction(std::string module, std::string name, ScriptFunction fn,
                                        std::vector<type_index_t> argumentTypes = {},
                                        ScriptDoc                 doc             = {},
                                        std::size_t               optionalTail    = 0);
/// In registration order. Entries never move, so backends may keep pointers.
YA_CORE_API void forEachModuleFunction(const std::function<void(const ScriptModuleFunction&)>& visit);

/// The script-facing parameter names: the registration's documented names, padded with `argN`
/// when a reflected signature is longer. Types are not repeated here; see `argumentTypes`.
[[nodiscard]] YA_CORE_API std::vector<std::string> moduleFunctionParamNames(const ScriptModuleFunction& function);
/// Required leading parameters: the parameter count minus `optionalTail`, clamped.
[[nodiscard]] YA_CORE_API std::size_t              moduleFunctionMinArity(const ScriptModuleFunction& function);

/// A module declared from the type's own reflection block. A non-null provider returns the
/// instance the reflected member functions run on; a null provider declares a static-library
/// module, whose reflected static functions run with no receiver.
using ScriptModuleInstanceProvider = void* (*)();

/// Records that `type`'s reflected functions belong to script module `name`. A non-null provider
/// projects the type's member functions on the returned instance; a null provider projects its
/// static functions with no receiver. Declaring is not registering:
/// `registerDeclaredScriptModules()` projects them once the reflection registry is populated, so
/// declaration order in headers does not matter.
YA_CORE_API void declareScriptModule(type_index_t type, std::string name,
                                     ScriptModuleInstanceProvider provider);

/// Projects every declared module's reflected functions into the module-function registry. Call
/// once after reflection registration, before script states are created. Functions whose signature
/// cannot cross to scripts are left out; a module with no eligible function is reported. An
/// instance module takes member functions only; a static module (`provider == nullptr`) takes
/// static functions only.
YA_CORE_API void registerDeclaredScriptModules();

/// Declare a singleton-backed module: `Provider()` returns the instance the reflected member
/// functions run on.
#define YA_SCRIPT_MODULE_INSTANCE(ModuleType, ModuleName, Provider)                                     \
    inline const bool ya_script_module_instance_##__COUNTER__ =                                        \
        (::ya::script::declareScriptModule(                                                            \
             ::ya::type_index_v<ModuleType>, ModuleName,                                               \
             []() -> void* { return static_cast<void*>(Provider()); }),                                \
         true)

/// The reflected class name, or empty for a type without one.
[[nodiscard]] YA_CORE_API std::string         scriptTypeName(type_index_t type);

/// A readable label for a script argument type: "any" for 0, the primitive name for a builtin,
/// otherwise the script class name. Documentation only -- the runtime check still uses the type
/// index itself.
[[nodiscard]] YA_CORE_API std::string         typeLabel(type_index_t type);
[[nodiscard]] YA_CORE_API const ScriptField*  findField(type_index_t type, std::string_view name);
[[nodiscard]] YA_CORE_API const ScriptMethod* findMethod(type_index_t type, std::string_view name);
/// Declared parameter type at `index`, or 0 when the method does not declare
/// one (a resolver answer, or past the last declared parameter). Reflected
/// methods and `script::fn` report their reflected signature. A variadic
/// method's declared prefix stops here; further arguments convert on their own.
[[nodiscard]] YA_CORE_API type_index_t        methodArgumentType(const ScriptMethod& method, size_t index);

/// Null when the object is gone or the reference is empty.
[[nodiscard]] YA_CORE_API void* tryResolve(const ScriptRef& ref);
/// Throws ScriptError when the object is gone.
[[nodiscard]] YA_CORE_API void* resolve(const ScriptRef& ref);

/// `ref` must be of the type the handle was found on.
[[nodiscard]] YA_CORE_API ScriptValue readField(const ScriptRef& ref, const ScriptField& field);
YA_CORE_API void                      writeField(const ScriptRef& ref, const ScriptField& field, const ScriptValue& value);
YA_CORE_API ScriptValue               callMethod(const ScriptRef& ref, const ScriptMethod& method, ScriptArgs args);

/// Find-then-use in one call; an unknown name throws ScriptError.
[[nodiscard]] YA_CORE_API ScriptValue readField(const ScriptRef& ref, std::string_view field);
YA_CORE_API void                      writeField(const ScriptRef& ref, std::string_view field, const ScriptValue& value);

template <class T>
    requires(!std::is_same_v<std::decay_t<T>, ScriptValue>)
void writeField(const ScriptRef& ref, std::string_view field, T&& value)
{
    writeField(ref, field, scriptMake(std::forward<T>(value)));
}
YA_CORE_API ScriptValue               callMethod(const ScriptRef& ref, std::string_view method, ScriptArgs args);

/// Language backend behind `ScriptFnHandle`. GameRuntime calls through this
/// and does not see the language runtime. Null until the backend installs.
struct IScriptCallbacks
{
    virtual ~IScriptCallbacks() = default;

    virtual void retain(ScriptFnHandle fn)                                               = 0;
    virtual void release(ScriptFnHandle fn)                                              = 0;
    /// Call `fn` with `self` first when `self.runtimeId != 0`, then `args`.
    /// Errors are logged. This does not throw into the language state.
    virtual void invoke(ScriptFnHandle fn, ScriptSelfHandle self, ScriptArgs args) = 0;
};

YA_CORE_API void              setScriptCallbacks(IScriptCallbacks* callbacks);
YA_CORE_API IScriptCallbacks* scriptCallbacks();

template <typename T>
constexpr bool crossesToScripts()
{
    using D = std::decay_t<T>;
    // Types a script argument may be. ScriptValue itself is the dynamic value,
    // so it cannot be a parameter.
    return std::is_arithmetic_v<D> || std::is_enum_v<D> || std::is_same_v<D, std::string> ||
           std::is_same_v<D, glm::vec2> || std::is_same_v<D, glm::vec3> || std::is_same_v<D, glm::vec4> ||
           std::is_same_v<D, ScriptRef> || std::is_same_v<D, ScriptFnHandle> ||
           std::is_same_v<D, ScriptSelfHandle> ||
           ::ya::reflection::detail::ValueStructTrait<D>::value;
}

} // namespace ya::script

#include "Core/Scripting/ScriptBindingsDetail.h"

namespace ya::script
{

template <typename... Params>
constexpr std::size_t nativeOwnerCount()
{
    return (std::size_t{detail::isOwnerParameter<Params>()} + ... + std::size_t{0});
}

template <typename... Params>
constexpr std::size_t nativeOwnerSlot()
{
    if constexpr (sizeof...(Params) == 0) {
        return kNoOwnerSlot;
    }
    else {
        return detail::ownerSlotFrom<Params...>(0);
    }
}

template <typename Ret, typename... Params>
constexpr bool nativeSignatureOk()
{
    constexpr std::size_t owners    = nativeOwnerCount<Params...>();
    constexpr std::size_t receivers = (std::size_t{detail::isObjectReceiver<Params>()} + ... + std::size_t{0});
    if (owners > 1 || receivers > 1) {
        return false;
    }
    if (!detail::returnOk<Ret>()) {
        return false;
    }
    return (detail::parameterOk<Params>() && ... && true);
}

template <typename Ret, typename... Params>
NativeMethod fn(Ret (*function)(Params...))
{
    return detail::bindNative<Ret, Params...>(function);
}

template <typename F>
    requires requires { &std::remove_cvref_t<F>::operator(); }
NativeMethod fn(F&& functor)
{
    return detail::bindFunctor(std::forward<F>(functor), &std::remove_cvref_t<F>::operator());
}

template <typename Receiver, typename... Prefix, typename F>
NativeMethod fnVariadic(F&& functor)
{
    return detail::bindVariadic<Receiver, Prefix...>(std::forward<F>(functor));
}

} // namespace ya::script
