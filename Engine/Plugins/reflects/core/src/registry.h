#pragma once

#include "class.h"
#include "enum.h"
#include "lib.h"
#include "type_index.h"
#include "type_ops.h"



#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>


// namespace refl

using ModuleId = uint32_t;
inline constexpr ModuleId kBuiltinModule = 0;

struct RegistryListener
{
    uint64_t                         id = 0;
    std::function<void(uint64_t)>    fn;
};

// MARK: ClassRegistry
struct ClassRegistry
{
    /// First registration of a function name wins. Later `function()` calls keep
    /// the existing entry and, when set, notify the host (script bindings log it).
    std::function<void(const Class &cls, const std::string &functionName)> duplicateFunctionHook;

    [[nodiscard]] uint64_t version() const { return _version; }
    [[nodiscard]] ModuleId registrationModule() const { return _registrationModule; }

    void setRegistrationModule(ModuleId moduleId) { _registrationModule = moduleId; }

    ModuleId allocateModule()
    {
        if (_nextModule == 0) {
            _nextModule = 1;
        }
        return _nextModule++;
    }

    /// Process-lifetime records (module 0) stay. Anything else is removed, then listeners run.
    REFLECTS_CORE_API void unregisterModule(ModuleId moduleId);

    uint64_t addListener(std::function<void(uint64_t)> listener)
    {
        const uint64_t id = ++_nextListener;
        _listeners.push_back(RegistryListener{id, std::move(listener)});
        return id;
    }

    void removeListener(uint64_t id)
    {
        std::erase_if(_listeners, [id](const RegistryListener &listener) { return listener.id == id; });
    }

    void noteChanged()
    {
        ++_version;
        const std::vector<RegistryListener> listeners = _listeners;
        for (const RegistryListener &listener : listeners) {
            if (listener.fn) {
                listener.fn(_version);
            }
        }
    }

    static REFLECTS_CORE_API ClassRegistry &instance();

    template <typename T>
    std::shared_ptr<Class> registerClass(const std::string &name, Class *classInfo)
    {
        std::unique_ptr<Class> owned(classInfo);
        const auto             id = refl::type_index_v<T>;
        // registerType 对 id / 名字冲突抛异常，且抛前不改注册表。owned 在抛出时仍持有 classInfo。
        refl::TypeRegistry::instance().registerType<T>(name);

        if (const auto byType = typeIdMap.find(id); byType != typeIdMap.end()) {
            return byType->second;
        }

        auto ptr       = std::shared_ptr<Class>(owned.release());
        ptr->typeIndex = id;
        ptr->moduleId  = _registrationModule;
        classes[name]  = ptr;
        typeIdMap[id]  = ptr;
        noteChanged();
        return classes[name];
    }

    Class *getClass(refl::type_index_t typeId)
    {
        auto it = typeIdMap.find(typeId);
        return it != typeIdMap.end() ? it->second.get() : nullptr;
    }

    Class *getClass(const std::string &name)
    {
        auto it = classes.find(name);
        return it != classes.end() ? it->second.get() : nullptr;
    }

    /// Visit every registered class. The visitor sees a stable snapshot of the
    /// registry's class list; registering another class inside the visitor is
    /// not supported (it would invalidate the iteration).
    template <typename Visitor>
    void forEachClass(Visitor &&visitor) const
    {
        for (const auto &[name, cls] : classes) {
            (void)name;
            visitor(*cls);
        }
    }


    // 通过类名字符串动态创建实例
    template <typename... Args>
    void *createInstance(const std::string &className, Args &&...args)
    {
        Class *cls = getClass(className);
        if (!cls) {
            throw std::runtime_error("Class not found: " + className);
        }
        return cls->createInstance(std::forward<Args>(args)...);
    }

    // 销毁动态创建的实例
    void destroyInstance(const std::string &className, void *obj)
    {
        Class *cls = getClass(className);
        if (!cls) {
            throw std::runtime_error("Class not found: " + className);
        }
        cls->destroyInstance(obj);
    }

