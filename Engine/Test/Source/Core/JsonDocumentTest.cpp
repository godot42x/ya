#include "Core/Common/JsonDocument.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <string>

namespace ya
{
namespace
{
using Json = nlohmann::json;

TEST(JsonDocumentTest, AcceptsGeneralJsonIncludingEmptyKeysAndSiblingObjectKeys)
{
    Json value;
    std::string error;
    ASSERT_TRUE(parseJsonDocument(R"({"":null,"items":[{"key":1},{"key":2}],"empty":{}})", value, error)) << error;
    EXPECT_TRUE(value.at("").is_null());
    EXPECT_EQ(value.at("items").at(1).at("key"), 2);
    ASSERT_TRUE(parseJsonDocument("42", value, error)) << error;
    EXPECT_EQ(value, 42);
    ASSERT_TRUE(parseJsonDocument("[true, null]", value, error)) << error;
    EXPECT_EQ(value, Json::array({true, nullptr}));
}

TEST(JsonDocumentTest, RejectsDuplicatesAtEveryDepthAndPreservesOutput)
{
    for (const char* text : {R"({"a":1,"a":2})", R"({"nested":{"x":1,"x":2}})",
                             R"({"array":[{"x":1,"x":2}]})", R"({"":1,"":2})",
                             R"({"outer":{"inner":{"a":1,"a":2}}})"}) {
        Json out = {{"keep", 7}};
        std::string error;
        EXPECT_FALSE(parseJsonDocument(text, out, error)) << text;
        EXPECT_NE(error.find("duplicate field"), std::string::npos) << error;
        EXPECT_EQ(out, (Json{{"keep", 7}}));
    }
}

TEST(JsonDocumentTest, RejectsMalformedTextWithoutPublishingPartialValues)
{
    for (const char* text : {"", "{", "[] true", "[1,]", "1e400"}) {
        Json out = {{"keep", 7}};
        std::string error;
        EXPECT_FALSE(parseJsonDocument(text, out, error)) << text;
        EXPECT_NE(error.find("JSON parse error"), std::string::npos) << error;
        EXPECT_EQ(out, (Json{{"keep", 7}}));
    }

    Json value = {{"keep", 7}};
    std::string error;
    EXPECT_FALSE(parseJsonDocument("{", value, error));
    EXPECT_FALSE(error.empty());
    ASSERT_TRUE(parseJsonDocument(R"({"ok":true})", value, error)) << error;
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(value, (Json{{"ok", true}}));
}

TEST(JsonDocumentTest, EnvelopeRequiresIdentityVersionAndSettingsWithoutNarrowing)
{
    const Json valid = makeJsonEnvelope("sample", 1, {{"amount", 0.5}});
    Json settings;
    std::string error;
    ASSERT_TRUE(readJsonEnvelope(valid, "sample", 1, settings, error)) << error;
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(settings, (Json{{"amount", 0.5}}));

    for (const Json& invalid : {Json::object(), Json::array(), Json{{"type", "sample"}},
                                Json{{"type", "sample"}, {"version", 1}},
                                Json{{"type", "other"}, {"version", 1}, {"settings", Json::object()}},
                                Json{{"type", "sample"}, {"version", 1.0}, {"settings", Json::object()}},
                                Json{{"type", "sample"}, {"version", uint64_t{4294967297}}, {"settings", Json::object()}},
                                Json{{"type", "sample"}, {"version", std::numeric_limits<uint64_t>::max()}, {"settings", Json::object()}},
                                Json{{"type", "sample"}, {"version", -1}, {"settings", Json::object()}},
                                Json{{"type", "sample"}, {"version", 1}, {"settings", Json::array()}},
                                Json{{"type", "sample"}, {"version", 1}, {"settings", Json::object()}, {"extra", 1}}}) {
        settings = {{"keep", 7}};
        EXPECT_FALSE(readJsonEnvelope(invalid, "sample", 1, settings, error)) << invalid;
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(settings, (Json{{"keep", 7}}));
    }

    settings = {{"keep", 7}};
    error = "stale";
    ASSERT_TRUE(readJsonEnvelope(valid, "sample", 1, settings, error)) << error;
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(settings, (Json{{"amount", 0.5}}));
}

TEST(JsonDocumentTest, WriterRoundTripsAppendsOneNewlineAndPreservesOutputOnFailure)
{
    const Json document{{"numbers", Json::array({1, 2, 3})}, {"child", {{"name", "hello"}}}};
    std::string text;
    std::string error;
    ASSERT_TRUE(writeJsonDocument(document, text, error)) << error;
    Json read;
    ASSERT_TRUE(parseJsonDocument(text, read, error)) << error;
    EXPECT_EQ(read, document);
    EXPECT_EQ(text.back(), '\n');
    EXPECT_EQ(text.find("\n\n"), std::string::npos);
    ASSERT_GT(text.size(), 1u);
    EXPECT_NE(text[text.size() - 2], '\n');

    const std::string preserved = text;
    const Json invalid{{"name", std::string(1, static_cast<char>(0xff))}};
    EXPECT_FALSE(writeJsonDocument(invalid, text, error));
    EXPECT_NE(error.find("serialization failed"), std::string::npos) << error;
    EXPECT_EQ(text, preserved);

    ASSERT_TRUE(writeJsonDocument(document, text, error)) << error;
    EXPECT_TRUE(error.empty());
    ASSERT_TRUE(parseJsonDocument(text, read, error)) << error;
    EXPECT_EQ(read, document);
}

} // namespace
} // namespace ya
