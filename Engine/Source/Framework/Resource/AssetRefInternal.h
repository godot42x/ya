#pragma once

namespace ya
{

/// Install the engine's AssetRef resolver. Private to the resource module: the function is called
/// by the module's own bootstrap and has no cross-image ABI.
void installEngineAssetRefResolver();

} // namespace ya
