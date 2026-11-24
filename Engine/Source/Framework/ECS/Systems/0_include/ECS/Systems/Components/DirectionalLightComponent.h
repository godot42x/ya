#pragma once

#include "Core/Reflection/Reflection.h"
#include "ECS/Component.h"

namespace ya
{

struct DirectionalLightComponent : public IComponent
{
    YA_REFLECT_BEGIN(DirectionalLightComponent)
    YA_REFLECT_FIELD(_direction)
    YA_REFLECT_FIELD(bEnable)
    YA_REFLECT_FIELD(_color, .color())
    YA_REFLECT_FIELD(intensity)

    YA_REFLECT_FIELD(_orthoHalfWidth)
    YA_REFLECT_FIELD(_orthoHalfHeight)
    YA_REFLECT_FIELD(_nearPlane)
    YA_REFLECT_FIELD(_farPlane)
    YA_REFLECT_FIELD(_lightDistance)
    YA_REFLECT_END()

    // optional: use the TransformComponent's rotation to determine direction first
    glm::vec3 _direction = glm::normalize(glm::vec3(-0.5f, -1.0f, -0.3f));

    bool      bEnable   = true;
    glm::vec3 _color    = glm::vec3(1.0f);
    // Radiance, in the same units the sky irradiance uses (about 1 for an
    // overcast sky). A daylight sun sits well above that: at 1.0 the sky
    // wins and the scene reads as ambient only, which is what "the sun
    // lights nothing" looks like. 5.0 was measured on the demo scene:
    // 20.8% of the frame changes by more than 12/255 against a black sun,
    // and nothing clips.
    float     intensity = 5.0f;

    // Shadow mapping parameters
    float _orthoHalfWidth  = 20.0f;
    float _orthoHalfHeight = 20.0f;
    float _nearPlane       = 0.1f;
    float _farPlane        = 100.0f;
    float _lightDistance   = 20.0f;

    DirectionalLightComponent()                                      = default;
    DirectionalLightComponent(const DirectionalLightComponent&)      = default;
    DirectionalLightComponent& operator=(const DirectionalLightComponent&) = default;
};

} // namespace ya
