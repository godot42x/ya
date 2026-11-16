#include "Resource/Core/Material/MaterialDocument.h"

#include "Core/Os/File.h"
#include "Resource/Core/Meta/AssetDecoder.h"

#include <nlohmann/json.hpp>

#include <memory>

namespace ya
{

namespace
{

AssetSlotHandle decodeMaterialDocument(const FAssetDecodeRequest& request)
{
    if (request.record == nullptr) {
        return {};
    }
    std::string text;
    std::string error;
    if (Os::readFile(request.payloadPath.string(), text, error) != Os::EFileReadResult::Read) {
        return {};
    }
    nlohmann::json json;
    try {
        json = nlohmann::json::parse(text);
    }
    catch (const std::exception&) {
        return {};
    }
    auto document = std::make_shared<FMaterialDocument>();
    if (!parseMaterialDocumentJson(json, *document, error)) {
        return {};
    }
    auto slot        = std::make_shared<AssetSlot<FMaterialDocument>>();
    slot->resource   = std::move(document);
    slot->state      = EAssetSlotState::Ready;
    slot->generation = 1;
    return slot;
}

struct MaterialDocumentDecoderRegistration
{
    MaterialDocumentDecoderRegistration()
    {
        AssetDecoderRegistry::get().registerFormatDecoder("material-v1", &decodeMaterialDocument);
    }
};

const MaterialDocumentDecoderRegistration g_materialDocumentDecoderRegistration;

} // namespace

} // namespace ya
