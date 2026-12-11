// A declared module is a type's own reflection block plus one declaration line. An instance module
// projects the reflected member functions of the object its provider returns; a provider-less module
// projects the type's static functions with no receiver. These cases pin both projections, the
// signature preconditions, and the documentation carried by the registration.

#include "Core/Reflection/Reflection.h"
#include "Core/Scripting/ScriptBindings.h"
#include "Core/Scripting/ScriptBindingsDetail.h"

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <type_traits>
#include <vector>

namespace ya::script_module_test
{

struct FScriptModuleProbe
{
    YA_REFLECT_BEGIN(FScriptModuleProbe)
    YA_REFLECT_METHOD(twice, .tooltip("Doubles a number."))
    YA_REFLECT_METHOD(greet, .tooltip("Greets a name."))
    YA_REFLECT_METHOD(add, .tooltip("Adds to the instance base."))
    YA_REFLECT_METHOD(sum, .tooltip("Adds up to three values.").optional(2))
    YA_REFLECT_END()

    int32_t     twice(int32_t value) const { return value * 2; }
    std::string greet(const std::string& name) const { return "hello " + name; }
    int32_t     add(int32_t value) const { return _base + value; }
    int32_t     sum(int32_t first, int32_t second, int32_t third) const
    {
        return _base + first + second + third;
    }

    int32_t _base = 10;
};

// A static member function is a plain function pointer, not a member function pointer, so the
// reflection collector used to send it down the field path. The same block carries one static and
// one instance data member: the dispatch must tell all three member kinds apart.
struct FStaticScriptModuleProbe
{
    YA_REFLECT_BEGIN(FStaticScriptModuleProbe)
    YA_REFLECT_METHOD(twice, .tooltip("Doubles a number."))
    YA_REFLECT_METHOD(offset, .tooltip("Adds an optional extra.").optional(1))
    YA_REFLECT_METHOD(decorate, .tooltip("Appends an optional suffix.").optional(1))
    YA_REFLECT_METHOD(add, .tooltip("Adds to the instance value."))
    YA_REFLECT_FIELD(counter, .tooltip("Calls seen."))
    YA_REFLECT_FIELD(value, .tooltip("Instance value."))
    YA_REFLECT_END()

    static int32_t     twice(int32_t amount) { return amount * 2; }
    static int32_t     offset(int32_t amount, int32_t extra) { return amount + extra; }
    static std::string decorate(std::string text, const std::string& suffix) { return text + suffix; }
    int32_t            add(int32_t amount) const { return value + amount; }

    inline static int32_t counter = 0;
    int32_t               value   = 7;
};

} // namespace ya::script_module_test

YA_SCRIPT_MODULE_INSTANCE(ya::script_module_test::FScriptModuleProbe, "probe", [] {
    static ya::script_module_test::FScriptModuleProbe probe;
    return &probe;
});

namespace
{

// No macro yet: a static-library module is exactly the provider-less declaration the instance
// macro already spells out.
[[maybe_unused]] const bool declaredStaticProbe = (::ya::script::declareScriptModule(
    ::ya::type_index_v<ya::script_module_test::FStaticScriptModuleProbe>, "probe_static", nullptr), true);

} // namespace

