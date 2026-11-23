#pragma once
#include "Core/Reflection/Reflection.h"
#include "ECS/Component.h"


namespace ya
{
/// An omni light. A cone light is a different type (SpotLightComponent), not
/// this type with a flag switched on.
struct PointLightComponent : public IComponent
{
    YA_REFLECT_BEGIN(PointLightComponent)
    YA_REFLECT_FIELD(color, .color())
    YA_REFLECT_FIELD(intensity)
    /// Whether this light casts shadows. Authored, not inferred: which lamp
    /// casts is a level decision, not an artifact of the order lights reached
    /// the frame.
    YA_REFLECT_FIELD(bCastShadow)
    YA_REFLECT_FIELD(farPlane)
    YA_REFLECT_END()

    glm::vec3 color       = glm::vec3{1.0f};
    float     intensity   = 1.0f;
    bool      bCastShadow = true;
    /// How far the light reaches.
    float farPlane = 100.0f;

    PointLightComponent()                                       = default;
    PointLightComponent(const PointLightComponent&)             = default;
    PointLightComponent& operator=(const PointLightComponent&)  = default;
};
} // namespace ya
