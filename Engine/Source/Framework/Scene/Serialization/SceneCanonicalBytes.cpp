#include "Scene/Serialization/SceneCanonicalBytes.h"

#include "Core/Common/JsonFormat.h"
#include "Core/System/VirtualFileSystem.h"
#include "Scene/Core/Scene.h"
#include "Scene/Serialization/SceneSerializer.h"

#include <stdexcept>

namespace ya
{

std::string sceneDocumentToCanonicalBytes(const nlohmann::json& document)
{
    Scene scene("canonical");
    SceneSerializer(&scene).deserialize(document);
    nlohmann::json saved = SceneSerializer(&scene).serialize();
    SceneSerializer::normalizePaths(saved);
    return dumpJsonCompactLeaves(saved);
}

std::string serializeSceneToCanonicalBytes(const std::string& path)
{
    VirtualFileSystem* vfs = VirtualFileSystem::get();
    std::string        text;
    if (vfs == nullptr || !vfs->readFileToString(path, text)) {
        throw std::runtime_error("serializeSceneToCanonicalBytes: cannot read " + path);
    }
    return sceneDocumentToCanonicalBytes(nlohmann::json::parse(text));
}

} // namespace ya
