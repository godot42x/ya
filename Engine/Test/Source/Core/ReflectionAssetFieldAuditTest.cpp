// Every tracked scene / UI / tileset document must load without the reflection serializer reporting a property it
// does not know.
//
// Why this is a gate and not a code review: when a field leaves a component, the asset that still carries it keeps
// loading. The loader warns once, drops the value, and the authoring intent is gone with no test red anywhere. Only
// the documents a resave baseline tracks were ever loaded in a test, so the rest of Example/ rotted unseen -- that is
// how Dialogue.yaui.json carried three dead UIImage fields.
//
// The finding is the loader's own words, not a second schema here: the audit installs a formatter that records what
// ReflectionSerializer logs (and swallows it, because every document repeating the same warning is noise), so the
// message text and the count come from the code that actually reads the file. Re-deriving which fields a type has
// would be a schema that drifts from the reflection one.
//
// YA_ASSET_AUDIT_ROOT points the audit at a tree other than this checkout and YA_ASSET_AUDIT_MANIFEST at an explicit
// document list; the gate uses both to drive --self-test through a scratch document.
//
// Run: ya-testing --gtest_filter=ReflectionAssetFieldAudit.*

#include "Core/Common/Tileset.h"
#include "Core/Log.h"
#include "Core/Reflection/DeferredInitializer.h"
#include "Core/System/VirtualFileSystem.h"
#include "GUI/Widgets/UIDocument.h"
#include "Scene/Serialization/SceneSerializer.h"
#include "AssetRefTestResolver.h"
#include "TestSource.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace ya
{
namespace
{

constexpr std::string_view kSceneSuffix   = ".scene.json";
constexpr std::string_view kUiSuffix      = ".yaui.json";
constexpr std::string_view kTilesetSuffix = ".yatileset.json";

/// The roots the gate covers. A document outside them is not tracked content.
constexpr const char* kAuditRoots[] = {"Example", "Engine/Content"};

bool endsWith(std::string_view text, std::string_view suffix)
{
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

[[nodiscard]] std::string readText(const std::filesystem::path& path)
{
    std::ifstream in(path);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/// "ReflectionSerializer: Property '<type>.<field>' not found" -- the one message this audit counts. Matching on the
/// loader's text (instead of re-walking the JSON against a property table) keeps the answer authoritative: whatever
/// the loader accepts, the audit accepts.
[[nodiscard]] bool isUnknownProperty(std::string_view message)
{
    return message.find("Property '") != std::string_view::npos && message.find("' not found") != std::string_view::npos;
}

/// Records unknown-property warnings for the lifetime of the object and keeps every other log line going to the
/// formatter that was installed before it.
class WarningCapture
{
  public:
    explicit WarningCapture(std::vector<std::string>& sink)
        : _sink(&sink)
    {
        auto& logger = Logger::core();
        _previous    = logger.formatter;
        logger.setFormatter(
            [this](const logcc::Config& config, std::string& output, logcc::LogLevel::T level, std::string_view message,
                   const std::source_location& location)
            {
                if (isUnknownProperty(message)) {
                    // The logger is process-wide and a load can log from a worker, so the sink is shared state
                    // rather than something only this thread touches.
                    const std::lock_guard<std::mutex> guard(_mutex);
                    _sink->emplace_back(message);
                    return false;
                }
                return _previous ? _previous(config, output, level, message, location) : false;
            });
    }

    ~WarningCapture() { Logger::core().setFormatter(_previous); }

    WarningCapture(const WarningCapture&)            = delete;
    WarningCapture& operator=(const WarningCapture&) = delete;

  private:
    std::vector<std::string>*      _sink;
    logcc::LoggerBase::formatter_t _previous;
    std::mutex                     _mutex;
};

[[nodiscard]] std::filesystem::path auditRoot()
{
    if (const char* configured = std::getenv("YA_ASSET_AUDIT_ROOT"); configured != nullptr && *configured != '\0') {
        return std::filesystem::path(configured);
    }
    return ya::test::repoRoot();
}

/// The documents to audit, in path order so a failure report is stable between runs.
///
/// YA_ASSET_AUDIT_MANIFEST (one repo-relative path per line) wins when set: the gate decides the set, because "which
/// documents count" is a policy question -- the gate asks git, so a document that only exists in someone's working
/// tree cannot turn the run red on one machine and nowhere else. Without it the walk below is the set, which is what
/// a bare --gtest_filter gets.
[[nodiscard]] std::vector<std::filesystem::path> collectDocuments(const std::filesystem::path& root)
{
    std::vector<std::filesystem::path> documents;
    if (const char* manifest = std::getenv("YA_ASSET_AUDIT_MANIFEST"); manifest != nullptr && *manifest != '\0') {
        std::ifstream in(manifest);
        for (std::string line; std::getline(in, line);) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (!line.empty()) {
                documents.push_back(root / line);
            }
        }
        std::sort(documents.begin(), documents.end());
        return documents;
    }
    for (const char* directory : kAuditRoots) {
        const std::filesystem::path base = root / directory;
        std::error_code             error;
        if (!std::filesystem::is_directory(base, error)) {
            continue;
        }
        for (std::filesystem::recursive_directory_iterator it(base, error), end; !error && it != end; it.increment(error)) {
            if (!it->is_regular_file()) {
                continue;
            }
            const std::string name = it->path().filename().string();
            if (endsWith(name, kSceneSuffix) || endsWith(name, kUiSuffix) || endsWith(name, kTilesetSuffix)) {
                documents.push_back(it->path());
            }
        }
    }
    std::sort(documents.begin(), documents.end());
    return documents;
}

/// Load one document through the loader that owns its format. A loader that throws is a document problem, not a dead
/// field, so it is reported separately instead of being folded into the finding count.
void loadDocument(const std::filesystem::path& path)
{
    const std::string name = path.filename().string();
    const std::string text = readText(path);
    if (text.empty()) {
        ADD_FAILURE() << path.string() << " is empty";
        return;
    }

    try {
        if (endsWith(name, kUiSuffix)) {
            const auto document = UIDocument::fromJson(nlohmann::json::parse(text));
            EXPECT_NE(document, nullptr) << path.string();
            if (document) {
                EXPECT_TRUE(static_cast<bool>(document->instantiate())) << path.string();
            }
            return;
        }

        if (endsWith(name, kTilesetSuffix)) {
            std::string error;
            EXPECT_NE(parseTilesetJson(text, error), nullptr) << path.string() << " " << error;
            return;
        }

        const nlohmann::json document = nlohmann::json::parse(text);
        Scene               scene("asset-field-audit");
        SceneSerializer(&scene).deserialize(document);
    } catch (const std::exception& error) {
        ADD_FAILURE() << path.string() << " threw while loading: " << error.what();
    }
}

} // namespace

// Prefab and asset references in the tracked documents need an identity
// source: without one, acquiring the referenced asset has no path and
// decode faults. Scoped as a fixture member so it spans executeAll() and
// every load, and so the engine resolver is restored after the test.
// The suite name must stay "ReflectionAssetFieldAudit": the gate filters on
// ReflectionAssetFieldAudit.* and a suite rename would silently match nothing.
class ReflectionAssetFieldAudit : public ::testing::Test
{
  private:
    test::FPathIdTestResolver resolver_;
    test::FPathIdTestScope    resolverScope_{&resolver_};
};

TEST_F(ReflectionAssetFieldAudit, NoUnknownPropertiesInTrackedDocuments)
{
    if (!VirtualFileSystem::get()) {
        VirtualFileSystem::init();
    }
    reflection::DeferredInitializerQueue::instance().executeAll();

    const std::filesystem::path              root      = auditRoot();
    const std::vector<std::filesystem::path> documents = collectDocuments(root);
    ASSERT_FALSE(documents.empty()) << "no .scene.json/.yaui.json/.yatileset.json under " << root.string();

    std::vector<std::string> findings;
    const bool               trace = std::getenv("YA_ASSET_AUDIT_TRACE") != nullptr;
    for (const std::filesystem::path& path : documents) {
        if (trace) {
            // Flush so a crash below is attributable to the document being loaded.
            std::cout << "auditing " << path.string() << std::endl << std::flush;
        }
        std::vector<std::string> warnings;
        {
            WarningCapture capture(warnings);
            loadDocument(path);
        }
        const std::string relative = std::filesystem::relative(path, root).generic_string();
        for (const std::string& warning : warnings) {
            findings.push_back(relative + ": " + warning);
        }
    }

    for (const std::string& finding : findings) {
        ADD_FAILURE() << finding;
    }
    // The gate parses this line: it is the number the report quotes, and a green run that printed nothing would be
    // indistinguishable from a run that loaded nothing.
    std::cout << "asset field audit: " << findings.size() << " not found across " << documents.size() << " documents under "
              << root.string() << std::endl;
    EXPECT_EQ(findings.size(), 0u) << "documents still carry fields the reflection layer dropped";
}

} // namespace ya
