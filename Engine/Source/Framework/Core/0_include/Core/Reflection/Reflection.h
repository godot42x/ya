#pragma once

#include "Core/Common/FWD-std.h"



#include "Core/Profiling/StaticInitProfiler.h"

#include "Core/Reflection/DeferredInitializer.h"
#include "Core/Reflection/MetadataSupport.h"

#include "Core/Macro/VariadicMacros.h"
#include "Core/Reflection/PropertyExtensions.h"
#include "Core/Reflection/ValueFacets.h"

namespace ya
{
struct IComponent;
}


namespace ya::reflection::detail
{
// 前向声明 ExternalReflect
template <typename T>
struct ExternalReflect;

template <typename T>
struct ExternalEnumReflect;

// Constructor registration traits
template <typename T, typename... Args>
struct RegisterConstructorBase
{
    using type                            = T;
    using construct_args                  = refl::type_list<Args...>;
    static constexpr bool has_custom_ctor = true;
};

// Default trait - no custom constructor
template <typename T>
struct RegisterConstructor
{
    // Empty - indicates no custom constructor
    static constexpr bool has_custom_ctor = false;
};

// Type trait to check if a type has custom constructor registration
// Check if RegisterConstructor<T> has been specialized to inherit from RegisterConstructorBase
template <typename T>
inline constexpr bool has_custom_constructor_v = RegisterConstructor<T>::has_custom_ctor;

// Whole-value copy trait: a class opts in by declaring the
// `_reflectCopiesAsValue` member type (YA_REFLECT_COPIES_AS_VALUE inside the
// class body). Detection instead of specialization, so the declaration has no
// ordering constraints against the class's own reflection registration.
template <typename T, typename = void>
struct ValueCopyTrait : std::false_type
{};
template <typename T>
struct ValueCopyTrait<T, std::void_t<typename T::_reflectCopiesAsValue>> : std::true_type
{};

// Value struct projected to scripts by its reflected fields
// (YA_REFLECT_VALUE_STRUCT). The script layer does not name the type.
template <typename T, typename = void>
struct ValueStructTrait : std::false_type
{};
template <typename T>
struct ValueStructTrait<T, std::void_t<typename T::_reflectValueStruct>> : std::true_type
{};

// A static member function taken with `&Class::name` is a plain function pointer: not a member
// function pointer, and not a function itself (the pointee is). Checking both is what tells it
// apart from a static data member, whose address is a plain `T*`.
template <typename T>
inline constexpr bool is_free_function_pointer_v =
    std::is_pointer_v<T> && std::is_function_v<std::remove_pointer_t<T>>;

} // namespace ya::reflection::detail

// Convenience namespace alias
namespace ya::reflection
{
using detail::has_custom_constructor_v;
using detail::RegisterConstructor;
using detail::RegisterConstructorBase;
} // namespace ya::reflection

namespace ya
{

namespace reflection
{

namespace detail
{
// 检测是否支持外部反射
template <typename T, typename = void>
struct has_external_reflect : std::false_type
{};

template <typename T>
struct has_external_reflect<T, std::void_t<
                                   decltype(::ya::reflection::detail::ExternalReflect<T>::visit_properties(
                                       std::declval<T&>(),
                                       std::declval<int (*)(const char*, int&)>()))>> : std::true_type
{};

template <typename T>
inline constexpr bool has_external_reflect_v = has_external_reflect<T>::value;

} // namespace detail



template <typename T>
struct Visitor
{
    static void visit_properties(T& obj, auto&& visitor)
    {
        if constexpr (reflection::detail::has_external_reflect_v<T>) {
            ::ya::reflection::detail::ExternalReflect<T>::visit_properties(obj, std::forward<decltype(visitor)>(visitor));
        }
        else {
            obj.__visit_properties(std::forward<decltype(visitor)>(visitor));
        }
    }
};

template <>
struct Visitor<void>
{
    static void visit_properties(auto& obj, auto&& visitor) {
        (void) obj;
        (void) visitor;
    }
};


// inline void make_pretty_type_name(std::string_view &name)
// {
//     printf("name: %s\n", std::string(name).c_str());
//     if (name.starts_with("struct")) {
//         name.remove_prefix(6);
//     }
//     if (name.starts_with("class")) {
//         name.remove_prefix(5);
//     }
//     // trim leading spaces
//     while (*name.begin() == ' ') {
//         name.remove_prefix(1);
//     }
//     while (*name.rbegin() == ' ') {
//         name.remove_suffix(1);
//     }
//     printf("name': %s\n", std::string(name).c_str());
// }

} // namespace reflection


} // namespace ya



