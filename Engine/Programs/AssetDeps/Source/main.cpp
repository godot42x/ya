// ya-deps: the offline, deterministic closure the packer consumes.
//
// It does not implement a scanner: every edge comes from Resource/Core's
// AssetRegistry + AssetDependencyScan, and every root is a project-authoring
// fact (default scene, project scenes, script directories). The packer reads
// this document and copies bytes; it never re-derives the graph.

#include "App/Module/ProjectDescriptor.h"
#include "Core/Common/AssetDependencyProducer.h"
#include "Core/Common/AssetRef.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Reflection/DeferredInitializer.h"
#include "Core/System/VirtualFileSystem.h"
#include "Resource/Core/Meta/AssetDependencyScan.h"
#include "Resource/Core/Meta/AssetIndex.h"
#include "Resource/Core/Meta/AssetRegistry.h"
#include "Resource/Core/Tooling/AssetOperations.h"

#include <cxxopts.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace
{
namespace fs = std::filesystem;

struct Arguments
{
    fs::path                       projectFile;
    fs::path                       projectRoot;
    fs::path                       engineRoot;
    fs::path                       workspaceRoot;
    std::string                    jsonPath;
    std::vector<std::string>       roots;
    bool                           bAssetTypes = false;
};

const char* packingName(const ya::AssetTypeDesc& desc)
{
    // P2 has no Derived decoder yet. Model/Mesh are source formats whose nested
    // edges (OBJ MTL/textures, GLTF URI images) the offline graph cannot prove;
    // the packer refuses them by name as NeedsProducer. Every other registered
    // source/document type ships as its source/native-v1 file.
    if (desc.name == "Model" || desc.name == "Mesh") {
        return "needs_producer";
    }
    return "shippable";
}

int printAssetTypes(const std::string& jsonPath)
{
    nlohmann::ordered_json document;
    document["schema"] = 1;
    for (const ya::AssetTypeDesc& desc : ya::AssetTypeRegistry::get().types()) {
        nlohmann::ordered_json type;
        type["name"] = desc.name;
        for (const std::string& extension : desc.extensions) {
            type["suffixes"].push_back({{"suffix", extension}, {"packing", packingName(desc)}});
        }
        document["types"].push_back(std::move(type));
    }
    const std::string text = document.dump(2) + "\n";
    if (jsonPath.empty()) {
        std::cout << text;
        return 0;
    }
    std::ofstream output(jsonPath);
    if (!output) {
        std::cerr << "ya-deps: cannot write '" << jsonPath << "'\n";
        return 1;
    }
    output << text;
    return 0;
}

bool hasProducer(const fs::path& path)
{
    return ya::hasAssetDependencyProducer(path.filename().string());
}

std::string workspacePath(const fs::path& path, const fs::path& workspaceRoot)
{
    if (workspaceRoot.empty()) {
        return path.generic_string();
    }
    std::error_code ec;
    const fs::path relative = fs::relative(path, workspaceRoot, ec);
    if (ec || relative.empty() || relative.begin()->string() == "..") {
        return path.generic_string();
    }
    return relative.generic_string();
}

const char* severityOf(ya::EAssetDependencyDiagnosticCode code)
{
    switch (code) {
        case ya::EAssetDependencyDiagnosticCode::MissingProducer:
        case ya::EAssetDependencyDiagnosticCode::UnreadableReferrer:
        case ya::EAssetDependencyDiagnosticCode::ProducerFailed:
        case ya::EAssetDependencyDiagnosticCode::UnregisteredSchema:
        case ya::EAssetDependencyDiagnosticCode::UnclassifiedPayload:
            return "warning";
        case ya::EAssetDependencyDiagnosticCode::MalformedDocument:
        case ya::EAssetDependencyDiagnosticCode::UnresolvedReference:
        case ya::EAssetDependencyDiagnosticCode::KindMismatch:
        case ya::EAssetDependencyDiagnosticCode::MalformedSpelling:
        case ya::EAssetDependencyDiagnosticCode::MissingMount:
            return "error";
    }
    return "error";
}

bool hasOnly(const nlohmann::json& object, std::initializer_list<std::string_view> fields)
{
    for (auto it = object.begin(); it != object.end(); ++it) {
        bool known = false;
        for (std::string_view field : fields) {
            if (it.key() == field) {
                known = true;
                break;
            }
        }
        if (!known) {
            return false;
        }
    }
    return true;
}

bool isDiagnosticError(const nlohmann::json& diagnostic)
{
    return diagnostic.value("severity", "error") == "error";
}

} // namespace

