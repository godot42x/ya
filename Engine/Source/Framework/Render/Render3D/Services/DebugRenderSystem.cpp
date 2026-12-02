#include "Render3D/Services/DebugRenderSystem.h"

#include <algorithm>

namespace ya
{

DebugRenderSystem& DebugRenderSystem::get()
{
    static DebugRenderSystem instance;
    return instance;
}

void DebugRenderSystem::init(IRender* render)
{
    if (_primitives._render == render) {
        return;
    }

    if (_primitives._render) {
        _primitives.destroy();
    }
    _primitives.init(render);
}

void DebugRenderSystem::destroy()
{
    _primitives.destroy();
}

void DebugRenderSystem::addLine(const glm::vec3& from, const glm::vec3& to, const glm::vec4& color)
{
    _primitives.addLine(from, to, color);
}

void DebugRenderSystem::addSphere(const glm::vec3& center, float radius, const glm::vec4& color)
{
    _primitives.addSphere(center, radius, color);
}

void DebugRenderSystem::addCylinder(const glm::mat4& model, const glm::vec4& color)
{
    _primitives.addCylinder(model, color);
}

void DebugRenderSystem::addCone(const glm::mat4& model, const glm::vec4& color)
{
    _primitives.addCone(model, color);
}

void DebugRenderSystem::addLineImmediate(const glm::vec3& from, const glm::vec3& to, const glm::vec4& color)
{
    _primitives.addLineImmediate(from, to, color);
}

void DebugRenderSystem::addSphereImmediate(const glm::vec3& center, float radius, const glm::vec4& color)
{
    _primitives.addSphereImmediate(center, radius, color);
}

void DebugRenderSystem::addCylinderImmediate(const glm::mat4& model, const glm::vec4& color)
{
    _primitives.addCylinderImmediate(model, color);
}

void DebugRenderSystem::addConeImmediate(const glm::mat4& model, const glm::vec4& color)
{
    _primitives.addConeImmediate(model, color);
}

void DebugRenderSystem::beginFrame()
{
    _primitives.beginFrame();
}

void DebugRenderSystem::refreshPipelineFormats(const RenderAttachmentFormats& formats)
{
    _primitives.refreshPipelineFormats(formats);
}

void DebugRenderSystem::draw(CommandBuffer*  cmdBuf,
                             uint32_t         viewWidth,
                             uint32_t         viewHeight,
                             const glm::mat4& projection,
                             const glm::mat4& view,
                             uint32_t         flightSlot)
{
    _primitives.draw(cmdBuf, viewWidth, viewHeight, projection, view, flightSlot);
}

DebugNormalSettings DebugRenderSystem::buildNormalSettings() const
{
    const auto snapshot = buildSettingsSnapshot();

    DebugNormalSettings settings{};
    settings.bEnabled            = snapshot.bDrawMeshNormals;
    settings.bDrawStatic         = snapshot.bNormalLinesStatic;
    settings.bDrawSkinned        = snapshot.bNormalLinesSkinned;
    settings.bDepthTest          = snapshot.bDepthTest;
    settings.bOnlySelected       = snapshot.bNormalLinesOnlySelected;
    settings.selectedEntities    = snapshot.normalLinesSelectedEntities;
    settings.selectedEntityCount = std::min(snapshot.normalLinesSelectedEntityCount,
                                            kMaxDebugNormalSelectedEntities);
    settings.maxMeshes           = snapshot.normalLinesMaxMeshes;
    settings.lineLengthScale     = snapshot.normalLinesLengthScale;
    settings.bColorByNormal      = snapshot.bNormalLinesColorByNormal;
    return settings;
}

DebugPrimitives::SettingsSnapshot DebugRenderSystem::buildSettingsSnapshot() const
{
    return _primitives.buildSettingsSnapshot();
}

void DebugRenderSystem::requestSettings(const DebugPrimitives::SettingsSnapshot& settings)
{
    _primitives.requestSettings(settings);
}

} // namespace ya
