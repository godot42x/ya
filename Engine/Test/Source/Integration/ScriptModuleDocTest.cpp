// A module function's documentation lives at its registration site, so the stub generator reads the
// same table the backend projects. These cases pin the metadata and the readable type labels; the
// compile-out path (YA_SCRIPT_DOC_ENABLED=0) is an object-file property, checked by the build, not
// by this binary.

#include "Core/Scripting/ScriptBindings.h"

#include <gtest/gtest.h>

namespace ya
{
namespace
{

struct FTypeLabelProbe
{
};

} // namespace

TEST(ScriptModuleDocTest, ARegistrationKeepsTheDocumentationBesideIt)
{
    script::registerModuleFunction(
        "docprobe", "emit", [](script::ScriptArgs) { return script::ScriptValue{}; },
        {0, type_index_v<std::string>}, YA_SCRIPT_DOC("Emits a probe.", "count", "label"));

    bool found = false;
    script::forEachModuleFunction([&found](const script::ScriptModuleFunction& entry) {
        if (entry.module != "docprobe" || entry.name != "emit") {
            return;
        }
        found = true;
        EXPECT_EQ(entry.doc.summary, "Emits a probe.");
        ASSERT_EQ(entry.doc.params.size(), 2u);
        EXPECT_EQ(entry.doc.params[0], "count");
        EXPECT_EQ(entry.doc.params[1], "label");
        ASSERT_EQ(entry.argumentTypes.size(), 2u);
        EXPECT_EQ(script::typeLabel(entry.argumentTypes[1]), "string");
    });
    EXPECT_TRUE(found) << "the registration must be visible through forEachModuleFunction";
}

TEST(ScriptModuleDocTest, TypeLabelsNameThePrimitiveOrTheScriptClass)
{
    EXPECT_EQ(script::typeLabel(0), "any");
    EXPECT_EQ(script::typeLabel(type_index_v<bool>), "boolean");
    EXPECT_EQ(script::typeLabel(type_index_v<int64_t>), "integer");
    EXPECT_EQ(script::typeLabel(type_index_v<double>), "number");
    EXPECT_EQ(script::typeLabel(type_index_v<float>), "number");
    EXPECT_EQ(script::typeLabel(type_index_v<std::string>), "string");

    // A reflected class name comes from the registry, so the label is the name a script author sees.
    script::setScriptTypeName(type_index_v<FTypeLabelProbe>, "FTypeLabelProbe");
    EXPECT_EQ(script::typeLabel(type_index_v<FTypeLabelProbe>), "FTypeLabelProbe");
}

} // namespace ya
