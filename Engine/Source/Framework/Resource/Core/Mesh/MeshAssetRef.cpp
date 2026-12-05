#include "Resource/Core/Mesh/MeshAssetRef.h"

namespace ya
{

// AssetRef<> members are inline in Core/Common/AssetRef.h, but its base is
// YA_CORE_API, so MSVC treats every member of a derived class template as
// dll interface and emits dllimport references for them. A consumer in another
// module (ya-render-3d) then needs the symbol from this DLL and it was never
// emitted: nothing here instantiated the template. SpriteAnimationSetRef works
// by accident, because its reflection registration in ya-foundation-core
// instantiates AssetRef<SpriteAnimationSet>. Naming the instantiation is the
// reliable form of the same thing.
template struct YA_RESOURCE_CORE_API AssetRef<Mesh>;

} // namespace ya
