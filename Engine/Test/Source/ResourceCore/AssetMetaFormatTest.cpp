#include "Resource/Core/Meta/AssetMeta.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace ya
{
namespace
{

AssetId fixedId()
{
    AssetId     id;
    std::string error;
    EXPECT_TRUE(AssetId::parse("6f1c0a52-3d1e-4b7a-9c2e-1f0a5b3c7d9e", id, error)) << error;
    return id;
}

std::filesystem::path tempMetaPath()
{
    return std::filesystem::temp_directory_path() /
           ("ya-asset-meta-format-test-" + AssetId::generate().toString() + ".ya-meta.json");
}

TEST(AssetMetaFormatTest, RoundTripsOwnerSchema)
{
    AssetMeta meta;
    meta.type                     = "texture";
    meta.uuid                     = fixedId();
    meta.settings["colorSpace"]   = "srgb";
    meta.settings["lods"]         = nlohmann::json::array({0, 1, 2, 3});
    meta.subassets["Texture/Base"] = fixedId();
    meta.retired["Mesh/OldSword"] = AssetId::generate();
    meta.remap["Material/Skin"] = {AssetId::generate(), "Content/Materials/Hero.ya.material.json"};

    const std::filesystem::path path = tempMetaPath();
    meta.saveToFile(path.string());

    std::ifstream     input(path);
    std::stringstream buffer;
    buffer << input.rdbuf();
    const std::string text = buffer.str();
    input.close();
    EXPECT_NE(text.find("\"uuid\""), std::string::npos);
    EXPECT_NE(text.find("\"version\""), std::string::npos);
    EXPECT_NE(text.find("\"settings\""), std::string::npos);
    EXPECT_EQ(text.find("\"properties\""), std::string::npos) << "legacy properties must not be written";

    const AssetMeta loaded = AssetMeta::loadFromFile(path.string());
    EXPECT_EQ(loaded, meta);
    EXPECT_EQ(loaded.uuid, meta.uuid);
    EXPECT_FALSE(loaded.uuid.isNil());
    ASSERT_EQ(loaded.subassets.size(), 1u);
    EXPECT_EQ(loaded.subassets.at("Texture/Base"), fixedId());
    ASSERT_EQ(loaded.remap.size(), 1u);
    EXPECT_EQ(loaded.remap.at("Material/Skin").hint, "Content/Materials/Hero.ya.material.json");

    std::filesystem::remove(path);
}

TEST(AssetMetaFormatTest, RejectsDuplicateUnknownMissingAndWrongVersion)
{
    std::string error;
    AssetMeta   out;

    EXPECT_FALSE(AssetMeta::parse(R"({"type":"texture","type":"model"})", out, error));
    EXPECT_NE(error.find("duplicate"), std::string::npos) << error;

    EXPECT_FALSE(AssetMeta::parse(
        R"({"type":"texture","version":1,"uuid":"6f1c0a52-3d1e-4b7a-9c2e-1f0a5b3c7d9e","settings":{},"bogus":1})",
        out, error));
    EXPECT_NE(error.find("unknown field"), std::string::npos) << error;

    EXPECT_FALSE(AssetMeta::parse(R"({"type":"texture","version":1,"settings":{}})", out, error));
    EXPECT_NE(error.find("uuid"), std::string::npos) << error;

    EXPECT_FALSE(AssetMeta::parse(
        R"({"type":"texture","version":2,"uuid":"6f1c0a52-3d1e-4b7a-9c2e-1f0a5b3c7d9e","settings":{}})", out, error));
    EXPECT_NE(error.find("version"), std::string::npos) << error;
}

TEST(AssetMetaFormatTest, RejectsBadUuid)
{
    std::string error;
    AssetMeta   out;
    EXPECT_FALSE(AssetMeta::parse(R"({"type":"texture","version":1,"uuid":"NOT-A-UUID","settings":{}})", out, error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(AssetMeta::parse(
        R"({"type":"texture","version":1,"uuid":"00000000-0000-0000-0000-000000000000","settings":{}})", out, error));
}

TEST(AssetMetaFormatTest, SettingsAreOpaqueJsonAndHashed)
{
    AssetMeta meta;
    meta.type                     = "texture";
    meta.uuid                     = fixedId();
    meta.settings["generateMips"] = true;
    meta.settings["filter"]       = "linear";
    EXPECT_TRUE(meta.settings.value("generateMips", false));
    EXPECT_EQ(meta.settings.value("filter", std::string{}), "linear");
    EXPECT_EQ(meta.settings.value("missing", 7), 7);

    AssetMeta same = meta;
    EXPECT_EQ(meta.settingsHash(), same.settingsHash());
    same.settings["filter"] = "nearest";
    EXPECT_NE(meta.settingsHash(), same.settingsHash());
}

} // namespace
} // namespace ya

namespace ya
{
namespace
{

TEST(AssetMetaFormatTest, OverrideSidecarKeepsSparseFormAndStableHash)
{
    AssetMeta upstream;
    upstream.type = "texture";
    upstream.uuid = fixedId();
    upstream.settings["srgb"] = true;
    upstream.settings["mipmaps"] = true;

    AssetMeta overrideMeta;
    overrideMeta.type = "texture";
    overrideMeta.uuid = fixedId();
    overrideMeta.bOverride = true;
    overrideMeta.basedOn = AssetMeta::stableHash(upstream);
    overrideMeta.overrides["mipmaps"] = false;
    overrideMeta.remap["Material/Skin"] = {AssetId::generate(), "Content/Materials/Hero.ya.material.json"};

    const std::filesystem::path path = tempMetaPath();
    overrideMeta.saveToFile(path.string());

    std::ifstream input(path);
    std::stringstream buffer;
    buffer << input.rdbuf();
    const std::string text = buffer.str();
    input.close();
    EXPECT_NE(text.find("\"basedOn\""), std::string::npos);
    EXPECT_NE(text.find("\"overrides\""), std::string::npos);
    EXPECT_EQ(text.find("\"settings\""), std::string::npos);

    const AssetMeta loaded = AssetMeta::loadFromFile(path.string());
    EXPECT_EQ(loaded, overrideMeta);
    EXPECT_TRUE(loaded.bOverride);
    EXPECT_EQ(loaded.basedOn, overrideMeta.basedOn);
    EXPECT_EQ(loaded.overrides["mipmaps"], false);

    AssetMeta same = overrideMeta;
    same.settings["different"] = true;
    EXPECT_EQ(AssetMeta::stableHash(overrideMeta), AssetMeta::stableHash(same));
    same.overrides["mipmaps"] = true;
    EXPECT_NE(AssetMeta::stableHash(overrideMeta), AssetMeta::stableHash(same));

    std::filesystem::remove(path);
}

TEST(AssetMetaFormatTest, OverrideSidecarRequiresBasedOnAndOverrides)
{
    std::string error;
    AssetMeta out;
    EXPECT_FALSE(AssetMeta::parse(
        R"({"type":"texture","version":1,"uuid":"6f1c0a52-3d1e-4b7a-9c2e-1f0a5b3c7d9e","overrides":{}})", out, error));
    EXPECT_FALSE(error.empty());

    EXPECT_FALSE(AssetMeta::parse(
        R"({"type":"texture","version":1,"uuid":"6f1c0a52-3d1e-4b7a-9c2e-1f0a5b3c7d9e","basedOn":"abc"})", out, error));
    EXPECT_FALSE(error.empty());
}

} // namespace
} // namespace ya
