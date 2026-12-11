#include "Core/Common/AssetDependencyProducer.h"

#include "Core/Common/AssetRefJson.h"
#include "Core/Common/AssetReferenceWalk.h"
#include "Core/System/Path.h"
#include "Core/System/VirtualFileSystem.h"
#include "Core/Common/JsonDocument.h"
#include "Core/Reflection/DeferredInitializer.h"
#include "Core/Reflection/Reflection.h"
#include "Core/Reflection/ValueFacets.h"

#include <reflects-core/lib.h>

#include <algorithm>
#include <cctype>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The formats whose owner is this layer rather than a format module: scene
// documents, Game UI documents and Lua scripts. Tileset and SpriteAnimationSet
// producers live in their own implementations (Tileset.cpp, SpriteAnimationSet.cpp)
// because the format owner is the only party that can say what its fields mean.

namespace ya
{

namespace
{

constexpr int kMaxDocumentDepth = 16;

void addIssue(AssetDependencyProducerResult& result,
              EAssetDeclarationIssue           kind,
              std::string                      origin,
              std::string                      message)
{
    AssetDeclarationIssue issue;
    issue.kind    = kind;
    issue.origin  = std::move(origin);
    issue.message = std::move(message);
    result.issues.push_back(std::move(issue));
}

void addPathDeclaration(AssetDependencyProducerResult& result, std::string path, std::string origin)
{
    AssetEdgeDeclaration edge;
    edge.kind   = EAssetEdgeKind::Path;
    edge.path   = std::move(path);
    edge.origin = std::move(origin);
    result.edges.push_back(std::move(edge));
}

// A literal that names a mount. This is the declaration a script carries: a
// registered mount name, either separator the file layer reads. A literal that
// names no mount stays a plain file path and is not a declaration.
bool namesAssetMount(std::string_view literal)
{
    constexpr std::string_view mounts[] = {
        ya::kEngineMountName, ya::kProjectMountName, ya::kProjectContentMountName};
    for (const std::string_view mount : mounts) {
        if (literal.starts_with(mount) && literal.size() > mount.size() &&
            (literal[mount.size()] == ':' || literal[mount.size()] == '/')) {
            return true;
        }
    }
    return false;
}

bool parseDocument(const AssetDependencyProducerInput& input,
                   nlohmann::json&                      document,
                   AssetDependencyProducerResult&       result)
{
    std::string error;
    if (!parseJsonDocument(input.source, document, error)) {
        addIssue(result, EAssetDeclarationIssue::MalformedDocument, {}, "not valid JSON: " + error);
        return false;
    }
    if (!document.is_object()) {
        addIssue(result, EAssetDeclarationIssue::MalformedDocument, {}, "the document is not a JSON object");
        return false;
    }
    return true;
}

// ============================================================================
// .scene.json
//
// A scene declares references in two shapes, both from the format itself:
//  - entity components: the component object is the serialized form of a
//    reflected class, so the reference walk classifies it. A class the registry
//    does not know is a diagnostic instead of an empty answer, and a component
//    that serializes its own JSON states that it cannot be classified.
//  - widget entries: SceneWidgetEntry writes its document reference as
//    "document"; it is a document path, not an asset uuid yet.
// ============================================================================
// LuaScriptComponent serializes its rows by hand (the live Lua handles are not
// reflection fields), but its authored rows still declare files. The scene
// format owns this shape, so read it here instead of dropping the component as
// an opaque payload.
void collectLuaScripts(const nlohmann::json& component, const std::string& origin,
                       AssetDependencyProducerResult& result)
{
    if (!component.is_object()) {
        addIssue(result, EAssetDeclarationIssue::MalformedDocument, origin, "expected an object");
        return;
    }
    const auto scripts = component.find("scripts");
    if (scripts == component.end()) {
        return;
    }
    if (!scripts->is_array()) {
        addIssue(result, EAssetDeclarationIssue::MalformedDocument, origin + ".scripts", "expected an array");
        return;
    }
    for (std::size_t index = 0; index < scripts->size(); ++index) {
        const nlohmann::json& script = (*scripts)[index];
        const std::string scriptOrigin = origin + ".scripts[" + std::to_string(index) + "]";
        if (!script.is_object()) {
            addIssue(result, EAssetDeclarationIssue::MalformedDocument, scriptOrigin, "expected an object");
            continue;
        }
        const auto reference = script.find("script");
        if (reference == script.end()) {
            addIssue(result, EAssetDeclarationIssue::MalformedDocument, scriptOrigin + ".script",
                     "expected a script asset reference");
            continue;
        }
        AssetId     id;
        std::string hint;
        std::string error;
        if (!readAssetRefIdentity(*reference, id, hint, error)) {
            addIssue(result, EAssetDeclarationIssue::MalformedDocument, scriptOrigin + ".script", error);
            continue;
        }
        if (id.isNil()) {
            continue; // an empty slot is not a reference
        }
        AssetEdgeDeclaration edge;
        edge.kind         = EAssetEdgeKind::Asset;
        edge.uuid         = id;
        edge.origin       = scriptOrigin + ".script";
        edge.expectedType = "LuaScript";
        result.edges.push_back(std::move(edge));
    }
}

void addUuidDeclaration(AssetDependencyProducerResult& result, const nlohmann::json& value,
                        std::string expectedType, std::string origin)
{
    if (!value.is_object()) {
        addIssue(result, EAssetDeclarationIssue::MalformedDocument, origin, "expected an object");
        return;
    }
    const auto uuid = value.find("uuid");
    if (uuid == value.end() || !uuid->is_string()) {
        addIssue(result, EAssetDeclarationIssue::MalformedDocument, origin + ".uuid",
                 "expected an asset uuid string");
        return;
    }
    AssetId id;
    std::string error;
    if (!AssetId::parse(uuid->get<std::string>(), id, error)) {
        addIssue(result, EAssetDeclarationIssue::MalformedDocument, origin + ".uuid", error);
        return;
    }
    AssetEdgeDeclaration edge;
    edge.kind         = EAssetEdgeKind::Asset;
    edge.uuid         = id;
    edge.origin       = std::move(origin);
    edge.expectedType = std::move(expectedType);
    result.edges.push_back(std::move(edge));
}

void collectComponentMap(const nlohmann::json& components, const std::string& origin,
                         AssetDependencyProducerResult& result)
{
    if (!components.is_object()) {
        addIssue(result, EAssetDeclarationIssue::MalformedDocument, origin, "expected an object");
        return;
    }
    for (auto it = components.begin(); it != components.end(); ++it) {
        const std::string componentOrigin = origin + "." + it.key();
        if (it->is_null()) {
            continue;
        }
        if (it.key() == "LuaScriptComponent") {
            collectLuaScripts(*it, componentOrigin, result);
            continue;
        }
        const Class* componentClass = ClassRegistry::instance().getClass(it.key());
        if (componentClass == nullptr) {
            addIssue(result, EAssetDeclarationIssue::UnregisteredSchema, componentOrigin,
                     "component class is not registered, so its fields were not classified");
            continue;
        }
        const reflection::FComponentJsonFacet* facet =
            refl::TypeRegistry::instance().facet<reflection::FComponentJsonFacet>(componentClass->typeIndex);
        if (facet != nullptr && !facet->bUseReflection) {
            addIssue(result, EAssetDeclarationIssue::UnclassifiedPayload, componentOrigin,
                     "component serializes its own JSON, so its references cannot be classified");
            continue;
        }
        AssetReferenceWalkResult walk =
            walkReflectedAssetReferences(*it, componentClass->typeIndex, componentOrigin);
        std::move(walk.references.begin(), walk.references.end(), std::back_inserter(result.edges));
        std::move(walk.issues.begin(), walk.issues.end(), std::back_inserter(result.issues));
    }
}

void collectPrefabChildren(const nlohmann::json& children, const std::string& origin,
                           AssetDependencyProducerResult& result, int depth)
{
    if (!children.is_array()) {
        addIssue(result, EAssetDeclarationIssue::MalformedDocument, origin, "expected an array");
        return;
    }
    for (std::size_t index = 0; index < children.size(); ++index) {
        const nlohmann::json& child = children[index];
        const std::string childOrigin = origin + "[" + std::to_string(index) + "]";
        if (!child.is_object()) {
            addIssue(result, EAssetDeclarationIssue::MalformedDocument, childOrigin, "expected an object");
            continue;
        }
        const auto components = child.find("components");
        if (components != child.end()) {
            collectComponentMap(*components, childOrigin + ".components", result);
        }
        if (child.contains("children") && depth < kMaxDocumentDepth) {
            collectPrefabChildren(child["children"], childOrigin + ".children", result, depth + 1);
        }
    }
}

void collectPrefabInstanceEntity(const nlohmann::json& entity, const std::string& origin,
                                 AssetDependencyProducerResult& result)
{
    addUuidDeclaration(result, entity["prefab"], "prefab", origin + ".prefab");
    if (const auto overrides = entity.find("overrides"); overrides != entity.end()) {
        if (!overrides->is_object()) {
            addIssue(result, EAssetDeclarationIssue::MalformedDocument, origin + ".overrides",
                     "expected an object");
        }
        else {
            for (auto nodeIt = overrides->begin(); nodeIt != overrides->end(); ++nodeIt) {
                if (!nodeIt->is_object()) {
                    continue;
                }
                for (auto componentIt = nodeIt->begin(); componentIt != nodeIt->end(); ++componentIt) {
                    if (componentIt->is_object()) {
                        collectComponentMap(nlohmann::json::object({{componentIt.key(), *componentIt}}),
                                            origin + ".overrides." + nodeIt.key(), result);
                    }
                }
            }
        }
    }
    if (const auto added = entity.find("addedComponents"); added != entity.end() && added->is_object()) {
        for (auto nodeIt = added->begin(); nodeIt != added->end(); ++nodeIt) {
            if (nodeIt->is_object()) {
                collectComponentMap(*nodeIt, origin + ".addedComponents." + nodeIt.key(), result);
            }
        }
    }
    if (const auto children = entity.find("children"); children != entity.end()) {
        collectPrefabChildren(*children, origin + ".children", result, 0);
    }
}

void collectSceneComponents(const nlohmann::json& document, AssetDependencyProducerResult& result)
{
    // The producer may run in a tool that never booted an engine host.
    reflection::ensureRegistryReady();

    const auto entities = document.find("entities");
    if (entities == document.end()) {
        return;
    }
    if (!entities->is_array()) {
        addIssue(result, EAssetDeclarationIssue::MalformedDocument, "entities", "expected an array");
        return;
    }

    for (std::size_t index = 0; index < entities->size(); ++index) {
        const nlohmann::json& entity = (*entities)[index];
        const std::string     entityOrigin = "entities[" + std::to_string(index) + "]";
        if (!entity.is_object()) {
            addIssue(result, EAssetDeclarationIssue::MalformedDocument, entityOrigin, "expected an object");
            continue;
        }
        if (entity.contains("prefab")) {
            collectPrefabInstanceEntity(entity, entityOrigin, result);
            continue;
        }
        const auto components = entity.find("components");
        if (components == entity.end()) {
            continue;
        }
        collectComponentMap(*components, entityOrigin + ".components", result);
    }
}

void collectSceneWidgetEntries(const nlohmann::json& document, AssetDependencyProducerResult& result)
{
    const auto entries = document.find("widgetEntries");
    if (entries == document.end()) {
        return;
    }
    if (!entries->is_array()) {
        addIssue(result, EAssetDeclarationIssue::MalformedDocument, "widgetEntries", "expected an array");
        return;
    }
    for (std::size_t index = 0; index < entries->size(); ++index) {
        const nlohmann::json& entry       = (*entries)[index];
        const std::string     entryOrigin = "widgetEntries[" + std::to_string(index) + "]";
        if (!entry.is_object()) {
            addIssue(result, EAssetDeclarationIssue::MalformedDocument, entryOrigin, "expected an object");
            continue;
        }
        const auto entryDocument = entry.find("document");
        if (entryDocument == entry.end()) {
            continue;
        }
        if (!entryDocument->is_string()) {
            addIssue(result, EAssetDeclarationIssue::MalformedDocument, entryOrigin + ".document",
                     "expected a document path string");
            continue;
        }
        const std::string spelled = entryDocument->get<std::string>();
        if (!spelled.empty()) {
            addPathDeclaration(result, spelled, entryOrigin + ".document");
        }
    }
}

AssetDependencyProducerResult produceSceneDocumentReferences(const AssetDependencyProducerInput& input)
{
    AssetDependencyProducerResult result;
    nlohmann::json                document;
    if (!parseDocument(input, document, result)) {
        return result;
    }
    collectSceneComponents(document, result);
    collectSceneWidgetEntries(document, result);
    return result;
}

// ============================================================================
// .yaui.json
//
// A Game UI document declares references in its behaviour payloads. The payload
// schema belongs to the module that owns the behaviour type and is not linked
// here, so the literal mount namespace is the declaration (the same rule a Lua
// script gets). A node's "fields" object is the reflected value of a widget type
// whose reflected class the document does not name; classifying it needs the
// widget type id -> reflected class capability, which this tree does not have
// yet, so fields are covered by no producer and hold only scalars today.
// ============================================================================
void collectMountedLiterals(const nlohmann::json& value, const std::string& origin, AssetDependencyProducerResult& result)
{
    if (value.is_string()) {
        const std::string& spelled = value.get_ref<const std::string&>();
        if (!spelled.empty() && namesAssetMount(spelled)) {
            addPathDeclaration(result, spelled, origin);
        }
        return;
    }
    if (value.is_array()) {
        for (std::size_t index = 0; index < value.size(); ++index) {
            collectMountedLiterals(value[index], origin + "[" + std::to_string(index) + "]", result);
        }
        return;
    }
    if (value.is_object()) {
        for (auto it = value.begin(); it != value.end(); ++it) {
            collectMountedLiterals(*it, origin + "." + it.key(), result);
        }
    }
}

void collectYauiNode(const nlohmann::json& node,
                     const std::string&    origin,
                     AssetDependencyProducerResult& result,
                     int                   depth)
{
    if (depth > kMaxDocumentDepth) {
        addIssue(result, EAssetDeclarationIssue::UnclassifiedPayload, origin, "node nesting exceeds the scan limit");
        return;
    }
    if (!node.is_object()) {
        addIssue(result, EAssetDeclarationIssue::MalformedDocument, origin, "expected an object");
        return;
    }

    if (const auto behaviors = node.find("behaviors"); behaviors != node.end() && behaviors->is_array()) {
        for (std::size_t index = 0; index < behaviors->size(); ++index) {
            const nlohmann::json& spec   = (*behaviors)[index];
            const std::string     specOrigin = origin + "behaviors[" + std::to_string(index) + "]";
            if (!spec.is_object()) {
                addIssue(result, EAssetDeclarationIssue::MalformedDocument, specOrigin, "expected an object");
                continue;
            }
            const auto type = spec.find("type");
            if (type == spec.end() || !type->is_string()) {
                addIssue(result, EAssetDeclarationIssue::MalformedDocument, specOrigin, "behaviour has no string type");
                continue;
            }
            const auto data = spec.find("data");
            if (data == spec.end() || !data->is_object()) {
                addIssue(result, EAssetDeclarationIssue::MalformedDocument, specOrigin + ".data",
                         "behaviour type '" + type->get<std::string>() + "' has no object data");
                continue;
            }
            collectMountedLiterals(*data, specOrigin + ".data", result);
        }
    }

    if (const auto children = node.find("children"); children != node.end() && children->is_array()) {
        for (std::size_t index = 0; index < children->size(); ++index) {
            collectYauiNode((*children)[index], origin + "children[" + std::to_string(index) + "]", result,
                            depth + 1);
        }
    }
}

AssetDependencyProducerResult produceYauiDocumentReferences(const AssetDependencyProducerInput& input)
{
    AssetDependencyProducerResult result;
    nlohmann::json                document;
    if (!parseDocument(input, document, result)) {
        return result;
    }
    collectYauiNode(document, {}, result, 0);
    return result;
}

// ============================================================================
// .lua
//
// A script has no schema, so the language itself is the declaration: a string
// literal that names a mount is a reference. A literal built by concatenation
// ("Content/Scenes/" .. name) does not exist until the script runs, so it is
// reported as an issue instead of an edge: a wrong edge is worse than a missing
// one, and the runtime audit channel is what can see it.
// ============================================================================
struct LuaStringLiteral
{
    std::string text;
    int         line          = 0;
    bool        bConcatenated = false;
};

// "[" followed by zero or more "=" and another "[" opens a long bracket.
std::optional<std::size_t> luaLongBracketLevel(std::string_view source, std::size_t at)
{
    if (at >= source.size() || source[at] != '[') {
        return std::nullopt;
    }
    std::size_t cursor = at + 1;
    std::size_t level  = 0;
    while (cursor < source.size() && source[cursor] == '=') {
        ++level;
        ++cursor;
    }
    if (cursor < source.size() && source[cursor] == '[') {
        return level;
    }
    return std::nullopt;
}

std::string luaLongBracketClose(std::size_t level)
{
    std::string closing = "]";
    closing.append(level, '=');
    closing += "]";
    return closing;
}

std::size_t countNewlines(std::string_view text)
{
    return static_cast<std::size_t>(std::count(text.begin(), text.end(), '\n'));
}

// The next two non-space characters at or after "from" are the concat operator.
bool luaConcatAhead(std::string_view source, std::size_t from)
{
    std::string dots;
    for (std::size_t cursor = from; cursor < source.size() && dots.size() < 2; ++cursor) {
        if (std::isspace(static_cast<unsigned char>(source[cursor])) != 0) {
            continue;
        }
        dots.push_back(source[cursor]);
    }
    return dots == "..";
}

std::vector<LuaStringLiteral> lexLuaStrings(std::string_view source)
{
    std::vector<LuaStringLiteral> literals;

    std::size_t line           = 1;
    std::size_t cursor         = 0;
    char        lastMeaningful = 0;
    char        lastBeforeThat = 0;

    while (cursor < source.size()) {
        const char current = source[cursor];

        if (current == '\n') {
            ++line;
            ++cursor;
            continue;
        }

        // "--" starts a comment: a long one when a long bracket follows it.
        if (current == '-' && cursor + 1 < source.size() && source[cursor + 1] == '-') {
            const std::size_t afterDashes = cursor + 2;
            if (const std::optional<std::size_t> level = luaLongBracketLevel(source, afterDashes)) {
                const std::string closing      = luaLongBracketClose(*level);
                const std::size_t contentStart = afterDashes + 2 + *level;
                const std::size_t closingAt    = source.find(closing, contentStart);
                const std::size_t commentEnd =
                    closingAt == std::string_view::npos ? source.size() : closingAt + closing.size();
                line += countNewlines(source.substr(cursor, commentEnd - cursor));
                cursor = commentEnd;
                continue;
            }
            const std::size_t newline = source.find('\n', cursor);
            cursor                    = newline == std::string_view::npos ? source.size() : newline;
            continue;
        }

        if (current == '[') {
            if (const std::optional<std::size_t> level = luaLongBracketLevel(source, cursor)) {
                const std::string closing     = luaLongBracketClose(*level);
                const std::size_t contentFrom = cursor + 2 + *level;
                const std::size_t closingAt   = source.find(closing, contentFrom);
                const std::size_t contentTo   = closingAt == std::string_view::npos ? source.size() : closingAt;
                const std::size_t after =
                    closingAt == std::string_view::npos ? source.size() : closingAt + closing.size();

                LuaStringLiteral literal;
                literal.text = std::string(source.substr(contentFrom, contentTo - contentFrom));
                literal.line = static_cast<int>(line);
                literal.bConcatenated = (lastMeaningful == '.' && lastBeforeThat == '.') ||
                                        luaConcatAhead(source, after);
                literals.push_back(std::move(literal));

                line += countNewlines(source.substr(cursor, after - cursor));
                cursor = after;
                continue;
            }
            lastBeforeThat = lastMeaningful;
            lastMeaningful = current;
            ++cursor;
            continue;
        }

        if (current == '"' || current == '\'') {
            const char        quote     = current;
            const bool        bBackward = (lastMeaningful == '.' && lastBeforeThat == '.');
            std::string       text;
            std::size_t       inner  = cursor + 1;
            bool              bClosed = false;

            while (inner < source.size()) {
                const char innerChar = source[inner];
                if (innerChar == '\\' && inner + 1 < source.size()) {
                    const char escaped = source[inner + 1];
                    // A path never contains an escape, so this only has to keep the
                    // bytes honest; an unknown escape stays as written.
                    if (escaped == '\n') {
                        ++line;
                    }
                    else if (escaped == 'n') {
                        text.push_back('\n');
                    }
                    else if (escaped == 't') {
                        text.push_back('\t');
                    }
                    else {
                        text.push_back(escaped);
                    }
                    inner += 2;
                    continue;
                }
                if (innerChar == '\n') {
                    ++line; // not legal Lua, but the line count must not drift
                }
                if (innerChar == quote) {
                    bClosed = true;
                    ++inner;
                    break;
                }
                text.push_back(innerChar);
                ++inner;
            }
            if (!bClosed) {
                // An unterminated literal is a parse error; inventing a value for
                // it would report a reference the author never finished writing.
                break;
            }
            LuaStringLiteral literal;
            literal.text          = std::move(text);
            literal.line          = static_cast<int>(line);
            literal.bConcatenated = bBackward || luaConcatAhead(source, inner);
            literals.push_back(std::move(literal));

            lastBeforeThat = 0;
            lastMeaningful = quote; // the closing quote
            cursor         = inner;
            continue;
        }

        if (std::isspace(static_cast<unsigned char>(current)) == 0) {
            lastBeforeThat = lastMeaningful;
            lastMeaningful = current;
        }
        ++cursor;
    }

    return literals;
}

// `AssetPath.Project("x")` / `AssetPath.Engine("x")` declare a content-relative
// asset without spelling a mount in the script. The producer owns that shape,
// just as it owns the mount-literal shape below.
void collectLuaAssetPathCalls(std::string_view source, AssetDependencyProducerResult& result)
{
    struct FCandidate
    {
        std::string_view call;
        bool             bEngine;
    };
    constexpr FCandidate candidates[] = {
        {"AssetPath.Project(", false},
        {"AssetPath.Engine(", true},
    };
    for (const FCandidate& candidate : candidates) {
        std::size_t position = 0;
        while ((position = source.find(candidate.call, position)) != std::string_view::npos) {
            const std::size_t line = 1 + static_cast<std::size_t>(std::count(source.begin(), source.begin() + static_cast<std::ptrdiff_t>(position), '\n'));
            std::size_t       quote = position + candidate.call.size();
            if (quote >= source.size() || (source[quote] != '"' && source[quote] != '\'')) {
                position = quote;
                continue;
            }
            const char   delimiter = source[quote];
            const std::size_t end = source.find(delimiter, quote + 1);
            if (end == std::string_view::npos) {
                position = quote + 1;
                continue;
            }
            const std::string relative(source.substr(quote + 1, end - quote - 1));
            if (!relative.empty() && relative.find("://") == std::string::npos &&
                !relative.starts_with('/') && relative.find("..") == std::string::npos) {
                // Both helpers add the content root: AssetPath.Engine("x") means
                // Engine://Content/x, exactly what the Lua runtime returns.
                const std::string spelling = candidate.bEngine ? engineContentSpelling(relative)
                                                                : projectContentSpelling(relative);
                if (!spelling.empty()) {
                    addPathDeclaration(result, spelling, "line " + std::to_string(line));
                }
            }
            position = end + 1;
        }
    }
}

AssetDependencyProducerResult produceLuaScriptReferences(const AssetDependencyProducerInput& input)
{
    AssetDependencyProducerResult result;
    collectLuaAssetPathCalls(input.source, result);
    for (const LuaStringLiteral& literal : lexLuaStrings(input.source)) {
        if (literal.text.empty() || !namesAssetMount(literal.text)) {
            continue;
        }
        const std::string origin = "line " + std::to_string(literal.line);
        if (literal.bConcatenated) {
            addIssue(result, EAssetDeclarationIssue::UnclassifiedPayload, origin,
                     "'" + literal.text + "' is built by concatenation, so it is not a dependency");
            continue;
        }
        addPathDeclaration(result, literal.text, origin);
    }
    return result;
}

// Registration is the declaration: the scan reads this table and nothing else.
struct BuiltinDocumentProducers
{
    BuiltinDocumentProducers()
    {
        registerAssetDependencyProducer(".scene.json", &produceSceneDocumentReferences);
        registerAssetDependencyProducer(".yaui.json", &produceYauiDocumentReferences);
        registerAssetDependencyProducer(".lua", &produceLuaScriptReferences);
    }
};

const BuiltinDocumentProducers g_builtinDocumentProducers;

} // namespace

} // namespace ya
