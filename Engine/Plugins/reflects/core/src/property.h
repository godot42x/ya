#pragma once

#include <any>
#include <functional>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <unordered_map>
#include <variant>

#include "meta_value.h"
#include "reflects-core/api.h"
#include "type_index.h"



struct Metadata
{
    // No name here: the owning Field already carries one, and this copy was
    // never written or read. Dropping it removes a std::string (24 bytes plus a
    // heap allocation once non-empty) from every Property and Function.
    uint32_t flags = 0;

    std::unordered_map<std::string, std::any> metas;

    // Set simple types (stored in variant)
    template <typename T>
    void set(const std::string &key, const T &value)
    {
        metas[key] = value;
    }

    // Get complex types (from std::any)
    template <typename T>
    T get(const std::string &key) const
    {
        auto it = metas.find(key);
        if (it != metas.end()) {
            return std::any_cast<T>(it->second);
        }
        throw std::runtime_error("Metadata key not found: " + key);
    }

    bool hasMeta(const std::string &key) const
    {
        return metas.find(key) != metas.end();
    }

    // Check if any metadata exists (used to determine if registration is needed)
    bool hasAnyMetadata() const
    {
        return flags != 0 || !metas.empty();
    }

    bool hasFlag(uint32_t flag) const
    {
        return (flags & flag) != 0;
    }
    template <typename T>
        requires std::is_enum_v<T>
    bool hasFlag(T flag) const
    {
        return (flags & static_cast<uint32_t>(flag)) != 0;
    }
};



// ============================================================================
// Field - Base for Property and Function (includes metadata support)
// ============================================================================

enum class FieldFlags : uint32_t
{
    None               = 0,
    EditAnywhere       = 1 << 0, // Editable in editor
    EditReadOnly       = 1 << 1, // Read-only
    NotSerialized      = 1 << 2, // Don't serialize
    Transient          = 1 << 3, // Temporary variable (not saved)
    Category           = 1 << 4, // Category
    Replicated         = 1 << 5, // Network replication
    // Function-specific flags
    Exec              = 1 << 10, // Execution function
    Wrapper           = 1 << 11, // Wrapper type(like struct A{B value}; plain display inner type B)
    InstanceEditable  = 1 << 12, // Game UI: overridable per SceneWidgetEntry instance
};

inline FieldFlags operator|(FieldFlags a, FieldFlags b)
{
    return static_cast<FieldFlags>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}

inline bool operator&(FieldFlags a, FieldFlags b)
{
    return (static_cast<uint32_t>(a) & static_cast<uint32_t>(b)) != 0;
}
struct Field
{
    std::string name;
    Metadata    metadata;
    /// 0 is the process-lifetime registry. A loaded module stamps its own id.
    uint32_t moduleId = 0;

    // ============================================================================
    // Metadata support - shared by Property and Function
    // ============================================================================

    Metadata &getMetadata()
    {
        return metadata;
    }
    const Metadata &getMetadata() const
    {
        return metadata;
    }
};

// ============================================================================
// MARK: Property
// Note: Reference types (T&) are not supported in the reflection system.
// If you need reference semantics, use pointer types (T*) instead.
// ============================================================================
struct Property : public Field
{
    bool        bConst           = false;
    bool        bStatic          = false;
    bool        bPointer         = false; ///< True if the property type is a pointer (T*)
    refl::type_index_t typeIndex        = 0;
    refl::type_index_t pointeeTypeIndex = 0; ///< If bPointer, the type index of the pointee type (T in T*)
    // Interned, so the many properties of one type share one string instead of
    // each holding a copy: typeName is typeid spelling, and a scene has far more
    // properties than distinct types. Empty when never set.
    std::shared_ptr<const std::string> typeName;

    // Byte offset of the member inside its declaring class, or kNoMemberOffset
    // when the property is static (no instance) or was registered through a path
    // that cannot supply one. A member property's address is
    // (char*)instance + memberOffset, which is what the address getters below
    // compute -- the field lets the hot path skip the std::function call.
    static constexpr std::size_t kNoMemberOffset = static_cast<std::size_t>(-1);
    std::size_t memberOffset = kNoMemberOffset;

    [[nodiscard]] bool hasMemberOffset() const { return memberOffset != kNoMemberOffset; }

    // ============================================================================
    // Runtime Reflection - Pointer-based access (no std::any)
    // ============================================================================

    // Get const pointer to the property's address in an object
    // For static properties, obj can be nullptr
    std::function<const void *(const void *)> addressGetter;

    // Get mutable pointer to the property's address in an object
    // Only valid for non-const members; nullptr for static/const members
    std::function<void *(void *)> addressGetterMutable;

    // bPointer 成员：从成员地址读出 pointee。空指针返回 data()==nullptr 的 Ref。
    refl::MetaValue (*pointeeOf)(void *member) = nullptr;

    // Get type name (for debugging only)
    std::string getTypeName() const
    {
        return typeName ? *typeName : std::string{};
    }

    // Intern a type name. Registration paths use this instead of assigning, so
    // every property of one type shares a single allocation.
    REFLECTS_CORE_API void setTypeName(std::string name);

    // Get property value (typed access via pointer)
    template <typename T>
    T getValue(const void *obj) const
    {
        if (!addressGetter) {
            throw std::runtime_error("No addressGetter available for property: " + name);
        }
        const void *addr = addressGetter(obj);
        if (!addr) {
            throw std::runtime_error("addressGetter returned null for property: " + name);
        }
        return *static_cast<const T *>(addr);
    }

    // Set property value (typed access via pointer)
    template <typename T>
    void setValue(void *obj, const T &val)
    {
        if (bConst) {
            throw std::runtime_error("Cannot set const property: " + name);
        }
        if (!addressGetterMutable) {
            throw std::runtime_error("No addressGetterMutable available for property: " + name);
        }
        void *addr = addressGetterMutable(obj);
        if (!addr) {
            throw std::runtime_error("addressGetterMutable returned null for property: " + name);
        }
        *static_cast<T *>(addr) = val;
    }

    // Get raw const pointer to property
    const void *getAddress(const void *obj) const
    {
        return addressGetter ? addressGetter(obj) : nullptr;
    }

    // Get raw mutable pointer to property
    void *getMutableAddress(void *obj) const
    {
        return addressGetterMutable ? addressGetterMutable(obj) : nullptr;
    }

    template <typename T>
    bool isType() const
    {
        return typeIndex == refl::type_index_v<T>;
    }

    // 成员存储的借用引用。const 成员是 const Ref。
    refl::MetaValue ref(void *obj) const
    {
        const bool readOnly = bConst || !addressGetterMutable;
        void      *addr     = nullptr;
        if (!readOnly) {
            addr = addressGetterMutable(obj);
        }
        else if (addressGetter) {
            addr = const_cast<void *>(addressGetter(obj));
        }
        if (!addr) {
            throw std::runtime_error("property address is null: " + name);
        }
        return refl::MetaValue::ref(typeIndex, addr, readOnly);
    }

    // bPointer 成员指向的对象。写入落在 pointee 上；指针为空时 data()==nullptr。
    refl::MetaValue pointee(void *obj) const
    {
        if (!bPointer || pointeeOf == nullptr) {
            throw std::runtime_error("property is not a pointer: " + name);
        }
        void *slot = nullptr;
        if (addressGetterMutable) {
            slot = addressGetterMutable(obj);
        }
        else if (addressGetter) {
            slot = const_cast<void *>(addressGetter(obj));
        }
        if (!slot) {
            throw std::runtime_error("property address is null: " + name);
        }
        return pointeeOf(slot);
    }
};
