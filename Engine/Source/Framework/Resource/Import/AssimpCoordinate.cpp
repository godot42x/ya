#include "AssimpImportInternal.h"

#include "Resource/Core/Model/ModelImporterCommon.h"

#include <assimp/metadata.h>
#include <assimp/scene.h>

namespace ya::assimp_import
{

glm::mat4 toGlmMat4(const aiMatrix4x4& matrix)
{
    return {
        {matrix.a1, matrix.b1, matrix.c1, matrix.d1},
        {matrix.a2, matrix.b2, matrix.c2, matrix.d2},
        {matrix.a3, matrix.b3, matrix.c3, matrix.d3},
        {matrix.a4, matrix.b4, matrix.c4, matrix.d4},
    };
}

glm::vec3 flipHandedness(const glm::vec3& value)
{
    return {value.x, value.y, -value.z};
}

glm::quat flipHandedness(const glm::quat& value)
{
    // S * q * S, where S mirrors Z. This keeps the rotation's X/Y action and
    // reverses its Z action, matching the position and vertex mirror.
    return {-value.z, value.w, -value.y, value.x};
}

/// FBX stores its axis in scene metadata and Assimp does not convert it, so
/// that metadata is the authority. Wavefront OBJ and Collada have no axis
/// metadata; their specifications fix them as right-handed, which is recorded
/// here rather than guessed per file. Every other format fails closed.
bool readSourceHandedness(const aiScene& scene, const std::string& sourcePath, CoordinateSystem& out,
                          std::string& error)
{
    const std::string extension = model_importer::detail::getNormalizedModelExtension(sourcePath);
    if (extension == ".obj" || extension == ".dae" || extension == ".collada") {
        out = CoordinateSystem::RightHanded;
        return true;
    }
    if (scene.mMetaData == nullptr) {
        error = "model '" + sourcePath + "' has no axis metadata, so its coordinate handedness is unknown";
        return false;
    }
    int upAxis = 1;
    if (!scene.mMetaData->Get("UpAxis", upAxis)) {
        error = "model scene metadata has no UpAxis, so its coordinate handedness is unknown";
        return false;
    }
    int upSign    = 1;
    int frontAxis = 2;
    int frontSign = 1;
    int coordAxis = 0;
    int coordSign = 1;
    scene.mMetaData->Get("UpAxisSign", upSign);
    scene.mMetaData->Get("FrontAxis", frontAxis);
    scene.mMetaData->Get("FrontAxisSign", frontSign);
    scene.mMetaData->Get("CoordAxis", coordAxis);
    scene.mMetaData->Get("CoordAxisSign", coordSign);
    if (upAxis < 0 || upAxis > 2 || frontAxis < 0 || frontAxis > 2 || coordAxis < 0 || coordAxis > 2 ||
        upAxis == frontAxis || frontAxis == coordAxis || coordAxis == upAxis) {
        error = "model scene metadata has an invalid axis triple";
        return false;
    }
    // FBX: 0=X, 1=Y, 2=Z. Right-handed means Up x Front points along CoordAxis.
    const int  crossAxis   = 3 - upAxis - frontAxis;
    const int  crossSign   = upSign * frontSign * ((upAxis + 1) % 3 == frontAxis ? 1 : -1);
    const bool rightHanded = crossAxis == coordAxis && crossSign == coordSign;
    out                    = rightHanded ? CoordinateSystem::RightHanded : CoordinateSystem::LeftHanded;
    return true;
}

} // namespace ya::assimp_import
