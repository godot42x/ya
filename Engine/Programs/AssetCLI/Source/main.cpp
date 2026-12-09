// ./ya asset: the thin shell over AssetOperations.
//
// Nothing here decides what an edge is, how a spelling resolves, or when a write
// is allowed: those answers live in Resource/Core so the editor gets the same
// ones. This file parses arguments, prints the report, and turns "any error"
// into an exit code a script can gate on.

#include "App/Module/ProjectDescriptor.h"
#include "Core/Reflection/DeferredInitializer.h"
#include "Resource/Core/Tooling/AssetOperations.h"
#include "Resource/Import/AssimpAssetImporter.h"
#include "Resource/Import/GltfAssetImporter.h"

#include <cxxopts.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace
{

const char* severityName(ya::EAssetFindingSeverity severity)
{
    return severity == ya::EAssetFindingSeverity::Error ? "error" : "warning";
}

void printFinding(const ya::FAssetFinding& finding)
{
    std::printf("%s: %s", severityName(finding.severity), finding.code.c_str());
    if (!finding.owner.empty()) {
        std::printf(" %s", finding.owner.c_str());
    }
    if (!finding.origin.empty()) {
        std::printf(" %s", finding.origin.c_str());
    }
    std::printf("\n    %s\n", finding.message.c_str());
}

void printNode(const char* prefix, const ya::FAssetNodeDescription& node)
{
    std::printf("%s%s", prefix, node.nodeKey.c_str());
    if (!node.assetType.empty()) {
        std::printf(" type=%s", node.assetType.c_str());
    }
    if (!node.sourcePath.empty()) {
        std::printf(" %s", node.sourcePath.c_str());
    }
    std::printf("\n");
}

void printNodes(const char* heading, const std::vector<ya::FAssetNodeDescription>& nodes)
{
    std::printf("%s (%zu):\n", heading, nodes.size());
    for (const ya::FAssetNodeDescription& node : nodes) {
        printNode("  ", node);
    }
}

int reportCheck(const ya::FAssetCheckReport& report)
{
    std::printf("check %s\n", report.contentRoot.c_str());
    if (!report.bScanned) {
        std::printf("error: ContentRootMissing %s\n    content root is not a readable directory\n",
                    report.contentRoot.c_str());
        return 1;
    }
    std::printf("assets: %zu project + %zu engine, edges: %zu, declarations: %zu\n", report.projectAssetCount, report.engineAssetCount, report.edgeCount, report.declarationCount);
    std::printf("scene script refs: %zu declarations, %zu unique edges\n", report.sceneScriptDeclarations, report.sceneScriptEdges);
    for (const std::string& root : report.roots) {
        const auto entry = std::find_if(
            report.edgesByRoot.begin(), report.edgesByRoot.end(),
            [&root](const std::pair<std::string, std::size_t>& candidate) { return candidate.first == root; });
        const std::size_t edges = entry == report.edgesByRoot.end() ? 0 : entry->second;
        std::printf("root: %s edges: %zu\n", root.c_str(), edges);
    }
    for (const auto& [producer, edges] : report.edgesByProducer) {
        std::printf("producer: %s edges: %zu\n", producer.c_str(), edges);
    }
    for (const ya::FAssetFinding& finding : report.findings) {
        printFinding(finding);
    }
    std::printf("summary: %zu error(s), %zu warning(s)\n", report.errorCount(), report.warningCount());
    return report.errorCount() == 0 ? 0 : 1;
}

int reportWhere(const ya::FAssetWhereReport& report, const std::string& query)
{
    for (const ya::FAssetFinding& finding : report.findings) {
        printFinding(finding);
    }
    if (!report.bFound) {
        if (report.findings.empty()) {
            std::printf("not found: %s\n", query.c_str());
        }
        return 2;
    }
    printNode("node: ", report.subject);
    std::printf("  label: %s\n", report.subject.label.c_str());
    std::printf("  source: %s\n",
                report.subject.sourcePath.empty() ? "(none)" : report.subject.sourcePath.c_str());
    std::printf("  owns edges: %s\n", report.subject.bOwnsEdges ? "yes" : "no");
    printNodes("forward", report.forward);
    printNodes("referencers", report.referencers);
    return 0;
}

std::size_t countWriteErrors(const ya::FAssetWriteReport& report)
{
    std::size_t errors = 0;
    for (const ya::FAssetFinding& finding : report.findings) {
        if (finding.severity == ya::EAssetFindingSeverity::Error) {
            ++errors;
        }
    }
    return errors;
}

void printWriteNodes(const char* heading, const std::vector<ya::FAssetNodeDescription>& nodes)
{
    std::printf("%s (%zu):\n", heading, nodes.size());
    for (const ya::FAssetNodeDescription& node : nodes) {
        printNode("  ", node);
    }
}

int reportWrite(const ya::FAssetWriteReport& report, const char* command)
{
    if (std::string_view(command) == "mv") {
        std::printf("%s %s -> %s\n", command, report.sourceSpelling.c_str(), report.targetSpelling.c_str());
    }
    else {
        std::printf("%s %s\n", command, report.sourceSpelling.c_str());
    }
    if (!report.refusal.empty()) {
        std::printf("refused: %s\n", report.refusal.c_str());
    }
    for (const std::string& step : report.steps) {
        std::printf("step: %s\n", step.c_str());
    }
    printWriteNodes("referencers", report.referencers);
    printWriteNodes("path referencers", report.pathReferencers);
    for (const ya::FAssetFinding& finding : report.findings) {
        printFinding(finding);
    }
    const std::size_t errors = countWriteErrors(report);
    std::printf("summary: %zu error(s), %zu warning(s), applied=%s, dry-run=%s\n",
                errors,
                report.findings.size() - errors,
                report.bApplied ? "yes" : "no",
                report.bDryRun ? "yes" : "no");
    if (report.bRefused || report.bContentRootInUse || errors != 0) {
        return 1;
    }
    return 0;
}


int reportImport(const ya::FAssetImportReport& report)
{
    if (!report.contentRoot.empty()) {
        std::printf("import %s\n", report.contentRoot.c_str());
    }
    for (const ya::FAssetFinding& finding : report.findings) {
        printFinding(finding);
    }
    std::printf("summary: imported %zu, up-to-date %zu, skipped %zu, failed %zu\n",
                report.imported, report.upToDate, report.skipped, report.failed);
    return report.failed == 0 ? 0 : 1;
}

int reportSettings(const ya::FAssetSettingsReport& report)
{
    if (!report.sourceSpelling.empty()) {
        std::printf("settings %s\n", report.sourceSpelling.c_str());
    }
    if (!report.importer.empty()) {
        std::printf("importer: %s\n", report.importer.c_str());
    }
    if (report.bExternal) {
        std::printf("external: yes\n");
    }
    for (const ya::FAssetFinding& finding : report.findings) {
        printFinding(finding);
    }
    if (!report.sourcePath.empty() && !report.settings.empty()) {
        std::printf("%s\n", report.settings.dump(2).c_str());
    }
    if (report.bChanged) {
        std::printf("dirty: settings changed; run ya asset import %s\n", report.sourceSpelling.c_str());
    }
    else if (report.sourcePath.empty() == false && report.findings.empty()) {
        std::printf("settings current (run ya asset import to refresh Derived)\n");
    }
    const bool hasError =
        std::any_of(report.findings.begin(), report.findings.end(),
                    [](const ya::FAssetFinding& finding)
                    {
                        return finding.severity == ya::EAssetFindingSeverity::Error;
                    });
    return hasError ? 1 : 0;
}

int reportInspect(const ya::FAssetInspectReport& report)
{
    for (const ya::FAssetFinding& finding : report.findings) {
        printFinding(finding);
    }
    if (!report.bFound) {
        return 2;
    }
    std::printf("asset %s\n", report.spelling.c_str());
    std::printf("  type: %s",
                report.typeName.empty() ? "(unregistered)" : report.typeName.c_str());
    if (!report.displayName.empty() && report.displayName != report.typeName) {
        std::printf(" (%s)", report.displayName.c_str());
    }
    if (!report.packing.empty()) {
        std::printf(" packing=%s", report.packing.c_str());
    }
    std::printf("\n");
    std::printf("  source: %s\n", report.sourcePath.c_str());
    std::printf("  size: %llu bytes\n", static_cast<unsigned long long>(report.sizeBytes));
    if (!report.sidecarType.empty() && report.sidecarType != report.typeName) {
        std::printf("  sidecar type: %s\n", report.sidecarType.c_str());
    }
    if (!report.uuid.empty()) {
        std::printf("  uuid: %s\n", report.uuid.c_str());
    }
    if (!report.importer.empty()) {
        std::printf("  importer: %s\n", report.importer.c_str());
    }
    std::printf("  sidecar: %s\n", report.sidecarPath.empty() ? "(none)" : report.sidecarPath.c_str());
    std::printf("  settings: %s\n", report.settings.dump().c_str());
    std::printf("  subassets (%zu):\n", report.subassets.size());
    for (const ya::FAssetInspectSubasset& sub : report.subassets) {
        std::printf("    %s = %s\n", sub.label.c_str(), sub.uuid.c_str());
    }
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    // The CLI links the engine but does not run AppKernel, so the reflected
    // AssetRef descriptors are still queued. Execute them before discovery or
    // ensureSidecarFor cannot map a suffix to its type.
    ya::reflection::DeferredInitializerQueue::instance().executeAll();
    cxxopts::Options options("ya asset", "Inspect and check project assets.");
    options.add_options()("content-root",
                          "Content root that declared spellings resolve against",
                          cxxopts::value<std::string>())
        ("project", "Project descriptor whose contentDir names the root", cxxopts::value<std::string>())
        ("project-root", "Project root for deps (Content/ is derived from it)", cxxopts::value<std::string>())
        ("workspace-root", "Checkout root used for workspacePath in deps", cxxopts::value<std::string>())
        ("root", "Extra deps closure root (repeatable)", cxxopts::value<std::vector<std::string>>())
        ("json", "Write deps/types output here instead of stdout", cxxopts::value<std::string>())
        ("engine-root", "Engine directory engine assets resolve through", cxxopts::value<std::string>())
        ("apply", "mv: write the move instead of printing the plan")
        ("force", "rm/import: force even when the result is current")
        ("all", "import: import every registered importable source under the root")
        ("derived-root", "Derived cache root (defaults to ./Derived)", cxxopts::value<std::string>())
        ("set", "settings: JSON object of import settings to merge", cxxopts::value<std::string>())
        ("command", "where | inspect | check | mv | rm | import | relink | extract | settings | deps | types", cxxopts::value<std::string>())
        ("args", "subcommand arguments", cxxopts::value<std::vector<std::string>>())("h,help", "print this help");
    options.parse_positional({"command", "args"});
    options.positional_help("<where|check|mv|rm|import|relink|extract|settings|deps|types> [arguments]");

    cxxopts::ParseResult parsed;
    try {
        parsed = options.parse(argc, argv);
    }
    catch (const std::exception& error) {
        std::printf("ya asset: %s\n", error.what());
        std::printf("%s", options.help().c_str());
        return 2;
    }
    if (parsed.count("help") != 0 || parsed.count("command") == 0) {
        std::printf("%s", options.help().c_str());
        return parsed.count("help") != 0 ? 0 : 2;
    }

    const std::string command = parsed["command"].as<std::string>();
    const std::vector<std::string> operands =
        parsed.count("args") != 0 ? parsed["args"].as<std::vector<std::string>>() : std::vector<std::string>{};

    ya::AssetOperations::FOptions operationOptions;
    if (parsed.count("project") != 0) {
        const ya::FProjectDescriptor descriptor =
            ya::FProjectDescriptor::load(parsed["project"].as<std::string>());
        operationOptions.contentRoot = descriptor.contentDir.string();
        operationOptions.projectRoot = descriptor.sourcePath.parent_path().string();
        operationOptions.projectFile = descriptor.sourcePath.string();
    }
    else if (parsed.count("content-root") != 0) {
        operationOptions.contentRoot = parsed["content-root"].as<std::string>();
        operationOptions.projectRoot = operationOptions.contentRoot;
    }
    if (parsed.count("engine-root") != 0) {
        operationOptions.engineRoot = parsed["engine-root"].as<std::string>();
    }
    if (parsed.count("derived-root") != 0) {
        operationOptions.derivedRoot = parsed["derived-root"].as<std::string>();
    }
    if (parsed.count("workspace-root") != 0) {
        operationOptions.workspaceRoot = parsed["workspace-root"].as<std::string>();
    }
    if (parsed.count("root") != 0) {
        operationOptions.extraRoots = parsed["root"].as<std::vector<std::string>>();
    }
    if (parsed.count("project-root") != 0) {
        operationOptions.projectRoot = parsed["project-root"].as<std::string>();
        if (operationOptions.contentRoot.empty()) {
            operationOptions.contentRoot = (std::filesystem::path(operationOptions.projectRoot) / "Content").string();
        }
    }
    if (parsed.count("project") != 0) {
        // Keep the descriptor's default scene available to deps roots.
        const ya::FProjectDescriptor descriptor =
            ya::FProjectDescriptor::load(parsed["project"].as<std::string>());
        if (descriptor.defaultScene.has_value()) {
            operationOptions.defaultScene = descriptor.resolvePath(*descriptor.defaultScene).string();
        }
    }

    auto writeDocument = [&](const nlohmann::ordered_json& document) -> int {
        const std::string text = document.dump(2) + "\n";
        if (parsed.count("json") != 0 && !parsed["json"].as<std::string>().empty()) {
            std::ofstream output(parsed["json"].as<std::string>());
            if (!output) {
                std::printf("ya asset: cannot write '%s'\n", parsed["json"].as<std::string>().c_str());
                return 1;
            }
            output << text;
            return 0;
        }
        std::fputs(text.c_str(), stdout);
        return 0;
    };

    if (command == "types") {
        const ya::FAssetTypeReport types = ya::AssetOperations(operationOptions).assetTypes();
        nlohmann::ordered_json document;
        document["schema"] = 1;
        document["types"] = nlohmann::ordered_json::array();
        for (const ya::FAssetTypePacking& type : types.types) {
            nlohmann::ordered_json entry;
            entry["name"] = type.name;
            for (const ya::FAssetTypePackingSuffix& suffix : type.suffixes) {
                entry["suffixes"].push_back({{"suffix", suffix.suffix}, {"packing", suffix.packing}});
            }
            document["types"].push_back(std::move(entry));
        }
        return writeDocument(document);
    }
    if (command == "deps") {
        const ya::FAssetDepsReport deps = ya::AssetOperations(operationOptions).dependencies();
        nlohmann::ordered_json document;
        document["schema"] = 2;
        document["projectRoot"] = deps.projectRoot;
        document["engineRoot"] = deps.engineRoot;
        document["contentRoot"] = deps.contentRoot;
        document["roots"] = nlohmann::ordered_json::array();
        document["assets"] = nlohmann::ordered_json::array();
        document["files"] = nlohmann::ordered_json::array();
        document["missing"] = nlohmann::ordered_json::array();
        document["diagnostics"] = nlohmann::ordered_json::array();
        for (const ya::FAssetDepsRoot& root : deps.roots) {
            document["roots"].push_back({{"path", root.path}, {"sourcePath", root.sourcePath},
                                         {"workspacePath", root.workspacePath}});
        }
        for (const ya::FAssetDepsAsset& asset : deps.assets) {
            document["assets"].push_back({{"uuid", asset.uuid}, {"kind", asset.kind}, {"format", asset.format},
                                          {"sourcePath", asset.sourcePath}, {"productPath", asset.productPath},
                                          {"entry", asset.entry},
                                          {"canonicalSpelling", asset.canonicalSpelling},
                                          {"workspacePath", asset.workspacePath}});
        }
        for (const ya::FAssetDepsFile& file : deps.files) {
            document["files"].push_back({{"path", file.path}, {"sourcePath", file.sourcePath},
                                         {"workspacePath", file.workspacePath}});
        }
        for (const std::string& missing : deps.missing) document["missing"].push_back(missing);
        for (const ya::FAssetFinding& finding : deps.diagnostics) {
            document["diagnostics"].push_back({
                {"severity", finding.severity == ya::EAssetFindingSeverity::Error ? "error" : "warning"},
                {"code", finding.code}, {"owner", finding.owner}, {"origin", finding.origin},
                {"message", finding.message}});
        }
        document["closure"] = {{"assets", nlohmann::ordered_json::array()},
                               {"files", nlohmann::ordered_json::array()}};
        for (const ya::FAssetDepsAsset& asset : deps.assets) document["closure"]["assets"].push_back(asset.uuid);
        for (const ya::FAssetDepsFile& file : deps.files) document["closure"]["files"].push_back(file.path);
        const int written = writeDocument(document);
        if (written != 0) return written;
        std::fprintf(stderr, "ya-asset deps: %zu root(s), %zu asset(s), %zu file(s), %zu missing, %zu diagnostic(s)\n",
                     deps.rootCount, deps.assets.size(), deps.files.size(), deps.missing.size(),
                     deps.diagnostics.size());
        return deps.hasErrors() ? 3 : 0;
    }

    if (operationOptions.contentRoot.empty()) {
        std::printf("ya asset: --project or --content-root is required\n");
        return 2;
    }
    // The CLI is the headless import entry: without this the generic Model
    // importer wins and no subasset products are produced.
    ya::registerGltfAssetImporter();
    ya::registerAssimpAssetImporter();

    ya::AssetOperations operations(std::move(operationOptions));

    if (command == "inspect") {
        if (operands.size() != 1) {
            std::printf("usage: ya asset inspect <path|spelling> [--content-root DIR]\n");
            return 2;
        }
        return reportInspect(operations.inspectAsset(operands[0]));
    }
    if (command == "check") {
        return reportCheck(operations.check());
    }
    if (command == "import") {
        if (parsed.count("all") != 0) {
            return reportImport(operations.importAll(parsed.count("force") != 0));
        }
        if (operands.size() != 1) {
            std::printf("usage: ya asset import <spelling> | --all [--force]\n");
            return 2;
        }
        return reportImport(operations.importAsset(operands[0], parsed.count("force") != 0));
    }
    if (command == "settings") {
        if (operands.size() != 1) {
            std::printf("usage: ya asset settings <spelling> [--set '<json-object>'] [--apply]\n");
            return 2;
        }
        if (parsed.count("set") == 0) {
            return reportSettings(operations.importSettings(operands[0]));
        }

        nlohmann::json overrides;
        try {
            overrides = nlohmann::json::parse(parsed["set"].as<std::string>());
        }
        catch (const std::exception& error) {
            std::printf("ya asset settings: --set is not valid JSON: %s\n", error.what());
            return 2;
        }
        if (!overrides.is_object()) {
            std::printf("ya asset settings: --set must be a JSON object\n");
            return 2;
        }
        const ya::FAssetSettingsReport report = operations.updateImportSettings(operands[0], overrides);
        const int                     result = reportSettings(report);
        if (result != 0 || parsed.count("apply") == 0) {
            return result;
        }
        return reportImport(operations.importAsset(operands[0], false));
    }
    if (command == "where") {
        if (operands.size() != 1) {
            std::printf("usage: ya asset where <uuid|path> [--content-root DIR]\n");
            return 2;
        }
        return reportWhere(operations.where(operands[0]), operands[0]);
    }
    if (command == "mv") {
        if (operands.size() != 2) {
            std::printf("usage: ya asset mv <source-spelling> <target-spelling> [--apply]\n");
            return 2;
        }
        return reportWrite(operations.move(operands[0], operands[1], parsed.count("apply") != 0), "mv");
    }
    if (command == "relink") {
        if (operands.size() != 3) {
            std::printf("usage: ya asset relink <source> <old-label> <new-label>\n");
            return 2;
        }
        return reportWrite(operations.relink(operands[0], operands[1], operands[2]), "relink");
    }
    if (command == "extract") {
        if (operands.size() != 3) {
            std::printf("usage: ya asset extract <source> <Material/name> <target>\n");
            return 2;
        }
        return reportWrite(operations.extract(operands[0], operands[1], operands[2]), "extract");
    }
    if (command == "rm") {
        if (operands.size() != 1) {
            std::printf("usage: ya asset rm <spelling> [--force]\n");
            return 2;
        }
        return reportWrite(operations.remove(operands[0], parsed.count("force") != 0), "rm");
    }
    std::printf("ya asset: unknown command '%s'%s", command.c_str(), "\n");
    std::printf("%s", options.help().c_str());
    return 2;
}
