#pragma once

#include "Core/Api.h"
#include "RHI/Core/RenderAttachmentFormats.h"
#include "Render3D/Common/DebugNormalSettings.h"
#include "Render3D/Pipelines/DebugPrimitives.h"

namespace ya
{

struct RenderRuntime;

struct YA_RENDER_3D_API DebugRenderSystem
{
    static DebugRenderSystem& get();

    void init(IRender* render);
    void destroy();

    // Game thread: enqueue for next render frame.
    void addLine(const glm::vec3& from, const glm::vec3& to, const glm::vec4& color = glm::vec4(1.0f));
    void addSphere(const glm::vec3& center, float radius, const glm::vec4& color = glm::vec4(1.0f));
    void addCylinder(const glm::mat4& model, const glm::vec4& color = glm::vec4(1.0f));
    void addCone(const glm::mat4& model, const glm::vec4& color = glm::vec4(1.0f));

    // Render thread: visible in current frame.
    void addLineImmediate(const glm::vec3& from, const glm::vec3& to, const glm::vec4& color = glm::vec4(1.0f));
    void addSphereImmediate(const glm::vec3& center, float radius, const glm::vec4& color = glm::vec4(1.0f));
    void addCylinderImmediate(const glm::mat4& model, const glm::vec4& color = glm::vec4(1.0f));
    void addConeImmediate(const glm::mat4& model, const glm::vec4& color = glm::vec4(1.0f));

    void beginFrame();
    void refreshPipelineFormats(const RenderAttachmentFormats& formats);
    void draw(CommandBuffer* cmdBuf,
              uint32_t viewWidth,
              uint32_t viewHeight,
              const glm::mat4& projection,
              const glm::mat4& view,
              uint32_t flightSlot);
    [[nodiscard]] DebugPrimitives::SettingsSnapshot buildSettingsSnapshot() const;
    /// The debug-normal pass's own view of the snapshot. Values only: the render pipeline decides
    /// whether anything is drawn at all from bEnabled.
    [[nodiscard]] DebugNormalSettings buildNormalSettings() const;
    [[nodiscard]] DebugPrimitives&       getPrimitives() { return _primitives; }
    [[nodiscard]] const DebugPrimitives& getPrimitives() const { return _primitives; }
    void requestSettings(const DebugPrimitives::SettingsSnapshot& settings);

  private:
    DebugPrimitives _primitives;
};

} // namespace ya
