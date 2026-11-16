#include "Resource/Core/Meta/AssetDecoder.h"

#include "Core/Common/AssetId.h"
#include "Resource/Core/Meta/AssetImporter.h"

#include <gtest/gtest.h>

#include <string>

namespace
{

struct GateImporter final : ya::IAssetImporter
{
    [[nodiscard]] std::string_view typeName() const override { return "__DerivedGateTexture"; }
    [[nodiscard]] uint32_t         version() const override { return 1; }
    bool import(ya::FAssetImportContext&, std::string& error) const override
    {
        error = "not used";
        return false;
    }
};

ya::AssetSlotHandle decodeTypeFallback(const ya::FAssetDecodeRequest&)
{
    ADD_FAILURE() << "a type with an importer must not fall through to a type decoder";
    return {};
}

TEST(AssetDecoderGateTest, MissingDerivedForAnImportedTypeFailsClosed)
{
    ya::AssetImporterRegistry::get().registerImporter(std::make_unique<GateImporter>());
    ya::AssetDecoderRegistry::get().registerTypeDecoder("__DerivedGateTexture", &decodeTypeFallback);

    ya::AssetRecord record;
    record.uuid       = ya::AssetId::generate();
    record.type       = "__DerivedGateTexture";
    record.sourcePath = "Content/Textures/__gate_missing.png";
    record.hasSource  = true;

    std::string error;
    const ya::AssetSlotHandle slot = ya::AssetDecoderRegistry::get().decode(
        record, record.sourcePath, false, error);
    EXPECT_EQ(slot, nullptr);
    EXPECT_NE(error.find("run ./ya asset import --all"), std::string::npos);
}

TEST(AssetDecoderGateTest, PackagedRecordUsesItsManifestFormat)
{
    ya::AssetRecord record;
    record.uuid           = ya::AssetId::generate();
    record.type           = "__DerivedGateTexture";
    record.sourcePath     = "Assets/aa/0000000000000000000000000000000000000000000000000000000000000000.bin";
    record.hasSource      = true;
    record.packagedFormat = "__gate-format";

    bool called = false;
    ya::AssetDecoderRegistry::get().registerFormatDecoder(
        "__gate-format", [&called](const ya::FAssetDecodeRequest&) {
            called = true;
            return ya::AssetSlotHandle{};
        });

    std::string error;
    (void)ya::AssetDecoderRegistry::get().decode(record, record.sourcePath, true, error);
    EXPECT_TRUE(called);
    EXPECT_TRUE(error.empty());
}

} // namespace
