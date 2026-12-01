#pragma once

// The Blinn-Phong specular term, stated once.
//
// Two shading paths use it: the deferred light loop (LightPass, shading model 2) and the forward
// Phong path (PhongLit). Both used to spell the halfway vector out, and two copies of a highlight
// do not disagree loudly -- they disagree where the highlight lands, so a screenshot review sees
// "lighting looks different" and cannot say which side is wrong.
float blinnPhongSpecular(float3 normal, float3 lightDirection, float3 viewDirection, float shininess)
{
    const float3 halfwayDirection = normalize(lightDirection + viewDirection);
    return pow(max(dot(normal, halfwayDirection), 0.0), shininess);
}
