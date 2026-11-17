#include "Render3D/Material/UnlitMaterial.h"

namespace ya
{

// UnlitMaterial is now a lean runtime GPU cache.
// All parameter/texture manipulation is done through the reflected material
// family parameters (FUnlitFamilyParams) on the MeshRenderer slot
// via sync methods. No direct setter APIs remain.

} // namespace ya