    // MARK: Inheritance
    void registerInheritance(refl::type_index_t childTypeId, refl::type_index_t parentTypeId)
    {
        auto& children = parentToChildren[parentTypeId];
        if (std::ranges::find(children, childTypeId) == children.end()) {
            children.push_back(childTypeId);
            _parentLinks.push_back(ParentLink{childTypeId, parentTypeId, _registrationModule});
            noteChanged();
        }
    }

    bool isDerivedFrom(refl::type_index_t childTypeId, refl::type_index_t parentTypeId)
    {
        auto it = parentToChildren.find(parentTypeId);
        if (it != parentToChildren.end()) {
            const auto &children = it->second;
            return std::ranges::find(children, childTypeId) != children.end();
        }
        return false;
    }


    // 检查类是否已注册
    bool hasClass(const std::string &name) const
    {
        return classes.find(name) != classes.end();
    }
    bool hasClass(refl::type_index_t typeId) const
    {
        return typeIdMap.find(typeId) != typeIdMap.end();
    }

  private:
    struct ParentLink
    {
        refl::type_index_t child    = 0;
        refl::type_index_t parent   = 0;
        ModuleId           moduleId = kBuiltinModule;
    };

    std::unordered_map<std::string, std::shared_ptr<Class>> classes;
    std::unordered_map<refl::type_index_t, std::shared_ptr<Class>> typeIdMap;
    // parent -> childrens
    std::unordered_map<refl::type_index_t, std::vector<refl::type_index_t>> parentToChildren;
    std::vector<ParentLink>        _parentLinks;
    std::vector<RegistryListener>  _listeners;
    uint64_t                       _version             = 1;
    uint64_t                       _nextListener        = 0;
    ModuleId                       _registrationModule  = kBuiltinModule;
    ModuleId                       _nextModule          = 1;
};

// ============================================================================
// MARK: Register(Class)
// ============================================================================
template <typename T>
struct Register
{
    Class *classInfo;


    Register(const std::string &className)
    {
        // 自动注册到全局注册表
        classInfo = new Class(className);
        classInfo = ClassRegistry::instance().registerClass<T>(className, classInfo).get();
    }


    // 注册父类继承关系
    // 对于模板类作为父类，传入完整实例化类型，如 parentClass<TAssetRef<Texture>>()
    template <typename ParentType>
    constexpr Register &parentClass()
    {
        // 如果 ParentType 是 void，则跳过（用于无父类的情况）
        if constexpr (!std::is_same_v<ParentType, void>) {
            static_assert(std::is_base_of_v<ParentType, T>, "ParentType must be base of T");

            refl::type_index_t parentTypeId = refl::type_index_v<ParentType>;
            refl::type_index_t childTypeId  = refl::type_index_v<T>;

            // 注册继承关系到全局注册表
            ClassRegistry::instance().registerInheritance(childTypeId, parentTypeId);
            // 注册到 Class 信息中
            classInfo->template registerParent<T, ParentType>();
        }

        return *this;
    }

    // virtual ~Register() {}

    template <typename FuncType>
    Register &function(const std::string &name, FuncType func, Metadata meta = {})
    {
        Function &registered = classInfo->function(name, func);
        registered.metadata  = std::move(meta);
        ::detail::attachOptionalInvoker(registered, func);
        return *this;
    }

    // 注册静态函数
    template <typename Ret, typename... Args>
    Register &staticFunction(const std::string &name, Ret (*func)(Args...), Metadata meta = {})
    {
        Function &registered = classInfo->staticFunction(name, func);
        registered.metadata  = std::move(meta);
        ::detail::attachOptionalInvoker(registered, func);
        return *this;
    }