namespace ya
{
namespace
{

using script_module_test::FScriptModuleProbe;
using script_module_test::FStaticScriptModuleProbe;

const script::ScriptModuleFunction* findFunction(std::string_view module, std::string_view name)
{
    const script::ScriptModuleFunction* found = nullptr;
    script::forEachModuleFunction([&](const script::ScriptModuleFunction& entry) {
        if (entry.module == module && entry.name == name) {
            found = &entry;
        }
    });
    return found;
}

void ensureModule()
{
    FScriptModuleProbe::__ensure_reflection_registered();
    FStaticScriptModuleProbe::__ensure_reflection_registered();
    reflection::DeferredInitializerQueue::instance().executeAll();
    script::registerDeclaredScriptModules();
}

} // namespace

TEST(ScriptModuleTableTest, TheReflectedMembersBecomeModuleFunctionsOnTheInstance)
{
    ensureModule();

    const script::ScriptModuleFunction* twice = findFunction("probe", "twice");
    ASSERT_NE(twice, nullptr);
    const script::ScriptModuleFunction* add = findFunction("probe", "add");
    ASSERT_NE(add, nullptr);

    const std::array<script::ScriptValue, 1> args{script::scriptMake(int64_t{21})};
    EXPECT_EQ(script::scriptToNumber(twice->fn(args)), 42);

    const std::array<script::ScriptValue, 1> value{script::scriptMake(int64_t{5})};
    EXPECT_EQ(script::scriptToNumber(add->fn(value)), 15) << "the provider's instance is the receiver";

    const std::array<script::ScriptValue, 1> name{script::scriptMake(std::string{"bob"})};
    EXPECT_EQ(script::scriptToString(findFunction("probe", "greet")->fn(name)), "hello bob");
}

TEST(ScriptModuleTableTest, TheReflectedMetadataBecomesTheModuleDocumentation)
{
    ensureModule();

    const script::ScriptModuleFunction* twice = findFunction("probe", "twice");
    ASSERT_NE(twice, nullptr);
    EXPECT_EQ(twice->doc.summary, "Doubles a number.");
    EXPECT_TRUE(twice->doc.params.empty()) << "reflected methods declare no names";
    ASSERT_EQ(twice->argumentTypes.size(), 1u);
    EXPECT_EQ(script::typeLabel(twice->argumentTypes[0]), "integer");
}

TEST(ScriptModuleTableTest, TheWrongArityIsRefusedByName)
{
    ensureModule();
    const script::ScriptModuleFunction* twice = findFunction("probe", "twice");
    ASSERT_NE(twice, nullptr);
    EXPECT_THROW(twice->fn({}), script::ScriptError);
}

TEST(ScriptModuleTableTest, AProviderlessModuleProjectsOnlyStaticFunctions)
{
    ensureModule();

    const script::ScriptModuleFunction* twice = findFunction("probe_static", "twice");
    ASSERT_NE(twice, nullptr);
    const std::array<script::ScriptValue, 1> args{script::scriptMake(int64_t{21})};
    EXPECT_EQ(script::scriptToNumber(twice->fn(args)), 42);

    EXPECT_EQ(findFunction("probe_static", "add"), nullptr)
        << "an instance method cannot run without a receiver";
}

TEST(ScriptModuleTableTest, StaticFunctionMetadataBecomesTheModuleDocumentation)
{
    ensureModule();

    const script::ScriptModuleFunction* twice = findFunction("probe_static", "twice");
    ASSERT_NE(twice, nullptr);
    EXPECT_EQ(twice->doc.summary, "Doubles a number.");
    EXPECT_TRUE(twice->doc.params.empty()) << "reflected methods declare no names";
    ASSERT_EQ(twice->argumentTypes.size(), 1u);
    EXPECT_EQ(script::typeLabel(twice->argumentTypes[0]), "integer");
}

TEST(ScriptModuleTableTest, DataMembersCarryTheCorrectStaticFlag)
{
    ensureModule();

    Class* cls = ClassRegistry::instance().getClass(ya::type_index_v<FStaticScriptModuleProbe>);
    ASSERT_NE(cls, nullptr);

    Property* counter = cls->getProperty("counter");
    ASSERT_NE(counter, nullptr);
    EXPECT_TRUE(counter->bStatic);
    counter->setValue<int32_t>(nullptr, 5);
    EXPECT_EQ(FStaticScriptModuleProbe::counter, 5);

    Property* value = cls->getProperty("value");
    ASSERT_NE(value, nullptr);
    EXPECT_FALSE(value->bStatic);
    FStaticScriptModuleProbe probe;
    probe.value = 3;
    EXPECT_EQ(value->getValue<int32_t>(&probe), 3);
}

TEST(ScriptModuleTableTest, TheFieldVisitorSkipsFunctionsAndStaticMembers)
{
    ensureModule();

    FStaticScriptModuleProbe probe;
    probe.value = 11;

    std::vector<std::string> visited;
    probe.__visit_properties([&](const char* name, auto& field) {
        visited.emplace_back(name);
        using Field = std::decay_t<decltype(field)>;
        if constexpr (std::is_same_v<Field, int32_t>) {
            EXPECT_EQ(field, 11);
        }
    });

    ASSERT_EQ(visited.size(), 1u);
    EXPECT_EQ(visited[0], "value");
}

TEST(ScriptModuleTableTest, StaticFunctionReflectionKeepsTheInvokerAndMetadata)
{
    ensureModule();

    Class* cls = ClassRegistry::instance().getClass(ya::type_index_v<FStaticScriptModuleProbe>);
    ASSERT_NE(cls, nullptr);

    const auto twiceIt = cls->functions().find("twice");
    ASSERT_NE(twiceIt, cls->functions().end());
    const Function& twice = twiceIt->second;
    EXPECT_TRUE(twice.isStatic());
    EXPECT_EQ(twice.type, FunctionType::StaticMemberFunction);
    EXPECT_EQ(twice.metadata.get<std::string>("tooltip"), "Doubles a number.");
    ASSERT_EQ(twice.args.size(), 1u);

    ASSERT_NE(twice.invoker, nullptr);
    std::array<refl::MetaValue, 1> args{refl::MetaValue::make(int32_t{21})};
    const refl::MetaValue result =
        twice.invoker(nullptr, std::span<refl::MetaValue>(args.data(), args.size()));
    const int32_t* value = result.tryGet<int32_t>();
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, 42);