// Notes:
// - Invoked inside real_init, where `class_t` and `real_name` exist.
// - Arguments: the C++ type token, then the reflected name (std::string).
//   Both the class registry and this extension must use that same name.
// - The default extension is a no-op. Consumers may override it by redefining
//   ___YA_REFLECT_EXTENSION AFTER including this header and BEFORE their
//   reflected type definitions (the ECS layer does exactly that for
//   IComponent registration, see ECS/Component.h). This keeps core reflection
//   free of any ECS / game-layer dependency.
#ifndef ___YA_REFLECT_EXTENSION
    #define ___YA_REFLECT_EXTENSION(type_name, reflected_name) ((void)0);
#endif

// #define ___YA_CREATE_REGISTER(ClassName)                   \
//     std::string_view real_name = typeid(ClassName).name(); \
//     ::ya::reflection::make_pretty_type_name(real_name);    \
//     auto name = std::string(real_name);                    \
//     YA_PROFILE_STATIC_INIT(name.c_str());                  \
//     std::unique_ptr<::Register<class_t>> reg = std::make_unique<::Register<class_t>>(name);

// Default reflected name: the macro token, or the canonical compiler spelling
// when that token is a template (it contains '<'). Expanded inside real_init.
#define ___YA_REFLECT_DEFAULT_NAME(ClassName)                              \
    []() -> std::string {                                                  \
        constexpr std::string_view macroName = #ClassName;                \
        if constexpr (macroName.find('<') != std::string_view::npos) {    \
            return ::ya::canonical_type_name<class_t>();                   \
        }                                                                  \
        else {                                                             \
            return std::string(macroName);                                 \
        }                                                                  \
    }()

#define ___YA_CREATE_REGISTER_2(ReflectedNameExpr)             \
    std::string                           real_name = (ReflectedNameExpr); \
    YA_PROFILE_STATIC_INIT(real_name);                        \
    std::unique_ptr<::Register<class_t>> reg = nullptr;       \
    reg = std::make_unique<::Register<class_t>>(real_name);


