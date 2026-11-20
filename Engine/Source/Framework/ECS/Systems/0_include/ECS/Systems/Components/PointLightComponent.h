#pragma once
#include "Core/Reflection/Reflection.h"
#include "ECS/Component.h"


namespace ya
{
// Light component for lighting
struct PointLightComponent : public IComponent
{
    YA_REFLECT_BEGIN(PointLightComponent)
    YA_REFLECT_FIELD(_type)
    YA_REFLECT_FIELD(_constant)
    YA_REFLECT_FIELD(_linear)
    YA_REFLECT_FIELD(_quadratic)

    YA_REFLECT_FIELD(color, .color())
    YA_REFLECT_FIELD(intensity)
    /// Whether this light casts shadows. Authored, not inferred: which lamp
    /// casts is a level decision, not an artifact of the order lights reached
    /// the frame.
    YA_REFLECT_FIELD(bCastShadow)


    YA_REFLECT_FIELD(nearPlane);
    YA_REFLECT_FIELD(farPlane);

    YA_REFLECT_FIELD(_innerConeAngle, .manipulate(0.0f, 90.0f, 0.1f, ya::reflection::ManipulatorType::Slider))
    YA_REFLECT_FIELD(_outerConeAngle, .manipulate(0.0f, 90.0f, 0.1f, ya::reflection::ManipulatorType::Slider))
    YA_REFLECT_END()
  private:
  public:
    // TODO: one represent multiple light types?
    enum Type
    {
        Point = 0,
        Spot  = 1, // 手电筒
    };
    // TODO: reflect draw the enum in imgui
    int _type = Type::Point;

    // attenuation factors
    float _constant  = 1.0f;
    float _linear    = 0.09f;
    float _quadratic = 0.032f;

    glm::vec3 color     = glm::vec3{1.0};
    float     intensity = 1.0f;
    bool      bCastShadow = true;


    float _innerConeAngle = 30.0f; // For spot lights
    float _outerConeAngle = 45.0f; // For spot lights
    float nearPlane       = 0.1f;
    float farPlane        = 100.0f;

    PointLightComponent()                                = default;
    PointLightComponent(const PointLightComponent&)      = default;
    PointLightComponent& operator=(const PointLightComponent&) = default;
};
} // namespace ya