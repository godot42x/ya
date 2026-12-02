#pragma once

#include "App/Module/Module.h"

#include <glm/vec3.hpp>

#include <cstdint>
#include <string_view>

namespace ya
{

struct Scene;

inline constexpr FInterfaceId YA_EDITOR_AUTOMATION_CONTROL_INTERFACE =
    makeInterfaceId("ya.EditorAutomationControl");

struct IEditorAutomationControl
{
    virtual ~IEditorAutomationControl() = default;

    [[nodiscard]] virtual Scene* getAuthoringScene() const = 0;
    virtual bool setEditorCameraTransform(const glm::vec3& position, const glm::vec3& rotation) = 0;
    /// Degrees. The authoring camera keeps this FOV even under an orthographic
    /// projection, because an ortho matrix has no field of view of its own.
    virtual bool setEditorCameraFov(float fovDegrees) = 0;
    /// The editor view option `View > Show Editor Gizmos`: the same switch the
    /// editor's own menu drives. Returns false when there is no editor to set it on.
    virtual bool setEditorGizmosVisible(bool bVisible) = 0;
    /// The editor view option `View > Viewport Ortho XY`: the same switch the
    /// editor's own menu drives. Returns false when there is no editor to set it on.
    virtual bool setEditorOrthoXY(bool bEnabled) = 0;
    /// Where the orthographic authoring View starts drawing, in metres in front of the
    /// camera. Setting it hides the geometry that sits between the camera and the canvas
    /// plane, which an orthographic View would otherwise show.
    virtual bool setEditorOrthoNearClip(float metres) = 0;
    [[nodiscard]] virtual float editorOrthoNearClip() const = 0;

    /// The projection matrix the authoring view renders with this frame. Depth in
    /// it is a contract, not a detail: row 2 says which range the pipelines were
    /// built for, so the caller can assert it instead of inferring it from pixels.
    [[nodiscard]] virtual glm::mat4 getEditorCameraProjection() const = 0;
    virtual bool focusEditorCameraOnWorldPoint(const glm::vec3& target,
                                               float             distance,
                                               float             heightOffset) = 0;
    /// Select an authoring-scene entity. A non-zero `uuid` is the IDComponent
    /// value; with uuid 0 the node `name` is used instead, which is the only way
    /// to reach entities that carry no IDComponent (cameras, generated
    /// companions). Returns false when there is no editor, no authoring scene,
    /// or no such entity.
    virtual bool selectEntity(uint64_t uuid, std::string_view name) = 0;
    /// The UUID the editor's selection reports, or 0 when nothing is selected.
    [[nodiscard]] virtual uint64_t getSelectedEntityUuid() const = 0;
};

} // namespace ya

