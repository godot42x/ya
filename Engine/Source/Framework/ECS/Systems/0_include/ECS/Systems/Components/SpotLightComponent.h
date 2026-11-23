#pragma once
#include "Core/Reflection/Reflection.h"
#include "ECS/Component.h"


namespace ya
{
/// A cone light: the same shading inputs an omni has (colour, intensity, reach,
/// authored cast flag) plus the direction taken from its transform and two cone
/// angles. The cone is the only thing that differs, so the type says it instead
/// of a `_type` field sitting next to fields only one kind uses.
struct SpotLightComponent : public IComponent
{
    YA_REFLECT_BEGIN(SpotLightComponent)
    YA_REFLECT_FIELD(color, .color())
    YA_REFLECT_FIELD(intensity)
    /// Whether this light may cast shadows. Authored, not inferred: which lamp
    /// casts is a level decision, not an artifact of the order lights reached
    /// the frame.
    YA_REFLECT_FIELD(bCastShadow)
    YA_REFLECT_FIELD(farPlane)
    YA_REFLECT_FIELD(_innerConeAngle, .manipulate(0.0f, 90.0f, 0.1f, ya::reflection::ManipulatorType::Slider))
    YA_REFLECT_FIELD(_outerConeAngle, .manipulate(0.0f, 90.0f, 0.1f, ya::reflection::ManipulatorType::Slider))
    YA_REFLECT_END()

    glm::vec3 color       = glm::vec3{1.0f};
    float     intensity   = 1.0f;
    bool      bCastShadow = true;
    /// How far the light reaches.
    float farPlane = 100.0f;

    float _innerConeAngle = 30.0f;
    float _outerConeAngle = 45.0f;
};
} // namespace ya
