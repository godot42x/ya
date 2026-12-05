/**
 * @file PropertyExtensions.h
 * @brief Property 扩展 - 添加容器支持
 *
 * 为现有的 Property 系统添加容器元数据和访问器
 */

#pragma once

#include "Core/Api.h"
#include "Core/Reflection/ContainerProperty.h"
#include "Core/Reflection/ContainerTraits.h"
#include "Core/Reflection/OptionalProperty.h"
#include <reflects-core/lib.h>

namespace ya::reflection
{

/**
 * @brief Property 容器扩展数据
 * 附加到 Property::metadata 中
 */
struct ContainerPropertyExtension
{
    // Move-only: the accessor is a unique_ptr. Stating the move keeps the struct
    // usable as a return value, and deleting the copy stops MSVC from instantiating
    // a copy that could never compile.
    ContainerPropertyExtension() = default;
    ContainerPropertyExtension(ContainerPropertyExtension&&) noexcept = default;
    ContainerPropertyExtension& operator=(ContainerPropertyExtension&&) noexcept = default;
    ContainerPropertyExtension(const ContainerPropertyExtension&) = delete;
    ContainerPropertyExtension& operator=(const ContainerPropertyExtension&) = delete;

    bool                                isContainer = false;
    EContainer                          containerType;
    std::unique_ptr<IContainerProperty> containerAccessor; // 类型擦除的容器访问器

    // 便捷方法
    bool hasContainer() const { return isContainer && containerAccessor != nullptr; }
};

namespace detail
{
/// Registers the container extension for a field type, owned process-wide by Core.
/// Keyed by the field's stable type index so every image sees one entry even
/// though the extension object is created in whichever module reflects the field.
YA_CORE_API void registerContainerExtension(::refl::type_index_t typeIndex,
                                            EContainer            containerType,
                                            std::unique_ptr<IContainerProperty> accessor);
/// Process-wide lookup; never creates or defaults an extension.
YA_CORE_API const ContainerPropertyExtension *findContainerExtension(::refl::type_index_t typeIndex);
} // namespace detail

/// Presence-aware field extension, mirroring ContainerPropertyExtension.
struct OptionalPropertyExtension
{
    OptionalPropertyExtension() = default;
    OptionalPropertyExtension(OptionalPropertyExtension&&) noexcept = default;
    OptionalPropertyExtension& operator=(OptionalPropertyExtension&&) noexcept = default;
    OptionalPropertyExtension(const OptionalPropertyExtension&) = delete;
    OptionalPropertyExtension& operator=(const OptionalPropertyExtension&) = delete;

    bool                               isOptional = false;
    std::unique_ptr<IOptionalProperty> optionalAccessor;

    [[nodiscard]] bool hasOptional() const { return isOptional && optionalAccessor != nullptr; }
};

namespace detail
{
/// Registers the optional accessor for a field type, keyed by the field's
/// stable type index so every image sees one entry.
YA_CORE_API void registerOptionalExtension(::refl::type_index_t typeIndex,
                                           std::unique_ptr<IOptionalProperty> accessor);
/// Process-wide lookup; never creates or defaults an extension.
YA_CORE_API const OptionalPropertyExtension *findOptionalExtension(::refl::type_index_t typeIndex);
} // namespace detail

/**
 * @brief 为 Property 添加容器支持
 */
class PropertyContainerHelper
{
  public:
    /**
     * @brief 检测并注册容器元数据
     */
    template <typename FieldType>
    static void tryRegisterContainer(Property &prop)
    {
        if constexpr (is_container_v<FieldType>) {
            detail::registerContainerExtension(prop.typeIndex, ContainerTraits<FieldType>::Type,
                                               createContainerProperty<FieldType>());
        }
    }

    static const ContainerPropertyExtension *getContainerExtension(const Property &prop)
    {
        return detail::findContainerExtension(prop.typeIndex);
    }

    /**
     * @brief 检查 Property 是否为容器
     */
    static bool isContainer(const Property &prop)
    {
        auto *ext = getContainerExtension(prop);
        return ext && ext->hasContainer();
    }

    /**
     * @brief 获取容器访问器
     */
    static IContainerProperty *getContainerAccessor(const Property &prop)
    {
        auto *ext = getContainerExtension(prop);
        // return ext ? ext->containerAccessor.get() : nullptr;
        return ext->containerAccessor.get();
    }

    /**
     * @brief 遍历容器元素 - Vector/Set 版本
     *
     * @param prop 容器属性
     * @param containerPtr 容器实例指针
     * @param visitor 访问器函数 (size_t index, void* elementPtr, uint32_t elementTypeIndex)
     */
    template <typename Visitor>
    static void iterateContainer(const Property &prop, void *containerPtr, Visitor &&visitor)
    {
        auto *accessor = getContainerAccessor(prop);
        if (!accessor) {
            return;
        }

        auto   iterator = accessor->createIterator(containerPtr);
        size_t index    = 0;

        while (iterator->hasNext()) {
            void    *elementPtr       = iterator->getElementPtr();
            type_index_t elementTypeIndex = iterator->getElementTypeIndex();

            std::forward<Visitor>(visitor)(index, elementPtr, elementTypeIndex);

            iterator->next();
            ++index;
        }
    }

    /**
     * @brief 遍历 Map 容器元素
     *
     * @param prop 容器属性
     * @param containerPtr 容器实例指针
     * @param visitor 访问器函数 (void* keyPtr, uint32_t keyTypeIndex, void* valuePtr, uint32_t valueTypeIndex)
     */
    template <typename Visitor>
    static void iterateMapContainer(const Property &prop, void *containerPtr, Visitor &&visitor)
    {
        auto *accessor = getContainerAccessor(prop);
        if (!accessor || !accessor->isMapLike()) {
            return;
        }

        auto iterator = accessor->createIterator(containerPtr);

        while (iterator->hasNext()) {
            void    *keyPtr         = iterator->getKeyPtr();
            type_index_t keyTypeIndex   = iterator->getKeyTypeIndex();
            void    *valuePtr       = iterator->getElementPtr();
            type_index_t valueTypeIndex = iterator->getElementTypeIndex();

            std::forward<Visitor>(visitor)(keyPtr, keyTypeIndex, valuePtr, valueTypeIndex);

            iterator->next();
        }
    }
};

/**
 * @brief 为 Property 添加 optional 支持
 */
class PropertyOptionalHelper
{
  public:
    template <typename FieldType>
    static void tryRegisterOptional(Property &prop)
    {
        if constexpr (is_optional_v<FieldType>) {
            using ValueType = typename OptionalTraits<std::remove_cvref_t<FieldType>>::ValueType;
            detail::registerOptionalExtension(prop.typeIndex, createOptionalProperty<FieldType>());
            // The field type is the optional, so an optional-of-container never
            // registers the container layer itself.
            if constexpr (is_container_v<ValueType>) {
                detail::registerContainerExtension(type_index_v<ValueType>,
                                                   ContainerTraits<ValueType>::Type,
                                                   createContainerProperty<ValueType>());
            }
        }
    }

    static const OptionalPropertyExtension *getOptionalExtension(const Property &prop)
    {
        return detail::findOptionalExtension(prop.typeIndex);
    }

    static bool isOptional(const Property &prop)
    {
        const auto *ext = getOptionalExtension(prop);
        return ext != nullptr && ext->hasOptional();
    }

    static IOptionalProperty *getOptionalAccessor(const Property &prop)
    {
        const auto *ext = getOptionalExtension(prop);
        return ext == nullptr ? nullptr : ext->optionalAccessor.get();
    }
};

} // namespace ya::reflection
