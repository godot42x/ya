#include "Resource/Import/AssimpAssetImporter.h"

#include "AssimpImportInternal.h"
#include "Core/Math/Geometry.h"
#include "Core/Reflection/ReflectionSerializer.h"
#include "Core/System/VirtualFileSystem.h"
#include "Resource/Loader/Model/TinyGLTFSupport.h"

#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <sstream>
#include <string>

namespace ya
{
namespace fs = std::filesystem;

namespace
{

bool declareObjMaterialLibraries(FAssetImportContext& context, const std::string& source, std::string& error)
{
    std::string ext = fs::path(source).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch)
                   { return static_cast<char>(std::tolower(ch)); });
    if (ext != ".obj") {
        return true;
    }

    // A .obj keeps colours and map paths in its .mtl. That file is a real input:
    // editing only the .mtl must invalidate the model's build key, so declare it.
    std::string        objText;
    VirtualFileSystem* vfs = VirtualFileSystem::get();
    if (vfs != nullptr && vfs->readFileToString(source, objText)) {
        std::istringstream objStream(objText);
        std::string        line;
        while (std::getline(objStream, line)) {
            if (line.rfind("mtllib", 0) != 0) {
                continue;
            }
            std::istringstream tokens(line.substr(6));
            std::string        mtlName;
            while (tokens >> mtlName) {
                const fs::path  mtlPath = (fs::path(source).parent_path() / mtlName).lexically_normal();
                std::error_code ec;
                if (!fs::is_regular_file(mtlPath, ec) || ec) {
                    continue;
                }
                if (!context.addInput(mtlPath, mtlPath.generic_string(), error)) {
                    return false;
                }
            }
        }
    }
    return true;
}

bool addNormalizedGlbProducts(assimp_import::AssimpImportState& state, std::string& error)
{
    const aiScene& scene = state.scene;
    for (uint32_t meshIndex = 0; meshIndex < scene.mNumMeshes; ++meshIndex) {
        if (!state.context.addProduct(state.meshIds[meshIndex],
                                      {.label  = state.meshLabels[meshIndex],
                                       .kind   = "Mesh",
                                       .format = "glb-v1",
                                       .file   = "model.glb",
                                       .entry  = static_cast<int>(meshIndex)},
                                      error)) {
            return false;
        }
    }
    for (size_t skinIndex = 0; skinIndex < state.skinIds.size(); ++skinIndex) {
        if (!state.context.addProduct(state.skinIds[skinIndex],
                                      {.label  = state.skinLabels[skinIndex],
                                       .kind   = "Skin",
                                       .format = "glb-v1",
                                       .file   = "model.glb",
                                       .entry  = static_cast<int>(skinIndex)},
                                      error)) {
            return false;
        }
    }
    for (size_t animIndex = 0; animIndex < state.animationIds.size(); ++animIndex) {
        if (!state.context.addProduct(state.animationIds[animIndex],
                                      {.label  = state.animationLabels[animIndex],
                                       .kind   = "Animation",
                                       .format = "glb-v1",
                                       .file   = "model.glb",
                                       .entry  = static_cast<int>(animIndex)},
                                      error)) {
            return false;
        }
    }
    return true;
}

} // namespace

std::string_view AssimpAssetImporter::typeName() const { return "model"; }
uint32_t         AssimpAssetImporter::version() const { return 1; }
type_index_t     AssimpAssetImporter::settingsType() const { return type_index_v<FModelImportSettings>; }

bool AssimpAssetImporter::import(FAssetImportContext& context, std::string& error) const
{
    reflection::ensureRegistryReady();
    const std::string source = context.asset.sourcePath;
    if (source.empty()) {
        error = "model source path is empty";
        return false;
    }

    Assimp::Importer   importer;
    const unsigned int flags = aiProcess_Triangulate |
                               aiProcess_GenSmoothNormals |
                               aiProcess_CalcTangentSpace |
                               aiProcess_JoinIdenticalVertices |
                               aiProcess_ImproveCacheLocality |
                               aiProcess_FindDegenerates |
                               aiProcess_SortByPType |
                               aiProcess_FindInvalidData |
                               aiProcess_ValidateDataStructure |
                               aiProcess_LimitBoneWeights;
    const aiScene*     scene = importer.ReadFile(source, flags);
    if (scene == nullptr || scene->mRootNode == nullptr) {
        error = importer.GetErrorString();
        if (error.empty()) {
            error = "assimp could not load '" + source + "'";
        }
        return false;
    }

    // Handedness comes from the scene metadata, never from the file extension.
    // Left-handed sources negate Z on position, rotation, and vertex directions
    // and reverse triangle winding so the glb-v1 product stays in the engine basis.
    // Scale is not flipped.
    CoordinateSystem coordSystem = ENGINE_COORDINATE_SYSTEM;
    if (!assimp_import::readSourceHandedness(*scene, source, coordSystem, error)) {
        return false;
    }
    const bool bFlip = coordSystem != ENGINE_COORDINATE_SYSTEM;

    if (!declareObjMaterialLibraries(context, source, error)) {
        return false;
    }

    assimp_import::AssimpImportState state{
        .context = context,
        .scene   = *scene,
        .source  = source,
        .bFlip   = bFlip,
    };
    if (!assimp_import::buildMeshes(state, error)) {
        return false;
    }
    if (!assimp_import::writeMaterials(state, error)) {
        return false;
    }
    if (!assimp_import::writeAnimations(state, error)) {
        return false;
    }

    tinygltf::TinyGLTF writer;
    if (!writer.WriteGltfSceneToFile(&state.model, context.productPath("model.glb").string(), true, true, false, true)) {
        error = "failed to write normalized GLB";
        return false;
    }
    if (!addNormalizedGlbProducts(state, error)) {
        return false;
    }
    if (!assimp_import::writePrefab(state, error)) {
        return false;
    }
    return true;
}

void registerAssimpAssetImporter()
{
    AssetImporterRegistry::get().registerImporter(std::make_unique<AssimpAssetImporter>());
}

} // namespace ya
