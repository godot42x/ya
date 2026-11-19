#pragma once

#include "PBRForward.slang.h"
#include "PhongLit.slang.h"
#include "Unlit.slang.h"

namespace ya
{

/**
 * @brief One View's forward-shading CPU payloads.
 *
 * The shading passes fill these from the View's frame data; a pipeline uploads
 * them into its own frame arena and binds the resulting slices. The struct is
 * pipeline-neutral on purpose: Forward and Deferred share the passes, so the
 * shading contract cannot live in either pipeline's frame resource set.
 */
struct ForwardFramePayloads
{
    slang_types::PBRForward::FrameData pbrFrame{};
    slang_types::PBRForward::LightData pbrLight{};
    slang_types::PhongLit::FrameData   phongFrame{};
    slang_types::PhongLit::LightData   phongLight{};
    slang_types::PhongLit::DebugData   phongDebug{};
    slang_types::Unlit::FrameUBO       unlitFrame{};
};

} // namespace ya
