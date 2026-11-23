#pragma once

#include "Core/Api.h"
#include "Core/TypeIndex.h"

#include <memory>
#include <optional>
#include <type_traits>

namespace ya::reflection
{

/// A field whose presence is part of its value: an absent optional must not
/// overwrite anything, so the serializer cannot treat it like a plain value.
/// The optional counterpart of ContainerTraits/IContainerProperty.
template <typename T>
struct OptionalTraits
{
    static constexpr bool IsOptional = false;
};

template <typename T>
struct OptionalTraits<std::optional<T>>
{
    static constexpr bool IsOptional = true;
    using ValueType = T;
};

template <typename T>
inline constexpr bool is_optional_v = OptionalTraits<std::remove_cvref_t<T>>::IsOptional;

/// Type-erased access to one std::optional field. Stateless: every method takes
/// the address of the optional it operates on.
struct IOptionalProperty
{
    virtual ~IOptionalProperty() = default;

    [[nodiscard]] virtual bool        hasValue(const void* optionalPtr) const = 0;
    virtual void                      reset(void* optionalPtr) const          = 0;
    virtual void                      emplace(void* optionalPtr) const        = 0;
    [[nodiscard]] virtual void*       valuePtr(void* optionalPtr) const       = 0;
    [[nodiscard]] virtual const void* valuePtr(const void* optionalPtr) const = 0;
    [[nodiscard]] virtual type_index_t valueTypeIndex() const                 = 0;
};

template <typename T>
class OptionalProperty final : public IOptionalProperty
{
    using OptionalType = std::optional<T>;

  public:
    [[nodiscard]] bool hasValue(const void* optionalPtr) const override
    {
        return static_cast<const OptionalType*>(optionalPtr)->has_value();
    }

    void reset(void* optionalPtr) const override
    {
        static_cast<OptionalType*>(optionalPtr)->reset();
    }

    void emplace(void* optionalPtr) const override
    {
        static_cast<OptionalType*>(optionalPtr)->emplace();
    }

    [[nodiscard]] void* valuePtr(void* optionalPtr) const override
    {
        auto* optional = static_cast<OptionalType*>(optionalPtr);
        return optional->has_value() ? std::addressof(*optional) : nullptr;
    }

    [[nodiscard]] const void* valuePtr(const void* optionalPtr) const override
    {
        const auto* optional = static_cast<const OptionalType*>(optionalPtr);
        return optional->has_value() ? std::addressof(*optional) : nullptr;
    }

    [[nodiscard]] type_index_t valueTypeIndex() const override
    {
        return ::ya::type_index_v<T>;
    }
};

template <typename T>
std::unique_ptr<IOptionalProperty> createOptionalProperty()
{
    using ValueType = typename OptionalTraits<std::remove_cvref_t<T>>::ValueType;
    return std::make_unique<OptionalProperty<ValueType>>();
}

} // namespace ya::reflection