    const auto addIt = cls->functions().find("add");
    ASSERT_NE(addIt, cls->functions().end());
    EXPECT_TRUE(addIt->second.isConst());
    EXPECT_FALSE(addIt->second.isStatic());
}

TEST(ScriptModuleTableTest, AStaticFunctionFillsMissingTrailingArguments)
{
    ensureModule();

    const script::ScriptModuleFunction* offset = findFunction("probe_static", "offset");
    ASSERT_NE(offset, nullptr);
    ASSERT_EQ(offset->argumentTypes.size(), 2u);
    EXPECT_EQ(offset->optionalTail, 1u);

    const std::array<script::ScriptValue, 1> one{script::scriptMake(int64_t{5})};
    EXPECT_EQ(script::scriptToNumber(offset->fn(one)), 5) << "the missing int tail defaults to 0";

    const std::array<script::ScriptValue, 2> two{script::scriptMake(int64_t{5}),
                                                 script::scriptMake(int64_t{3})};
    EXPECT_EQ(script::scriptToNumber(offset->fn(two)), 8);
}

TEST(ScriptModuleTableTest, AnOptionalConstReferenceTailDefaultsToAnEmptyString)
{
    ensureModule();

    const script::ScriptModuleFunction* decorate = findFunction("probe_static", "decorate");
    ASSERT_NE(decorate, nullptr);
    EXPECT_EQ(decorate->optionalTail, 1u);

    const std::array<script::ScriptValue, 1> one{script::scriptMake(std::string{"a"})};
    EXPECT_EQ(script::scriptToString(decorate->fn(one)), "a");

    const std::array<script::ScriptValue, 2> two{script::scriptMake(std::string{"a"}),
                                                 script::scriptMake(std::string{"!"})};
    EXPECT_EQ(script::scriptToString(decorate->fn(two)), "a!");
}

TEST(ScriptModuleTableTest, AnInstanceFunctionFillsMissingTrailingArguments)
{
    ensureModule();

    const script::ScriptModuleFunction* sum = findFunction("probe", "sum");
    ASSERT_NE(sum, nullptr);
    ASSERT_EQ(sum->argumentTypes.size(), 3u);
    EXPECT_EQ(sum->optionalTail, 2u);

    const std::array<script::ScriptValue, 1> one{script::scriptMake(int64_t{1})};
    EXPECT_EQ(script::scriptToNumber(sum->fn(one)), 11);

    const std::array<script::ScriptValue, 2> two{script::scriptMake(int64_t{1}), script::scriptMake(int64_t{2})};
    EXPECT_EQ(script::scriptToNumber(sum->fn(two)), 13);

    const std::array<script::ScriptValue, 3> three{script::scriptMake(int64_t{1}),
                                                   script::scriptMake(int64_t{2}),
                                                   script::scriptMake(int64_t{3})};
    EXPECT_EQ(script::scriptToNumber(sum->fn(three)), 16);

    EXPECT_THROW(sum->fn({}), script::ScriptError) << "the first parameter is still required";
}

} // namespace ya
