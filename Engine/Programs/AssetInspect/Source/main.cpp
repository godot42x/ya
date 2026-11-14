// ./ya asset: the thin shell over AssetOperations.
//
// Nothing here decides what an edge is, how a spelling resolves, or when a write
// is allowed: those answers live in Resource/Core so the editor gets the same
// ones. This file parses arguments, prints the report, and turns "any error"
// into an exit code a script can gate on.

#include "App/Module/ProjectDescriptor.h"
#include "Resource/Core/Tooling/AssetOperations.h"

#include <cxxopts.hpp>

#include <algorithm>
#include <cstdio>
#include <string>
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

} // namespace

int main(int argc, char** argv)
{
    cxxopts::Options options("ya asset", "Inspect and check project assets.");
    options.add_options()("content-root",
                          "Content root that declared spellings resolve against",
                          cxxopts::value<std::string>())
        ("project", "Project descriptor whose contentDir names the root", cxxopts::value<std::string>())
        ("engine-root", "Engine directory engine assets resolve through", cxxopts::value<std::string>())
        ("command", "where | check", cxxopts::value<std::string>())
        ("args", "subcommand arguments", cxxopts::value<std::vector<std::string>>())("h,help", "print this help");
    options.parse_positional({"command", "args"});
    options.positional_help("<where|check> [arguments]");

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

    ya::AssetOperations::FOptions operationOptions;
    if (parsed.count("project") != 0) {
        const ya::FProjectDescriptor descriptor =
            ya::FProjectDescriptor::load(parsed["project"].as<std::string>());
        operationOptions.contentRoot = descriptor.contentDir.string();
        operationOptions.projectRoot = descriptor.sourcePath.parent_path().string();
    }
    else if (parsed.count("content-root") != 0) {
        operationOptions.contentRoot = parsed["content-root"].as<std::string>();
        operationOptions.projectRoot = operationOptions.contentRoot;
    }
    if (operationOptions.contentRoot.empty()) {
        std::printf("ya asset: --project or --content-root is required\n");
        return 2;
    }
    if (parsed.count("engine-root") != 0) {
        operationOptions.engineRoot = parsed["engine-root"].as<std::string>();
    }
    ya::AssetOperations operations(std::move(operationOptions));

    const std::string command = parsed["command"].as<std::string>();
    const std::vector<std::string> operands =
        parsed.count("args") != 0 ? parsed["args"].as<std::vector<std::string>>() : std::vector<std::string>{};

    if (command == "check") {
        return reportCheck(operations.check());
    }
    if (command == "where") {
        if (operands.size() != 1) {
            std::printf("usage: ya asset where <uuid|path> [--content-root DIR]\n");
            return 2;
        }
        return reportWhere(operations.where(operands[0]), operands[0]);
    }
    std::printf("ya asset: unknown command '%s'%s", command.c_str(), "\n");
    std::printf("%s", options.help().c_str());
    return 2;
}