#define ___YA_REFLECT_BEGIN_IMPL(ClassName, BaseClass, ReflectedNameExpr)                                                                         \
    using Super = BaseClass;                                                                                                                      \
                                                                                                                                                  \
  private:                                                                                                                                        \
    struct reflection_detail;                                                                                                                     \
    using _reflect_helper_class = reflection_detail; /* const std::string ge*/                                                                    \
    struct reflection_detail                                                                                                                      \
    {                                                                                                                                             \
        using class_t                        = ClassName;                                                                                         \
        using base_t                         = BaseClass;                                                                                         \
        static constexpr bool has_base_class = !std::is_same_v<base_t, void>;                                                                     \
                                                                                                                                                  \
        reflection_detail()                                                                                                                       \
        {                                                                                                                                         \
            ::ya::reflection::deferStaticInit([]() { reflection_detail::real_init(); });                                                          \
        }                                                                                                                                         \
        static void real_init()                                                                                                                   \
        {                                                                                                                                         \
            ___YA_CREATE_REGISTER_2(ReflectedNameExpr)                                                                                            \
                                                                                                                                                  \
            /* Register base class relationship if applicable */                                                                                  \
            if constexpr (has_base_class) {                                                                                                       \
                reg->template parentClass<base_t>();                                                                                              \
            }                                                                                                                                     \
            visit_static_fields([&reg](const char* name, auto member, auto meta) {                                                               \
                using MemberType = std::decay_t<decltype(member)>;                                                                                   \
                if constexpr (std::is_member_function_pointer_v<MemberType>) {                                                                       \
                    reg->function(name, member, meta);                                                                                               \
                }                                                                                                                                    \
                else if constexpr (::ya::reflection::detail::is_free_function_pointer_v<MemberType>) {                                               \
                    reg->staticFunction(name, member, meta);                                                                                         \
                }                                                                                                                                    \
                else {                                                                                                                               \
                    reg->property(name, member, meta);                                                                                               \
                                                                                                                                                     \
                    /* TODO: Move into reflects-core*/                                                                                            \
                    if constexpr (std::is_member_object_pointer_v<MemberType>) {                                                                     \
                        using FieldType = std::decay_t<decltype(std::declval<class_t>().*member)>;                                                   \
                        auto& registry  = ClassRegistry::instance();                                                                                 \
                        if (auto* cls = registry.getClass(ya::type_index_v<class_t>)) {                                                              \
                            if (auto* prop = cls->getProperty(name)) {                                                                               \
                                ::ya::reflection::PropertyContainerHelper::tryRegisterContainer<FieldType>(*prop);                                   \
                                ::ya::reflection::PropertyOptionalHelper::tryRegisterOptional<FieldType>(*prop);                                     \
                            }                                                                                                                        \
                        }                                                                                                                            \
                    }                                                                                                                                \
                }                                                                                                                                    \
            });                                                                                                                                   \
                                                                                                                                                  \
            /* Register constructors */                                                                                                           \
            register_constructors(*reg);                                                                                                          \
            /* Whole-value copy semantics (YA_REFLECT_COPIES_AS_VALUE) */                                                                          \
            if constexpr (::ya::reflection::detail::ValueCopyTrait<class_t>::value) {                                                              \
                reg->copiesAsValue();                                                                                                              \
            }                                                                                                                                      \
            if constexpr (::ya::reflection::detail::ValueStructTrait<class_t>::value) {                                                            \
                ::ya::reflection::markValueStruct<class_t>();                                                                                      \
            }                                                                                                                                      \
                                                                                                                                                  \
            ___YA_REFLECT_EXTENSION(ClassName, real_name)                                                                                         \
        }                                                                                                                                         \
        template <typename Visitor>                                                                                                               \
        static void visit_fields(void* obj, Visitor&& visitor)                                                                                    \
        {                                                                                                                                         \
            visit_static_fields([&obj, &visitor](const char* name, auto member, auto /*meta*/) {                                                  \
                using MemberType = std::decay_t<decltype(member)>;                                                                                   \
                if constexpr (std::is_member_object_pointer_v<MemberType>) {                                                                         \
                    using ClassType     = class_t;                                                                                                   \
                    using FieldType     = std::decay_t<decltype(std::declval<ClassType&>().*member)>;                                                \
                    FieldType& fieldRef = static_cast<ClassType*>(obj)->*member;                                                                     \
                    std::forward<Visitor>(visitor)(name, fieldRef);                                                                                  \
                }                                                                                                                                    \
                else {                                                                                                                               \
                    (void)name; /* functions and static data members have no per-object field */                                                     \
                }                                                                                                                                    \
            });                                                                                                                                   \
        }                                                                                                                                         \
                                                                                                                                                  \
        /* Constructor registration using trait-based approach */                                                                                 \
        template <typename RegType>                                                                                                               \
        static void register_constructors(RegType& reg)                                                                                           \
        {                                                                                                                                         \
            register_constructors_impl(reg);                                                                                                      \
        }                                                                                                                                         \
                                                                                                                                                  \
        template <typename RegType>                                                                                                               \
        static void register_constructors_impl(RegType& reg)                                                                                      \
        {                                                                                                                                         \
            using ConstructorTrait = ::ya::reflection::detail::RegisterConstructor<class_t>;                                                      \
            if constexpr (ConstructorTrait::has_custom_ctor) {                                                                                    \
                /* Use custom constructor from trait in your code for extension */                                                                \
                register_constructor_from_trait(reg, ConstructorTrait{});                                                                         \
            }                                                                                                                                     \
            /* register default constructor if could */                                                                                           \
            if constexpr (std::is_default_constructible_v<class_t>) {                                                                             \
                reg.template constructor<>();                                                                                                     \
            }                                                                                                                                     \
        }                                                                                                                                         \
                                                                                                                                                  \
        template <typename RegType, typename ConstructClassType, typename... Args>                                                                \
        static void register_constructor_from_trait(RegType& reg, ::ya::reflection::detail::RegisterConstructorBase<ConstructClassType, Args...>) \
        {                                                                                                                                         \
            reg.template constructor<Args...>();                                                                                                  \
        }                                                                                                                                         \
        template <typename Visitor>                                                                                                               \
        static void visit_static_fields(Visitor&& visitor)                                                                                        \
        {                                                                                                                                         \
            (void)visitor; // no entry reduce warning

// 支持 1 个参数（无父类）或 2 个参数（有父类）
#define YA_REFLECT_BEGIN(...) \
    YA_EXPAND(YA_CALL_MACRO_N(___YA_REFLECT_BEGIN_, __VA_ARGS__)(__VA_ARGS__))

#define ___YA_REFLECT_BEGIN_1(ClassName) \
    ___YA_REFLECT_BEGIN_IMPL(ClassName, void, ___YA_REFLECT_DEFAULT_NAME(ClassName))

#define ___YA_REFLECT_BEGIN_2(ClassName, BaseClass) \
    ___YA_REFLECT_BEGIN_IMPL(ClassName, BaseClass, ___YA_REFLECT_DEFAULT_NAME(ClassName))

// Explicit reflected name. The string is the persistent identity; the C++
// type token is unchanged. Use this when nested types would otherwise share
// a reflected name.
//   YA_REFLECT_BEGIN_NAMED(FPhongFamilyParams, "MaterialFamily::phong")
//   YA_REFLECT_BEGIN_NAMED(Derived, "Owner::Derived", Base)
#define YA_REFLECT_BEGIN_NAMED(...) \
    YA_EXPAND(YA_CALL_MACRO_N(___YA_REFLECT_BEGIN_NAMED_, __VA_ARGS__)(__VA_ARGS__))

#define ___YA_REFLECT_BEGIN_NAMED_2(ClassName, ReflectedName) \
    ___YA_REFLECT_BEGIN_IMPL(ClassName, void, ReflectedName)

#define ___YA_REFLECT_BEGIN_NAMED_3(ClassName, ReflectedName, BaseClass) \
    ___YA_REFLECT_BEGIN_IMPL(ClassName, BaseClass, ReflectedName)

// YA_REFLECT_FIELD: collect compile-time field list (+ metadata)
#define YA_REFLECT_FIELD(FieldName, ...) \
    std::forward<Visitor>(visitor)(#FieldName, &class_t::FieldName, ::ya::reflection::MetaBuilder<decltype(class_t::FieldName)>() __VA_ARGS__);

#define YA_REFLECT_FIELD_SPEC(FieldName, Field, ...) \
    std::forward<Visitor>(visitor)(#FieldName, &Field, ::ya::reflection::MetaBuilder<decltype(Field)>() __VA_ARGS__);

// YA_REFLECT_METHOD: collect a member or static member function (+ metadata); the visitor routes
// it by member kind (member function, static function, or data member)
#define YA_REFLECT_METHOD(MethodName, ...) \
    std::forward<Visitor>(visitor)(#MethodName, &class_t::MethodName, ::ya::reflection::MetaBuilder<void>() __VA_ARGS__);

// Macro for easy constructor registration
// Usage: YA_REGISTER_CONSTRUCTOR(MyClass, int, float)
//        YA_REGISTER_CONSTRUCTOR(MyClass)  // for default constructor (explicit)
#define YA_REGISTER_CONSTRUCTOR(...) \
    YA_EXPAND(YA_CALL_MACRO_N(___YA_REGISTER_CONSTRUCTOR_, __VA_ARGS__)(__VA_ARGS__))

#define ___YA_REGISTER_CONSTRUCTOR_IMPL(ClassName, ...)                  \
    namespace ya::reflection::detail                                     \
    {                                                                    \
    template <>                                                          \
    struct RegisterConstructor<ClassName>                                \
        : RegisterConstructorBase<ClassName, __VA_ARGS__>                \
    {};                                                                  \
    }

#define ___YA_REGISTER_CONSTRUCTOR_1(ClassName)                          \
    namespace ya::reflection::detail                                     \
    {                                                                    \
    template <>                                                          \
    struct RegisterConstructor<ClassName>                                \
        : RegisterConstructorBase<ClassName>                             \
    {};                                                                  \
    }

#define ___YA_REGISTER_CONSTRUCTOR_2(ClassName, ...) ___YA_REGISTER_CONSTRUCTOR_IMPL(ClassName, __VA_ARGS__)
#define ___YA_REGISTER_CONSTRUCTOR_3(ClassName, ...) ___YA_REGISTER_CONSTRUCTOR_IMPL(ClassName, __VA_ARGS__)
#define ___YA_REGISTER_CONSTRUCTOR_4(ClassName, ...) ___YA_REGISTER_CONSTRUCTOR_IMPL(ClassName, __VA_ARGS__)
#define ___YA_REGISTER_CONSTRUCTOR_5(ClassName, ...) ___YA_REGISTER_CONSTRUCTOR_IMPL(ClassName, __VA_ARGS__)
#define ___YA_REGISTER_CONSTRUCTOR_6(ClassName, ...) ___YA_REGISTER_CONSTRUCTOR_IMPL(ClassName, __VA_ARGS__)
#define ___YA_REGISTER_CONSTRUCTOR_7(ClassName, ...) ___YA_REGISTER_CONSTRUCTOR_IMPL(ClassName, __VA_ARGS__)
#define ___YA_REGISTER_CONSTRUCTOR_8(ClassName, ...) ___YA_REGISTER_CONSTRUCTOR_IMPL(ClassName, __VA_ARGS__)
#define ___YA_REGISTER_CONSTRUCTOR_9(ClassName, ...) ___YA_REGISTER_CONSTRUCTOR_IMPL(ClassName, __VA_ARGS__)
#define ___YA_REGISTER_CONSTRUCTOR_10(ClassName, ...) ___YA_REGISTER_CONSTRUCTOR_IMPL(ClassName, __VA_ARGS__)
#define ___YA_REGISTER_CONSTRUCTOR_11(ClassName, ...) ___YA_REGISTER_CONSTRUCTOR_IMPL(ClassName, __VA_ARGS__)
#define ___YA_REGISTER_CONSTRUCTOR_12(ClassName, ...) ___YA_REGISTER_CONSTRUCTOR_IMPL(ClassName, __VA_ARGS__)
#define ___YA_REGISTER_CONSTRUCTOR_13(ClassName, ...) ___YA_REGISTER_CONSTRUCTOR_IMPL(ClassName, __VA_ARGS__)
#define ___YA_REGISTER_CONSTRUCTOR_14(ClassName, ...) ___YA_REGISTER_CONSTRUCTOR_IMPL(ClassName, __VA_ARGS__)
#define ___YA_REGISTER_CONSTRUCTOR_15(ClassName, ...) ___YA_REGISTER_CONSTRUCTOR_IMPL(ClassName, __VA_ARGS__)
#define ___YA_REGISTER_CONSTRUCTOR_16(ClassName, ...) ___YA_REGISTER_CONSTRUCTOR_IMPL(ClassName, __VA_ARGS__)

// Declare whole-value copy semantics for a reflected class: ReflectionCopier
// assigns the whole value with the C++ copy-assign (one step) instead of
// recursing over reflected fields. Place INSIDE the class body, after
// YA_REFLECT_END.
#define YA_REFLECT_COPIES_AS_VALUE() public: using _reflectCopiesAsValue = void;

// This reflected struct crosses to scripts as its fields. Place INSIDE the
// class body, after YA_REFLECT_END. The script layer never lists the type.
#define YA_REFLECT_VALUE_STRUCT() public: using _reflectValueStruct = void;

// clang-format off
#define YA_REFLECT_END()                                                                               \
        }                                                                                               \
    };                                                                                                  \
    static inline _reflect_helper_class _reflect_helper_instance{};                                     \
                                                                                                        \
  public:                                                                                               \
    static void __ensure_reflection_registered()                                                        \
    {                                                                                                   \
        (void)_reflect_helper_instance;                                                                  \
    }                                                                                                   \
                                                                                                        \
    template <typename __ReflectVisitor>                                                                \
    void __visit_properties(__ReflectVisitor &&visitor)                                                 \
    {                                                                                                   \
        reflection_detail::visit_fields(this, std::forward<__ReflectVisitor>(visitor));                 \
    }
// clang-format on



// ============================================================================
// 外部反射 BEGIN/END 宏（用于第三方类型）
// ============================================================================
#define YA_REFLECT_EXTERNAL_FIELD(FieldName, ...) YA_REFLECT_FIELD(FieldName, __VA_ARGS__)


// ============================================================================
// 枚举反射宏 (YA_REFLECT_ENUM_*)
// ============================================================================


#define YA_REFLECT_ENUM_BEGIN(EnumType)  \
    namespace ya::reflection::detail     \
    {                                    \
    template <>                          \
    struct ExternalEnumReflect<EnumType> \
    {                                    \
        struct _reflecting_type          \
        {                                \
            using _EnumType = EnumType;  \
            _reflecting_type()           \
            {                            \
                ::ya::reflection::deferStaticInit([]() {                            \
                RegisterEnum<_EnumType> reg(#EnumType, ::ya::type_index_v<_EnumType>);  \
                reg

#define YA_REFLECT_ENUM_VALUE(ValueName) .value(#ValueName, _EnumType::ValueName)
#define YA_REFLECT_ENUM_VALUE_NAMED(ValueName, DisplayName) .value(DisplayName, _EnumType::ValueName)


// clang-format off
#define YA_REFLECT_ENUM_END()                                   \
                    ;                                           \
                });                                             \
            }                                                   \
        };                                                      \
        static inline _reflecting_type _g_ya_enum_reflect_instance_;  \
    };                                                        \
    }
// clang-format on



#define YA_REFLECT_BEGIN_EXTERNAL(ClassName)                  \
    namespace ya::reflection::detail                          \
    {                                                         \
    template <>                                               \
    struct ExternalReflect<ClassName>                         \
    {                                                         \
        static constexpr bool has_external_reflection = true; \
        ___YA_REFLECT_BEGIN_IMPL(ClassName, void, ___YA_REFLECT_DEFAULT_NAME(ClassName))


// clang-format off
#define YA_REFLECT_END_EXTERNAL()             \
        YA_REFLECT_END()                      \
    };                                        \
    } /* close ya::reflection::detail */
// clang-format on
