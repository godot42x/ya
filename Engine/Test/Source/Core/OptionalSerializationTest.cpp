// Optional fields carry presence: an absent override must not overwrite, an
// explicit null must disengage, and the inner value keeps its own serialization
// (scalar, enum name or integer, nested object, container).

#include "Core/Reflection/DeferredInitializer.h"
#include "Core/Reflection/Reflection.h"
#include "Core/Reflection/ReflectionSerializer.h"

#include <gtest/gtest.h>
#include <array>
#include <optional>
#include <string>
#include <vector>

using namespace ya;
using namespace ya::reflection;

enum class EOptionalProbeMode : uint32_t
{
    Off  = 0,
    Low  = 1,
    High = 2,
};

struct FOptionalProbeInner
{
    YA_REFLECT_BEGIN(FOptionalProbeInner)
    YA_REFLECT_FIELD(id)
    YA_REFLECT_FIELD(label)
    YA_REFLECT_END()

    int         id = 0;
    std::string label;
};

struct FOptionalProbe
{
    YA_REFLECT_BEGIN(FOptionalProbe)
    YA_REFLECT_FIELD(count)
    YA_REFLECT_FIELD(name)
    YA_REFLECT_FIELD(flag)
    YA_REFLECT_FIELD(mode)
    YA_REFLECT_FIELD(inner)
    YA_REFLECT_FIELD(numbers)
    YA_REFLECT_FIELD(splitRatios)
    YA_REFLECT_END()

    std::optional<int>                  count;
    std::optional<std::string>          name;
    std::optional<bool>                  flag;
    std::optional<EOptionalProbeMode>    mode;
    std::optional<FOptionalProbeInner>   inner;
    std::optional<std::vector<int>>      numbers;
    std::optional<std::array<float, 3>>  splitRatios;
};

YA_REFLECT_ENUM_BEGIN(EOptionalProbeMode)
YA_REFLECT_ENUM_VALUE(Off)
YA_REFLECT_ENUM_VALUE(Low)
YA_REFLECT_ENUM_VALUE(High)
YA_REFLECT_ENUM_END()

class OptionalSerializationTest : public ::testing::Test
{
  protected:
    static void SetUpTestSuite() { DeferredInitializerQueue::instance().executeAll(); }
};

TEST_F(OptionalSerializationTest, DisengagedFieldsSerializeAsNull)
{
    const FOptionalProbe probe;
    const nlohmann::json json = ReflectionSerializer::serializeByRuntimeReflection(probe);

    EXPECT_TRUE(json.at("count").is_null());
    EXPECT_TRUE(json.at("name").is_null());
    EXPECT_TRUE(json.at("mode").is_null());
    EXPECT_TRUE(json.at("inner").is_null());
    EXPECT_TRUE(json.at("numbers").is_null());
    EXPECT_TRUE(json.at("splitRatios").is_null());
}

TEST_F(OptionalSerializationTest, EngagedValuesRoundTrip)
{
    FOptionalProbe probe;
    probe.count       = 7;
    probe.name        = "capture";
    probe.flag        = true;
    probe.mode        = EOptionalProbeMode::High;
    probe.inner       = FOptionalProbeInner{};
    probe.inner->id    = 11;
    probe.inner->label = "nested";
    probe.numbers     = std::vector<int>{3, 1, 2};
    probe.splitRatios = std::array<float, 3>{0.25f, 0.5f, 0.75f};

    const nlohmann::json json = ReflectionSerializer::serializeByRuntimeReflection(probe);
    EXPECT_EQ(json.at("count"), 7);
    EXPECT_EQ(json.at("name"), "capture");
    EXPECT_EQ(json.at("flag"), true);
    EXPECT_EQ(json.at("mode"), "High");
    EXPECT_EQ(json.at("inner").at("id"), 11);
    EXPECT_EQ(json.at("inner").at("label"), "nested");
    EXPECT_EQ(json.at("numbers"), nlohmann::json::array({3, 1, 2}));
    EXPECT_FLOAT_EQ(json.at("splitRatios")[1].get<float>(), 0.5f);

    FOptionalProbe restored;
    ReflectionSerializer::deserializeByRuntimeReflection(restored, json, "");

    ASSERT_TRUE(restored.count.has_value());
    EXPECT_EQ(*restored.count, 7);
    ASSERT_TRUE(restored.mode.has_value());
    EXPECT_EQ(*restored.mode, EOptionalProbeMode::High);
    ASSERT_TRUE(restored.inner.has_value());
    EXPECT_EQ(restored.inner->label, "nested");
    ASSERT_TRUE(restored.numbers.has_value());
    EXPECT_EQ(restored.numbers->size(), 3u);
    ASSERT_TRUE(restored.splitRatios.has_value());
    EXPECT_FLOAT_EQ((*restored.splitRatios)[2], 0.75f);
}

TEST_F(OptionalSerializationTest, ExplicitNullDisengages)
{
    FOptionalProbe probe;
    probe.count = 5;
    probe.name  = "kept";

    const nlohmann::json json = {{"count", nullptr}};
    ReflectionSerializer::deserializeByRuntimeReflection(probe, json, "");

    EXPECT_FALSE(probe.count.has_value());
    EXPECT_TRUE(probe.name.has_value());
}

TEST_F(OptionalSerializationTest, MissingKeyLeavesFieldAlone)
{
    FOptionalProbe probe;
    probe.count = 5;
    probe.name  = "kept";

    const nlohmann::json json = {{"flag", false}};
    ReflectionSerializer::deserializeByRuntimeReflection(probe, json, "");

    ASSERT_TRUE(probe.count.has_value());
    EXPECT_EQ(*probe.count, 5);
    ASSERT_TRUE(probe.name.has_value());
    ASSERT_TRUE(probe.flag.has_value());
    EXPECT_FALSE(*probe.flag);
}

TEST_F(OptionalSerializationTest, EnumAcceptsNameOrInteger)
{
    FOptionalProbe byName;
    ReflectionSerializer::deserializeByRuntimeReflection(byName, nlohmann::json{{"mode", "Low"}}, "");
    ASSERT_TRUE(byName.mode.has_value());
    EXPECT_EQ(*byName.mode, EOptionalProbeMode::Low);

    FOptionalProbe byNumber;
    ReflectionSerializer::deserializeByRuntimeReflection(byNumber, nlohmann::json{{"mode", 2}}, "");
    ASSERT_TRUE(byNumber.mode.has_value());
    EXPECT_EQ(*byNumber.mode, EOptionalProbeMode::High);
}

TEST_F(OptionalSerializationTest, UnknownEnumNameIsNotApplied)
{
    FOptionalProbe probe;
    ReflectionSerializer::deserializeByRuntimeReflection(probe, nlohmann::json{{"mode", "Bogus"}}, "");
    EXPECT_FALSE(probe.mode.has_value());
}