int main(int argc, char** argv)
{
    cxxopts::Options options("ya-deps", "Deterministic asset closure for the packer.");
    options.add_options()
        ("project", "Project descriptor (.yaproject)", cxxopts::value<std::string>())
        ("project-root", "Directory that holds Content/", cxxopts::value<std::string>())
        ("engine-root", "Engine directory", cxxopts::value<std::string>())
        ("workspace-root", "Checkout root used for workspacePath", cxxopts::value<std::string>())
        ("root", "Extra closure root (repeatable)", cxxopts::value<std::vector<std::string>>())
        ("json", "Write the graph here", cxxopts::value<std::string>())
        ("asset-types", "Print the asset type packing policy", cxxopts::value<bool>()->default_value("false"))
        ("h,help", "Print usage");
    options.parse_positional({});

    Arguments arguments;
    try {
        const cxxopts::ParseResult parsed = options.parse(argc, argv);
        if (parsed.count("help") != 0) {
            std::cout << options.help() << '\n';
            return 0;
        }
        arguments.bAssetTypes = parsed["asset-types"].as<bool>();
        if (parsed.count("project") != 0) {
            arguments.projectFile = parsed["project"].as<std::string>();
        }
        if (parsed.count("project-root") != 0) {
            arguments.projectRoot = parsed["project-root"].as<std::string>();
        }
        if (parsed.count("engine-root") != 0) {
            arguments.engineRoot = parsed["engine-root"].as<std::string>();
        }
        if (parsed.count("workspace-root") != 0) {
            arguments.workspaceRoot = parsed["workspace-root"].as<std::string>();
        }
        if (parsed.count("json") != 0) {
            arguments.jsonPath = parsed["json"].as<std::string>();
        }
        if (parsed.count("root") != 0) {
            arguments.roots = parsed["root"].as<std::vector<std::string>>();
        }
    }
    catch (const std::exception& error) {
        std::cerr << "ya-deps: " << error.what() << '\n';
        return 64;
    }

    ya::reflection::DeferredInitializerQueue::instance().executeAll();
    if (arguments.bAssetTypes) {
        return printAssetTypes(arguments.jsonPath);
    }

    ya::FProjectDescriptor descriptor;
    if (!arguments.projectFile.empty()) {
        try {
            descriptor = ya::FProjectDescriptor::load(arguments.projectFile);
        }
        catch (const std::exception& error) {
            std::cerr << "ya-deps: " << error.what() << '\n';
            return 2;
        }
        arguments.projectRoot = descriptor.sourcePath.parent_path();
    }
    if (arguments.projectRoot.empty()) {
        std::cerr << "ya-deps: --project or --project-root is required\n";
        return 64;
    }
    const fs::path projectRoot = fs::absolute(arguments.projectRoot).lexically_normal();
    const fs::path contentRoot = !descriptor.contentDir.empty() ? descriptor.contentDir : projectRoot / "Content";
    const fs::path engineRoot  = arguments.engineRoot.empty() ? fs::path{} : fs::absolute(arguments.engineRoot).lexically_normal();
    const fs::path workspaceRoot = arguments.workspaceRoot.empty() ? fs::current_path().lexically_normal()
                                                                    : fs::absolute(arguments.workspaceRoot).lexically_normal();

    ya::AssetOperations::FOptions operationOptions;
    operationOptions.projectRoot = projectRoot.string();
    operationOptions.projectFile = arguments.projectFile;
    operationOptions.contentRoot = contentRoot.string();
    operationOptions.engineRoot  = engineRoot.string();
    ya::AssetOperations operations(operationOptions);
    const ya::FAssetCheckReport check = operations.check();

    nlohmann::ordered_json diagnostics = nlohmann::ordered_json::array();
    for (const ya::FAssetFinding& finding : check.findings) {
        diagnostics.push_back({
            {"severity", finding.severity == ya::EAssetFindingSeverity::Error ? "error" : "warning"},
            {"code", finding.code},
            {"owner", finding.owner},
            {"origin", finding.origin},
            {"message", finding.message},
        });
    }

    VirtualFileSystem vfs;
    ya::mountProjectMounts(vfs, projectRoot, contentRoot, engineRoot);
    ya::AssetRegistry registry;
    registry.setMountTable(&vfs);
    if (!registry.scanProject(vfs)) {
        std::cerr << "ya-deps: cannot scan project content\n";
        return 3;
    }
    ya::AssetIndex index;

    std::vector<std::string> documentOwners;
    std::error_code          walkError;
    for (fs::recursive_directory_iterator it(contentRoot, fs::directory_options::skip_permission_denied, walkError), end;
         it != end; it.increment(walkError)) {
        if (walkError) {
            walkError.clear();
            continue;
        }
        if (it->is_regular_file(walkError) && !walkError && hasProducer(it->path())) {
            documentOwners.push_back(it->path().lexically_normal().string());
        }
    }
    const ya::AssetDependencyReport dependencyReport = ya::scanRegisteredAssetDependencies(registry, index, documentOwners);
    for (const ya::AssetDependencyDiagnostic& diagnostic : dependencyReport.diagnostics) {
        diagnostics.push_back({
            {"severity", severityOf(diagnostic.code)},
            {"code", "DependencyDiagnostic"},
            {"owner", diagnostic.ownerPath},
            {"origin", diagnostic.origin},
            {"message", diagnostic.message},
        });
    }

    auto rootNode = [&](const fs::path& path) -> std::optional<ya::AssetNodeKey> {
        const std::string normalized = path.lexically_normal().string();
        if (const auto id = registry.uuidForPath(normalized)) {
            return ya::AssetNodeKey::ofAsset(*id);
        }
        const std::string spelling = registry.canonicalSpellingForPath(normalized);
        if (spelling.empty()) {
            return std::nullopt;
        }
        return ya::AssetNodeKey::ofPath(spelling);
    };

    std::set<std::string>          rootSeen;
    std::vector<ya::AssetNodeKey>  rootNodes;
    std::vector<nlohmann::json>    rootEntries;
    auto addRoot = [&](const fs::path& path) {
        const fs::path normalized = path.lexically_normal();
        if (rootSeen.insert(normalized.string()).second) {
            if (const auto node = rootNode(normalized)) {
                rootNodes.push_back(*node);
                rootEntries.push_back({
                    {"path", node->isAsset() ? std::string{} : node->path()},
                    {"sourcePath", normalized.string()},
                    {"workspacePath", workspacePath(normalized, workspaceRoot)},
                });
            }
        }
    };

    if (descriptor.defaultScene) {
        addRoot(descriptor.resolvePath(*descriptor.defaultScene));
    }
    std::error_code sceneError;
    for (fs::recursive_directory_iterator it(contentRoot, fs::directory_options::skip_permission_denied, sceneError), end;
         it != end; it.increment(sceneError)) {
        if (sceneError) {
            sceneError.clear();
            continue;
        }
        if (!it->is_regular_file(sceneError) || sceneError) {
            continue;
        }
        const std::string name = it->path().filename().string();
        const std::string relative = it->path().lexically_relative(contentRoot).generic_string();
        const bool        scriptRoot = relative.starts_with("Scripts/") || relative.starts_with("UI/");
        if (name.ends_with(".scene.json") || (name.ends_with(".lua") && scriptRoot)) {
            addRoot(it->path());
        }
    }
    for (const std::string& extra : arguments.roots) {
        fs::path path = extra;
        if (extra.find("://") != std::string::npos) {
            path = vfs.translatePath(extra);
        }
        else if (!path.is_absolute()) {
            path = projectRoot / path;
        }
        if (!path.empty()) {
            addRoot(path);
        }
    }

    const std::vector<ya::AssetNodeKey> closure = index.closureOf(rootNodes);
    nlohmann::ordered_json assets = nlohmann::ordered_json::array();
    nlohmann::ordered_json files = nlohmann::ordered_json::array();
    nlohmann::ordered_json missing = nlohmann::ordered_json::array();
    std::set<ya::AssetNodeKey> emitted;
    for (const ya::AssetNodeKey& node : closure) {
        if (!emitted.insert(node).second) {
            continue;
        }
        if (node.isAsset()) {
            const ya::AssetRecord* record = registry.findByUuid(node.assetId());
            if (record == nullptr) {
                missing.push_back("asset:" + node.assetId().toString());
                continue;
            }
            const std::string canonical = registry.canonicalSpellingForPath(record->sourcePath);
            std::error_code ec;
            const bool exists = !record->sourcePath.empty() && fs::is_regular_file(record->sourcePath, ec);
            if (!exists) {
                missing.push_back(record->sourcePath.empty() ? canonical : record->sourcePath);
            }
            assets.push_back({
                {"uuid", record->uuid.toString()},
                {"kind", record->type},
                {"format", record->hasSidecar ? "source-v1" : "native-v1"},
                {"sourcePath", record->sourcePath},
                {"canonicalSpelling", canonical},
                {"workspacePath", workspacePath(record->sourcePath, workspaceRoot)},
            });
        }
        else {
            const std::string path = node.path();
            const fs::path translated = vfs.translatePath(path);
            const bool exists = !translated.empty() && fs::is_regular_file(translated);
            if (!exists) {
                missing.push_back(path);
            }
            files.push_back({
                {"path", path},
                {"sourcePath", translated.string()},
                {"workspacePath", workspacePath(translated, workspaceRoot)},
            });
        }
    }

    bool errors = false;
    for (const auto& diagnostic : diagnostics) {
        if (isDiagnosticError(diagnostic)) {
            errors = true;
        }
    }
    nlohmann::ordered_json document;
    document["schema"] = 2;
    document["projectRoot"] = projectRoot.string();
    document["engineRoot"] = engineRoot.string();
    document["contentRoot"] = contentRoot.string();
    document["roots"] = rootEntries;
    document["assets"] = assets;
    document["files"] = files;
    document["missing"] = missing;
    document["diagnostics"] = diagnostics;
    document["closure"] = {
        {"assets", nlohmann::ordered_json::array()},
        {"files", nlohmann::ordered_json::array()},
    };
    for (const auto& asset : assets) {
        document["closure"]["assets"].push_back(asset["uuid"]);
    }
    for (const auto& file : files) {
        document["closure"]["files"].push_back(file["path"]);
    }

    const std::string text = document.dump(2) + "\n";
    if (!arguments.jsonPath.empty()) {
        std::ofstream output(arguments.jsonPath);
        if (!output) {
            std::cerr << "ya-deps: cannot write '" << arguments.jsonPath << "'\n";
            return 1;
        }
        output << text;
    }
    else {
        std::cout << text;
    }
    std::fprintf(stderr, "ya-deps: %zu root(s), %zu asset(s), %zu file(s), %zu missing, %zu diagnostic(s)\n",
                 rootNodes.size(), assets.size(), files.size(), missing.size(), diagnostics.size());
    return errors || !missing.empty() ? 3 : 0;
}