    // 统一的property函数 - 通过静态反射自动判断成员类型
    template <typename PropertyType>
    Register &property(const std::string &name, PropertyType prop, Metadata meta = {})
    {
        using DecayedType = std::decay_t<PropertyType>;
        Property *p       = nullptr;

        // 检查是否是成员指针
        if constexpr (std::is_member_object_pointer_v<DecayedType>) {
            // 提取成员指针指向的类型
            using MemberType = typename std::remove_reference_t<decltype(std::declval<T>().*prop)>;

            // 禁止引用类型的反射
            static_assert(!std::is_reference_v<MemberType>,
                          "Reference type members are not supported in reflection. "
                          "Use pointer types instead.");

            // 成员指针：可以是 T::* 或 const T::*
            p = &classInfo->property(name, prop);
        }
        // 检查是否是指针类型（静态变量）
        else if constexpr (std::is_pointer_v<DecayedType>) {
            // 提取指针指向的类型
            using PointerType = std::remove_pointer_t<DecayedType>;
            using BaseType    = std::remove_const_t<PointerType>;

            // 禁止引用类型的反射
            static_assert(!std::is_reference_v<BaseType>,
                          "Reference type static variables are not supported in reflection. "
                          "Use pointer types instead.");

            // 静态变量指针：可以是 T* 或 const T*
            p = &classInfo->staticProperty(name, prop);
        }
        else {
            static_assert(std::is_member_object_pointer_v<DecayedType> || std::is_pointer_v<DecayedType>,
                          "Property must be either a member pointer (T::*) or a static variable pointer");
        }
        p->metadata = std::move(meta);

        return *this;
    }

    // 注册构造函数（根据参数类型自动推导）
    template <typename... Args>
    Register &constructor()
    {
        classInfo->registerConstructor<T, Args...>();
        return *this;
    }

    // 声明整值拷贝语义：ReflectionCopier 遇到本类时用 C++ 拷贝赋值一步完成，
    // 不再逐字段递归。适用于自洽的值描述类型——拷贝构造所维护的状态
    // （如共享且已绑定的资产句柄）是类型契约的一部分，反射字段表达不了。
    Register &copiesAsValue()
    {
        static_assert(std::is_copy_assignable_v<T>, "copiesAsValue requires a copy-assignable type");
        classInfo->copyAssign = [](void *dst, const void *src) -> bool {
            *static_cast<T *>(dst) = *static_cast<const T *>(src);
            return true;
        };
        return *this;
    }
};


// ============================================================================
// MARK: EnumRegistry - 全局枚举注册表
// ============================================================================
struct EnumRegistry
{
    static REFLECTS_CORE_API EnumRegistry &instance();

    void registerEnum(const std::string &enumName, const Enum &enumInfo, refl::type_index_t typeIndex = 0)
    {
        enums[enumName] = enumInfo;
        if (typeIndex != 0) {
            typeIdMap[typeIndex] = &enums[enumName];
        }
    }

    Enum *getEnum(const std::string &enumName)
    {
        auto it = enums.find(enumName);
        return it != enums.end() ? &it->second : nullptr;
    }

    Enum *getEnum(refl::type_index_t typeIndex)
    {
        auto it = typeIdMap.find(typeIndex);
        return it != typeIdMap.end() ? it->second : nullptr;
    }

    bool hasEnum(const std::string &enumName) const
    {
        return enums.find(enumName) != enums.end();
    }

    bool hasEnum(refl::type_index_t typeIndex) const
    {
        return typeIdMap.find(typeIndex) != typeIdMap.end();
    }

  private:
    std::unordered_map<std::string, Enum>          enums;
    std::unordered_map<refl::type_index_t, Enum *> typeIdMap;
};

// ============================================================================
// MARK: RegisterEnum
// ============================================================================
template <typename EnumType>
struct RegisterEnum
{
    Enum     enumInfo;
    refl::type_index_t typeIndex = 0;

    RegisterEnum(const std::string &enumName, refl::type_index_t inTypeIndex = 0)
    {
        static_assert(std::is_enum_v<EnumType>, "T must be an enum type");
        enumInfo.name              = enumName;
        enumInfo.underlyingSize    = sizeof(std::underlying_type_t<EnumType>);
        enumInfo.bUnderlyingSigned = std::is_signed_v<std::underlying_type_t<EnumType>>;
        typeIndex                  = inTypeIndex;
    }

    RegisterEnum &value(const std::string &valueName, EnumType val)
    {
        enumInfo.addValue(valueName, static_cast<int64_t>(val));
        return *this;
    }

    ~RegisterEnum()
    {
        EnumRegistry::instance().registerEnum(enumInfo.name, enumInfo, typeIndex);
    }
};
