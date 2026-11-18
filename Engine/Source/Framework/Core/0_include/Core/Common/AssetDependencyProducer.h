#pragma once

// ============================================================================
// Forward-edge producers: "which assets does this file reference", answered by
// the file itself.
//
// A producer is registered by the module that owns the format, under the file
// suffix the format is written with. The dependency scan (Resource/Core) and any
// packer read this one table; there is no second suffix list anywhere. A format
// whose module is not linked is therefore ABSENT, not silently empty: the scan
// reports a diagnostic instead of "no references", which is the fail-closed
// answer a closure depends on.
//
// Three rules this file exists to hold:
//
//  1. A reference is DECLARED by the format, never guessed from a string. A
//     scene field is a reference because the reflection registry says its type is
//     an asset ref; a lua literal is a reference because it names a mount. No
//     suffix whitelist over arbitrary text lives here.
//  2. A declared reference is never dropped. The dependency layer owns what to do
//     with a uuid nobody declares (it reports it and keeps the edge).
//  3. A producer is pure: text in, declarations out. It touches no live object,
//     no resolver and no disk; diagnostics are how it states what it could not
//     classify.
// ============================================================================

#include "Core/Api.h"
#include "Core/Common/AssetId.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{

// How a declaration names its target: a typed asset (identity) or a file the
// engine only ever reads by path (lua module, shader, font, or a document that
// is not an asset yet).
enum class EAssetEdgeKind : uint8_t
{
    Asset,
    Path,
};

// One reference as the declaring file spells it.
struct AssetEdgeDeclaration
{
    EAssetEdgeKind kind = EAssetEdgeKind::Asset;
    AssetId        uuid;   // kind == Asset
    std::string    path;   // kind == Path: the spelling the file used
    std::string    origin; // where inside the referrer ("entities[0].components.X._a")
    // The asset type the declaring field is typed for (contract 6.1 "kind"):
    // empty when the format does not type the target. The scan compares it with
    // the registry record, so a texture field naming a mesh is a diagnostic.
    std::string    expectedType;
};

// What a producer could not classify. Typed, not free text: the scan turns each
// kind into its own diagnostic, so a consumer never has to match on wording.
enum class EAssetDeclarationIssue : uint8_t
{
    MalformedDocument,   // not the document the producer expects
    UnregisteredSchema,  // a class or field the file names is not registered
    UnclassifiedPayload, // a value that serializes itself, so its refs are unknown
};

struct AssetDeclarationIssue
{
    EAssetDeclarationIssue kind = EAssetDeclarationIssue::MalformedDocument;
    std::string            origin;  // where inside the referrer
    std::string            message;
};

struct AssetDependencyProducerResult
{
    std::vector<AssetEdgeDeclaration> edges;
    // Problems that are not edges: unparsable document, a component whose schema
    // is not registered. A result with issues is still usable, but it must not be
    // presented as complete coverage.
    std::vector<AssetDeclarationIssue> issues;
};

// What a producer is given: complete file bytes plus the canonical spelling of
// the referrer (diagnostics only; the producer never opens the file itself).
struct AssetDependencyProducerInput
{
    std::string path;
    std::string source;
};

using AssetDependencyProducerHandler =
    std::function<AssetDependencyProducerResult(const AssetDependencyProducerInput&)>;

enum class EAssetDependencyProducerError : uint8_t
{
    EmptySuffix,
    NullHandler,
    DuplicateSuffix,
};

class YA_CORE_API AssetDependencyProducerError : public std::runtime_error
{
  public:
    AssetDependencyProducerError(EAssetDependencyProducerError code, std::string suffix);

    EAssetDependencyProducerError code;
    std::string                   suffix;
};

// Register the handler for one format. The suffix names a FILE FORMAT, not a
// path: matching folds ASCII case and the longest registered suffix wins, so
// ".scene.json" beats ".json" without either producer knowing about the other.
// An empty suffix, an empty handler or a duplicate suffix throws
// AssetDependencyProducerError and leaves the existing registration unchanged.
YA_CORE_API void registerAssetDependencyProducer(std::string suffix, AssetDependencyProducerHandler handler);

// Does a producer cover this file? Registration is the declaration, and this
// query, dispatch and the scan diagnostics all read the same registry.
[[nodiscard]] YA_CORE_API bool hasAssetDependencyProducer(std::string_view referrerPath);

// The suffix of the producer dispatch would choose for this path, empty when no
// format is registered. It is the same longest-match rule as dispatch, so a
// report that groups edges by format cannot disagree with what ran.
[[nodiscard]] YA_CORE_API std::string assetDependencyProducerSuffix(std::string_view referrerPath);

// Run the producer that covers input.path. Nullopt when no format is registered
// for it: the caller must report that as a diagnostic, never as "no references".
[[nodiscard]] YA_CORE_API std::optional<AssetDependencyProducerResult> produceAssetDependencies(
    const AssetDependencyProducerInput& input);

} // namespace ya
