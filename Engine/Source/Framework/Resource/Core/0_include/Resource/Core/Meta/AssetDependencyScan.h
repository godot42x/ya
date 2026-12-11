#pragma once

// ============================================================================
// The dependency scan: turn the files a project contains into forward edges in
// AssetIndex, and say where it could not.
//
// Ownership stays where D2 put it: AssetRegistry answers identity (uuid, path,
// kind, scan diagnostics), AssetIndex answers the graph, and this file is the
// one place that joins them. It never stores kind, never re-scans roots and
// never writes files.
//
// Owner keys follow the same rule: a referrer that is an asset (the registry
// knows its uuid) becomes an AssetNodeKey::ofAsset node; a document that is not
// an asset yet (a scene or a .yaui file carries no document head uuid) becomes a
// path node spelled the canonical way. Target keys do the same for declared path
// references, so a lua literal that names an existing asset lands on that asset.
//
// Fail-closed rules, all of them diagnostics rather than an empty edge set:
//  - a nominated referrer whose format has no producer ("cannot prove it is
//    reference-free");
//  - a referrer that cannot be read;
//  - a declared uuid no registry record owns;
//  - a declared spelling that names no mount, or names one the file layer cannot
//    read as written (`Mount:/path`);
//  - whatever a producer could not classify (unregistered component class,
//    custom component JSON, schema disagreement).
// ============================================================================

#include "Core/Api.h"
#include "Core/Common/AssetId.h"
#include "Resource/Core/Meta/AssetIndex.h"
#include "Resource/Core/Meta/AssetRegistry.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ya
{

class DerivedCache;

enum class EAssetDependencyDiagnosticCode : uint8_t
{
    MissingProducer,    // no producer for the referrer format: coverage is unproven
    UnreadableReferrer, // the file cannot be read
    MalformedDocument,  // the producer rejected the document, or a ref is unreadable
    ProducerFailed,     // the producer threw on content it could not handle
    UnregisteredSchema, // a class / field named by the file is not registered
    UnclassifiedPayload,// a value serializes itself, so its refs cannot be classified
    UnresolvedReference,// a declared uuid no registry record owns
    KindMismatch,       // a typed field names an asset of another type (contract 6.1)
    MalformedSpelling,  // `Mount:/path`: the runtime reads `Mount:path` and nothing else
    MissingMount,       // a spelling that names no mount: there is no default mount
};

struct AssetDependencyDiagnostic
{
    EAssetDependencyDiagnosticCode code = EAssetDependencyDiagnosticCode::MalformedDocument;
    std::string                    ownerPath; // canonical spelling of the referrer
    std::string                    origin;    // where inside it; empty for whole-file problems
    std::string                    message;
};

struct AssetDependencyOwnerEdges
{
    std::string ownerPath; // canonical spelling of the referrer
    std::string producer;  // matched producer suffix; empty when none ran
    std::size_t edgeCount = 0;        // unique graph edges (AssetIndex is a set)
    std::size_t declarationCount = 0; // declarations before duplicate collapse
};

struct AssetDependencyReport
{
    std::vector<std::string>               owners; // canonical spellings scanned, sorted
    std::vector<AssetDependencyOwnerEdges> ownerEdges; // one entry per scanned owner, sorted
    std::size_t                            edgeCount = 0;
    std::size_t                            declarationCount = 0; // before per-owner dedup
    std::size_t                            sceneScriptDeclarations = 0; // script asset declarations
    std::size_t                            sceneScriptEdges = 0;        // unique script assets
    std::vector<AssetDependencyDiagnostic> diagnostics;

    [[nodiscard]] bool                      clean() const { return diagnostics.empty(); }
    [[nodiscard]] std::size_t               diagnosticCount() const { return diagnostics.size(); }
};

// Scans one nominated referrer file and replaces its forward edges in `index`
// (setDependencies semantics: a rescan never accumulates old edges).
//
// Every problem is a diagnostic; an empty report is the statement "this file
// declares no references and the scan could prove it".
[[nodiscard]] YA_RESOURCE_CORE_API AssetDependencyReport
scanAssetDependencies(const AssetRegistry& registry, AssetIndex& index, const std::string& path);

// The registry-driven scan:
//  - every AssetRegistry record with a source file is an owner (the registry is
//    the identity authority, so its records are the default owner set);
//  - `documentOwners` adds referrers that are not assets yet (scenes, .yaui);
//
// A native document record (identity from its own document head) whose format
// has no producer is a MissingProducer diagnostic: authored documents are the
// one class of file that can always declare references. A source asset without a
// producer (a texture, a model) is not diagnosed; its import inputs are a
// different question and the registry already owns its identity.
[[nodiscard]] YA_RESOURCE_CORE_API AssetDependencyReport
scanRegisteredAssetDependencies(const AssetRegistry&             registry,
                                AssetIndex&                       index,
                                const std::vector<std::string>&   documentOwners = {},
                                const DerivedCache*               derived       = nullptr);

} // namespace ya
