// A declared module is a type's own reflection block plus one declaration line: every reflected
// member function of the singleton becomes module.fn on the provided instance. These cases pin the
// projection, the signature preconditions, and the documentation carried by the registration.
// (Static-library modules wait for the reflection collector to publish plain function pointers.)

#include "Core/Reflection/Reflection.h"
#include "Core/Scripting/ScriptBindings.h"
#include "Core/Scripting/ScriptBindingsDetail.h"

#include <gtest/gtest.h>

#include <array>
#include <string>

namespace ya::script_module_test
{

struct FScriptModuleProbe
{
    YA_REFLECT_BEGIN(FScriptModuleProbe)
    YA_REFLECT_METHOD(twice, .tooltip("Doubles a number.").params({"value"}))
    YA_REFLECT_METHOD(greet, .tooltip("Greets a name.").params({"name"}))
    YA_REFLECT_METHOD(add, .tooltip("Adds to the instance base.").params({"value"}))
    YA_REFLECT_END()

    int32_t twice(int32_t value) const { return value * 2; }
    std::string greet(const std::string& name) const { return "hello " + name; }
    int32_t add(int32_t value) const { return _base + value; }

    int32_t _base = 10;
};

} // namespace ya::script_module_test

YA_SCRIPT_MODULE_INSTANCE(ya::script_module_test::FScriptModuleProbe, "probe", [] {
    static ya::script_module_test::FScriptModuleProbe probe;
    return &probe;
});

namespace ya
{
namespace
{

using script_module_test::FScriptModuleProbe;

const script::ScriptModuleFunction* findFunction(std::string_view name)
{
    const script::ScriptModuleFunction* found = nullptr;
    script::forEachModuleFunction([&](const script::ScriptModuleFunction& entry) {
        if (entry.module == "probe" && entry.name == name) {
            found = &entry;
        }
    });
    return found;
}

void ensureModule()
{
    FScriptModuleProbe::__ensure_reflection_registered();
    script::registerDeclaredScriptModules();
}

} // namespace

TEST(ScriptModuleTableTest, TheReflectedMembersBecomeModuleFunctionsOnTheInstance)
{
    ensureModule();

    const script::ScriptModuleFunction* twice = findFunction("twice");
    ASSERT_NE(twice, nullptr);
    const script::ScriptModuleFunction* add = findFunction("add");
    ASSERT_NE(add, nullptr);

    const std::array<script::ScriptValue, 1> args{script::scriptMake(int64_t{21})};
    EXPECT_EQ(script::scriptToNumber(twice->fn(args)), 42);

    const std::array<script::ScriptValue, 1> value{script::scriptMake(int64_t{5})};
    EXPECT_EQ(script::scriptToNumber(add->fn(value)), 15) << "the provider's instance is the receiver";

    const std::array<script::ScriptValue, 1> name{script::scriptMake(std::string{"bob"})};
    EXPECT_EQ(script::scriptToString(findFunction("greet")->fn(name)), "hello bob");
}

TEST(ScriptModuleTableTest, TheReflectedMetadataBecomesTheModuleDocumentation)
{
    ensureModule();

    const script::ScriptModuleFunction* twice = findFunction("twice");
    ASSERT_NE(twice, nullptr);
    EXPECT_EQ(twice->doc.summary, "Doubles a number.");
    ASSERT_EQ(twice->doc.params.size(), 1u);
    EXPECT_EQ(twice->doc.params[0], "value");
    ASSERT_EQ(twice->argumentTypes.size(), 1u);
    EXPECT_EQ(script::typeLabel(twice->argumentTypes[0]), "integer");
}

TEST(ScriptModuleTableTest, TheWrongArityIsRefusedByName)
{
    ensureModule();
    const script::ScriptModuleFunction* twice = findFunction("twice");
    ASSERT_NE(twice, nullptr);
    EXPECT_THROW(twice->fn({}), script::ScriptError);
}

} // namespace ya
