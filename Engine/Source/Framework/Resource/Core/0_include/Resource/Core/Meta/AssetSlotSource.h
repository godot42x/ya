#pragma once

#include "Core/Api.h"
#include "Core/Common/AssetSlot.h"

#include <string>

namespace ya
{

struct AssetRecord;

/**
 * @brief Runtime owner of a typed asset slot for one resource type.
 *
 * A document asset owns its source file and is served by IAssetStore. A
 * runtime resource such as a texture or model is produced from a Derived
 * generation, so its slot cache must live with the runtime manager that owns
 * the settings and invalidate path. The AssetRef resolver calls this before
 * decoding; the generic decoder remains the cold/import path.
 */
class YA_RESOURCE_CORE_API IAssetSlotSource
{
  public:
    // Out of line: an inline `= default` destructor emits inside every consumer,
    // so the DLL never exports the symbol a derived class in another module
    // needs for its scalar deleting destructor.
    virtual ~IAssetSlotSource();

    virtual AssetSlotHandle acquire(const AssetRecord& record, const std::string& sourcePath, bool bPackaged,
                                    std::string& error) = 0;
};

} // namespace ya
