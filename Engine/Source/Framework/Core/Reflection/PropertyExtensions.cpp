#include "Core/Reflection/PropertyExtensions.h"

#include <unordered_map>

namespace ya::reflection::detail
{

namespace
{

// One table for the whole process. It is intentionally leaked: a reflection
// extension is process-lifetime data, and the accessor inside it was created by
// whichever module reflected the field. Freeing it from Core's exit handler
// would run that module's destructor after the module may already be gone.
//
// Timing/threading: registration runs during static initialisation or module
// load, before any reader can ask for the extension, and the table is only ever
// appended to. A module reload re-registers the same field type and hits the
// duplicate check, so it never mutates an entry under a live reader.
using ExtensionTable = std::unordered_map<::refl::type_index_t, std::unique_ptr<ContainerPropertyExtension>>;

ExtensionTable &extensions()
{
    static ExtensionTable *table = new ExtensionTable();
    return *table;
}

} // namespace

void registerContainerExtension(::refl::type_index_t typeIndex, EContainer containerType,
                                std::unique_ptr<IContainerProperty> accessor)
{
    auto &table = extensions();
    // The extension is a pure function of the field type, so a second module
    // registering the same field type contributes nothing new. Keep the first
    // so the table never changes under a live reader.
    if (table.find(typeIndex) != table.end()) {
        return;
    }

    auto extension               = std::make_unique<ContainerPropertyExtension>();
    extension->isContainer       = true;
    extension->containerType     = containerType;
    extension->containerAccessor = std::move(accessor);
    table.emplace(typeIndex, std::move(extension));
}

const ContainerPropertyExtension *findContainerExtension(::refl::type_index_t typeIndex)
{
    auto &table = extensions();
    const auto it = table.find(typeIndex);
    return it == table.end() ? nullptr : it->second.get();
}

namespace
{

// Same lifetime contract as the container table above.
using OptionalExtensionTable = std::unordered_map<::refl::type_index_t, std::unique_ptr<OptionalPropertyExtension>>;

OptionalExtensionTable &optionalExtensions()
{
    static OptionalExtensionTable *table = new OptionalExtensionTable();
    return *table;
}

} // namespace

void registerOptionalExtension(::refl::type_index_t typeIndex, std::unique_ptr<IOptionalProperty> accessor)
{
    auto &table = optionalExtensions();
    if (table.find(typeIndex) != table.end()) {
        return;
    }

    auto extension              = std::make_unique<OptionalPropertyExtension>();
    extension->isOptional       = true;
    extension->optionalAccessor = std::move(accessor);
    table.emplace(typeIndex, std::move(extension));
}

const OptionalPropertyExtension *findOptionalExtension(::refl::type_index_t typeIndex)
{
    auto &table = optionalExtensions();
    const auto it = table.find(typeIndex);
    return it == table.end() ? nullptr : it->second.get();
}

} // namespace ya::reflection::detail