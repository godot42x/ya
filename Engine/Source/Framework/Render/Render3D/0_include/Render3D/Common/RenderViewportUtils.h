#pragma once

// Kept so existing includes keep resolving; the helper moved to the RHI layer
// because the 2D renderer records viewports too and must not depend on Render3D.
#include "RHI/Core/RenderingInfoUtils.h"
