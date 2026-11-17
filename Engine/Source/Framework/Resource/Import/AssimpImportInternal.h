#pragma once

#include "Core/Math/Geometry.h"
#include "Resource/Core/Meta/AssetImporter.h"
#include "Resource/Import/ModelProductHelpers.h"
#include "Resource/Loader/Model/TinyGLTFSupport.h"

#include <assimp/matrix4x4.h>
#include <assimp/scene.h>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <map>
#include <string>
#include <vector>

namespace ya::assimp_import
{

glm::mat4 toGlmMat4(const aiMatrix4x4& matrix);
glm::vec3 flipHandedness(const glm::vec3& value);
glm::quat flipHandedness(const glm::quat& value);
bool      readSourceHandedness(const aiScene& scene, const std::string& sourcePath, CoordinateSystem& out,
                               std::string& error);

inline int appendBufferView(tinygltf::Model& model, const void* data, size_t bytes, int target)
{
    tinygltf::BufferView view;
    view.buffer              = 0;
    view.byteOffset          = model.buffers[0].data.size();
    view.byteLength          = bytes;
    view.target              = target;
    const unsigned char* raw = static_cast<const unsigned char*>(data);
    model.buffers[0].data.insert(model.buffers[0].data.end(), raw, raw + bytes);
    while (model.buffers[0].data.size() % 4u != 0u) {
        model.buffers[0].data.push_back(0);
    }
    model.bufferViews.push_back(view);
    return static_cast<int>(model.bufferViews.size()) - 1;
}

inline int addFloatAccessor(tinygltf::Model& model, const std::vector<float>& values, int components, int target)
{
    const int          view = appendBufferView(model, values.data(), values.size() * sizeof(float), target);
    tinygltf::Accessor accessor;
    accessor.bufferView    = view;
    accessor.byteOffset    = 0;
    accessor.componentType = TINYGLTF_COMPONENT_TYPE_FLOAT;
    accessor.count         = components > 0 ? values.size() / static_cast<size_t>(components) : 0;
    accessor.type          = components == 2 ? TINYGLTF_TYPE_VEC2
                           : components == 3 ? TINYGLTF_TYPE_VEC3
                           : components == 4 ? TINYGLTF_TYPE_VEC4
                                             : TINYGLTF_TYPE_SCALAR;
    model.accessors.push_back(accessor);
    return static_cast<int>(model.accessors.size()) - 1;
}

inline int addUShort4Accessor(tinygltf::Model& model, const std::vector<unsigned short>& values, int target)
{
    const int          view = appendBufferView(model, values.data(), values.size() * sizeof(unsigned short), target);
    tinygltf::Accessor accessor;
    accessor.bufferView    = view;
    accessor.byteOffset    = 0;
    accessor.componentType = TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT;
    accessor.count         = values.size() / 4u;
    accessor.type          = TINYGLTF_TYPE_VEC4;
    model.accessors.push_back(accessor);
    return static_cast<int>(model.accessors.size()) - 1;
}

inline int addUIntAccessor(tinygltf::Model& model, const std::vector<unsigned int>& values, int target)
{
    const int          view = appendBufferView(model, values.data(), values.size() * sizeof(unsigned int), target);
    tinygltf::Accessor accessor;
    accessor.bufferView    = view;
    accessor.byteOffset    = 0;
    accessor.componentType = TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT;
    accessor.count         = values.size();
    accessor.type          = TINYGLTF_TYPE_SCALAR;
    model.accessors.push_back(accessor);
    return static_cast<int>(model.accessors.size()) - 1;
}

inline std::string subassetHint(const FAssetImportContext& context, const std::string& label)
{
    return context.sourceSpelling + "#" + label;
}

struct AssimpImportState
{
    FAssetImportContext&                 context;
    const aiScene&                       scene;
    std::string                          source;
    bool                                 bFlip = false;
    model_products::FSubassetLabeler     labels;
    tinygltf::Model                      model;
    std::map<const aiNode*, int>         nodeIndexByPtr;
    std::map<std::string, int>           nodeIndexByName;
    std::map<const aiNode*, std::string> prefabIdByNode;
    std::vector<AssetId>                 meshIds;
    std::vector<std::string>             meshLabels;
    std::vector<int>                     skinForMesh;
    std::vector<AssetId>                 skinIds;
    std::vector<std::string>             skinLabels;
    std::vector<AssetId>                 animationIds;
    std::vector<std::string>             animationLabels;
    std::vector<AssetId>                 materialSlotIds;
    std::vector<std::string>             materialSlotHints;
};

bool buildMeshes(AssimpImportState& state, std::string& error);
bool writeAnimations(AssimpImportState& state, std::string& error);
bool writeMaterials(AssimpImportState& state, std::string& error);
bool writePrefab(AssimpImportState& state, std::string& error);

} // namespace ya::assimp_import
