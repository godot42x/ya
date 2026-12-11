#pragma once

#include "Core/FName.h"
#include <any>
#include <functional>
#include <reflects-core/lib.h>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "glm/glm.hpp"
#include <glm/fwd.hpp>



namespace ya::reflection
{



// ============================================================================
// 元数据构建器
// ============================================================================

struct Meta
{
    static inline const FName Color        = "color";
    static inline const FName Tooltip      = "tooltip";
    static inline const FName Category     = "category";
    static inline const FName DisplayName  = "display_name";
    static inline const FName EditableIf   = "editable_if";
    static inline const FName DisabledHint = "disabled_hint";
    /// Script-facing argument names for a reflected method, in signature order.
    static inline const FName Params       = "params";
    /// Number of trailing parameters a script may omit; see MetaBuilder::optional.
    static inline const FName OptionalTail = ::refl::kOptionalTailMeta;

    using EditablePredicate = std::function<bool(const void*)>;

    struct YA_CORE_API ManipulateSpec
    {
        enum Type
        {
            None,
            Slider,
            Drag,
            Input
        };

        ManipulateSpec() = default;
        ManipulateSpec(Type type, float min, float max, float step) : type(type), min(min), max(max), step(step) {}

        /// Defined out of line in Core/Reflection/PropertyAccessor.cpp: the key function, and the
        /// reason this type has one. A spec travels inside the reflection metadata's std::any, so
        /// the module that registers a property writes it and the editor reads it. A class with no
        /// key function gets a private type_info per image (measured: "weak private external" in
        /// both the test object and the editor's), and std::any_cast compares those, so the read
        /// throws bad_any_cast -- the editor then shows a property with no range instead of the
        /// range the registration asked for.
        virtual ~ManipulateSpec();

        Type  type = None;
        float min  = 0.0f;
        float max  = 1.0f;
        float step = 0.1f;

        static inline const FName name = "manipulator_spec";
    };
};

using ManipulatorType = Meta::ManipulateSpec::Type;


/**
 * @brief 元数据构建器
 */
template <typename T>
struct MetaBuilder
{
    Metadata meta;


    auto addFlag(FieldFlags flag)
    {
        meta.flags = (uint32_t)((FieldFlags)meta.flags | flag);
        return *this;
    }


    MetaBuilder& manipulate(float min, float max, float step = 0.1f, Meta::ManipulateSpec::Type type = Meta::ManipulateSpec::Slider)
        requires std::is_arithmetic_v<T>
    {
        meta.set(Meta::ManipulateSpec::name, Meta::ManipulateSpec{type, min, max, step});
        return *this;
    }

    MetaBuilder& color()
        requires std::is_same_v<T, glm::vec3> || std::is_same_v<T, glm::vec4>
    {
        meta.set(Meta::Color, true);
        return *this;
    }


    MetaBuilder& tooltip(const std::string& text)
    {
        meta.set(Meta::Tooltip, text);
        return *this;
    }

    /// Script-facing parameter names, in signature order. Documentation only; arity and types come
    /// from the reflected signature.
    MetaBuilder& params(std::vector<std::string> names)
    {
        meta.set(Meta::Params, std::move(names));
        return *this;
    }

    /// The last `count` parameters may be omitted by scripts; missing positions default to T{}.
    /// C++ default arguments are not part of the function type, so the count is explicit. Only
    /// zero-equivalent defaults (= {}, = 0, = false, = "") are representable.
    MetaBuilder& optional(int count)
        requires std::is_void_v<T>
    {
        meta.set(Meta::OptionalTail, count);
        return *this;
    }

    MetaBuilder& category(const std::string& category)
    {
        meta.set(Meta::Category, category);
        return *this;
    }

    MetaBuilder& displayName(const std::string& name)
    {
        meta.set(Meta::DisplayName, name);
        return *this;
    }
    MetaBuilder& transient()
    {
        addFlag(FieldFlags::Transient);
        return *this;
    }

    MetaBuilder& notSerialized()
    {
        addFlag(FieldFlags::NotSerialized);
        return *this;
    }

    /// Game UI: the field may be overridden per SceneWidgetEntry instance
    /// (UIDocument / entry overrides). Fields without this flag are rejected
    /// by UIInstanceOverrideSet::applyTo.
    MetaBuilder& instanceEditable()
    {
        addFlag(FieldFlags::InstanceEditable);
        return *this;
    }

    MetaBuilder& wrapper()
    {
        addFlag(FieldFlags::EditReadOnly);
        return *this;
    }

    template <typename Owner>
    MetaBuilder& editableIf(bool (Owner::*predicate)() const, const std::string& disabledHint = {})
    {
        meta.set(Meta::EditableIf,
                 Meta::EditablePredicate{[predicate](const void* owner) {
                     return owner && (static_cast<const Owner*>(owner)->*predicate)();
                 }});
        if (!disabledHint.empty()) {
            meta.set(Meta::DisabledHint, disabledHint);
        }
        return *this;
    }

    MetaBuilder& enableIf(const std::string& conditionExpr)
    {
        meta.set("enable_if", conditionExpr);
        return *this;
    }

    operator Metadata() const { return meta; }
};

// ============================================================================
// 方案3: 简化的宏定义（推荐使用）
// ============================================================================

/**
 * @brief 带元数据的属性定义
 *
 * 使用示例：
 * ```cpp
 * struct PlayerComponent {
 *     YA_PROPERTY(EditAnywhere, Range(0, 100))
 *     float health = 100.0f;
 *
 *     YA_PROPERTY(EditReadOnly)
 *     int level = 1;
 *
 *     YA_PROPERTY(NotSerialized)
 *     glm::vec3 cachedPosition;
 * };
 * ```
 */

// 辅助宏：将标记转换为元数据
#define YA_PROPERTY_META(...)                                                                   \
    [[maybe_unused]] static inline const ::ya::reflection::PropertyMetadata __meta_##__LINE__ = \
        ::ya::reflection::MetaBuilder().__VA_ARGS__;

// 属性标记（供未来扩展）
#define YA_PROPERTY(...) [[maybe_unused]]

} // namespace ya::reflection
