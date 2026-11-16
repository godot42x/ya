#include "Scene/Serialization/PrefabDocument.h"

#include "Core/Os/File.h"
#include "Resource/Core/Meta/AssetDecoder.h"

#include <nlohmann/json.hpp>

#include <memory>

namespace ya
{

namespace
{

AssetSlotHandle decodePrefabDocument(const FAssetDecodeRequest& request)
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
    auto document = std::make_shared<FPrefabDocument>();
    if (!parsePrefabDocumentJson(json, *document, error)) {
        return {};
    }
    auto slot        = std::make_shared<AssetSlot<FPrefabDocument>>();
    slot->resource   = std::move(document);
    slot->state      = EAssetSlotState::Ready;
    slot->generation = 1;
    return slot;
}

struct PrefabDocumentDecoderRegistration
{
    PrefabDocumentDecoderRegistration()
    {
        AssetDecoderRegistry::get().registerFormatDecoder("prefab-v1", &decodePrefabDocument);
    }
};

const PrefabDocumentDecoderRegistration g_prefabDocumentDecoderRegistration;

} // namespace

} // namespace ya
