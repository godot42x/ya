#include "Core/Common/AssetId.h"

#include <gtest/gtest.h>

#include <set>
#include <string>

namespace ya
{
namespace
{

TEST(AssetIdTest, GenerateRoundTripsThroughCanonicalText)
{
    const AssetId generated = AssetId::generate();
    const std::string text  = generated.toString();
    ASSERT_EQ(text.size(), 36u);
    EXPECT_EQ(text[8], '-');
    EXPECT_EQ(text[13], '-');
    EXPECT_EQ(text[18], '-');
    EXPECT_EQ(text[23], '-');
    EXPECT_EQ(text[14], '4') << "version nibble must be 4";
    EXPECT_TRUE(text[19] == '8' || text[19] == '9' || text[19] == 'a' || text[19] == 'b')
        << "variant nibble must be 8..b";

    AssetId parsed;
    std::string error = "stale";
    ASSERT_TRUE(AssetId::parse(text, parsed, error)) << error;
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(parsed, generated);
}

TEST(AssetIdTest, GenerateIsRandom)
{
    std::set<std::string> seen;
    for (int i = 0; i < 128; ++i) seen.insert(AssetId::generate().toString());
    EXPECT_EQ(seen.size(), 128u);
}

TEST(AssetIdTest, ParseRejectsUppercaseAndMissingHyphensAndWrongLength)
{
    const std::string canonical = AssetId::generate().toString();
    std::string upper           = canonical;
    for (char& c : upper)
        if (c >= 'a' && c <= 'f') c = static_cast<char>(c - 'a' + 'A');
    std::string noHyphens;
    for (char c : canonical)
        if (c != '-') noHyphens.push_back(c);

    for (const std::string& bad : {upper, noHyphens, canonical.substr(0, 35), canonical + "0", std::string("")}) {
        AssetId out = AssetId::generate();
        const AssetId keep = out;
        std::string error;
        EXPECT_FALSE(AssetId::parse(bad, out, error)) << bad;
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(out, keep) << "failed parse must not touch the output";
    }
}

TEST(AssetIdTest, ParseRejectsNilAndWrongVersionOrVariant)
{
    std::string error;
    AssetId out;
    EXPECT_FALSE(AssetId::parse("00000000-0000-0000-0000-000000000000", out, error)) << "nil must be rejected";
    EXPECT_FALSE(AssetId::parse("6f1c0a52-3d1e-1b7a-9c2e-1f0a5b3c7d9e", out, error)) << "version 1 rejected";
    EXPECT_FALSE(AssetId::parse("6f1c0a52-3d1e-4b7a-0c2e-1f0a5b3c7d9e", out, error)) << "wrong variant rejected";
    EXPECT_FALSE(AssetId::parse("6f1c0a52-3d1e-4b7a-9c2e-1f0a5b3c7d9g", out, error)) << "non-hex rejected";
}

TEST(AssetIdTest, EqualityOrderingAndHashAreStable)
{
    AssetId a;
    AssetId b;
    std::string error;
    ASSERT_TRUE(AssetId::parse("6f1c0a52-3d1e-4b7a-9c2e-1f0a5b3c7d9e", a, error)) << error;
    ASSERT_TRUE(AssetId::parse("6f1c0a52-3d1e-4b7a-9c2e-1f0a5b3c7d9e", b, error)) << error;
    EXPECT_EQ(a, b);
    EXPECT_EQ(std::hash<AssetId>{}(a), std::hash<AssetId>{}(b));

    AssetId other = AssetId::generate();
    EXPECT_NE(a, other);
    // Ordering is a strict weak ordering: exactly one of a<other or other<a.
    EXPECT_NE(a < other, other < a);
}

} // namespace
} // namespace ya
