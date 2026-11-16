#include "Core/Common/AssetReferenceWalk.h"

#include "Core/Common/AssetRef.h"
#include "Core/Common/AssetRefJson.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Reflection/DeferredInitializer.h"
#include "Core/Reflection/PropertyExtensions.h"
#include "Core/Reflection/Reflection.h"
#include "Core/Reflection/ValueFacets.h"

#include <algorithm>
#include <any>
#include <string>

namespace ya
{

namespace
{

// A type with its own JSON codec owns its shape: the serializer hands the value
// to the codec instead of writing reflected fields. A composite codec that does
// carry references (material slots) opts back in through FAssetReferenceFacet;
// the rest (glm vectors, imported-settings slots) declare no asset references.
bool hasOwnJsonCodec(type_index_t type)
{
    return refl::TypeRegistry::instance().facet<reflection::FJsonFacet>(type) != nullptr;
}

const reflection::FAssetReferenceFacet* referenceFacet(type_index_t type)
{
    return refl::TypeRegistry::instance().facet<reflection::FAssetReferenceFacet>(type);
}

// Enough to survive the base-class chains and composite value structs the engine
// actually has; a bound, not a shape.
constexpr int kMaxWalkDepth = 16;

// "a.b" below "a", "b" at the top level: an empty origin must not produce a
// leading separator.
std::string childOrigin(const std::string& origin, std::string_view key)
{
    if (origin.empty()) {
        return std::string(key);
    }
    return origin + "." + std::string(key);
}

const nlohmann::json* findBaseClassJson(const nlohmann::json& baseJson, const std::string& className)
{
    if (const auto exact = baseJson.find(className); exact != baseJson.end() && exact->is_object()) {
        return &*exact;
    }
    for (auto it = baseJson.begin(); it != baseJson.end(); ++it) {
        if (canonical_type_name(it.key()) == className && it->is_object()) {
            return &*it;
        }
    }
    return nullptr;
}

class ReferenceWalker
{
  public:
    AssetReferenceWalkResult result;

    void walkClass(const Class& cls, const nlohmann::json& value, const std::string& origin, int depth)
    {
        if (depth > kMaxWalkDepth) {
            issue(EAssetDeclarationIssue::UnclassifiedPayload, origin, "schema is nested deeper than the walk limit");
            return;
        }
        if (!value.is_object()) {
            issue(EAssetDeclarationIssue::MalformedDocument, origin, "expected an object for class '" + cls.name + "'");
            return;
        }

        for (const auto& [key, member] : value.items()) {
            if (key == "__base__") {
                walkBaseClasses(cls, member, origin, depth);
                continue;
            }
            const Property* property = cls.findPropertyRecursive(key);
            if (property == nullptr) {
                // The file and the engine disagree about the schema. Saying so
                // keeps "no references found" from meaning "I did not understand
                // this key".
                const std::string fieldOrigin = childOrigin(origin, key);
                issue(EAssetDeclarationIssue::UnregisteredSchema, fieldOrigin,
                      "not a reflected field of '" + cls.name + "'");
                continue;
            }
            walkProperty(*property, member, childOrigin(origin, key), depth + 1);
        }
    }

  private:
    void issue(EAssetDeclarationIssue kind, std::string origin, std::string message)
    {
        AssetDeclarationIssue entry;
        entry.kind    = kind;
        entry.origin  = std::move(origin);
        entry.message = std::move(message);
        result.issues.push_back(std::move(entry));
    }

    void walkBaseClasses(const Class& cls, const nlohmann::json& baseJson, const std::string& origin, int depth)
    {
        if (!baseJson.is_object()) {
            issue(EAssetDeclarationIssue::MalformedDocument, childOrigin(origin, "__base__"), "expected an object");
            return;
        }
        std::vector<std::string> consumed;
        for (const type_index_t parentType : cls.parents) {
            const Class* parentClass = cls.getClassByTypeId(parentType);
            if (parentClass == nullptr) {
                continue;
            }
            const nlohmann::json* parentJson = findBaseClassJson(baseJson, parentClass->name);
            if (parentJson == nullptr) {
                continue;
            }
            consumed.push_back(parentClass->name);
            walkClass(*parentClass, *parentJson, childOrigin(childOrigin(origin, "__base__"), parentClass->name),
                      depth + 1);
        }
        for (auto it = baseJson.begin(); it != baseJson.end(); ++it) {
            if (std::find(consumed.begin(), consumed.end(), it.key()) == consumed.end()) {
                issue(EAssetDeclarationIssue::UnregisteredSchema,
                      childOrigin(childOrigin(origin, "__base__"), it.key()),
                      "not a registered base class of '" + cls.name + "'");
            }
        }
    }

    // Identity read only: an empty reference names nothing, and a malformed one is
    // an issue (the file does declare a reference here, it just cannot be read).
    // No ref is bound, so a scan never loads an asset.
    void reference(const nlohmann::json& value, const std::string& origin, type_index_t refType)
    {
        AssetId     uuid{};
        std::string hint;
        std::string error;
        if (!readAssetRefIdentity(value, uuid, hint, error)) {
            issue(EAssetDeclarationIssue::MalformedDocument, origin, std::move(error));
            return;
        }
        if (uuid.isNil()) {
            return;
        }
        AssetEdgeDeclaration edge;
        edge.kind   = EAssetEdgeKind::Asset;
        edge.uuid   = uuid;
        edge.origin = origin;
        // The field type declares what may be referenced here.
        edge.expectedType = assetTypeNameForRefType(refType);
        result.references.push_back(std::move(edge));
    }

    // A value whose type is known but that sits behind a pointer or a container
    // element: an asset ref, a reflected class, or an issue. A container element
    // that is itself a container is named instead of silently skipped.
    void walkValue(type_index_t type, const nlohmann::json& value, const std::string& origin, int depth)
    {
        if (isAssetRefType(type)) {
            reference(value, origin, type);
            return;
        }
        if (const auto* facet = referenceFacet(type)) {
            facet->walk(value, origin, result);
            return;
        }
        if (hasOwnJsonCodec(type)) {
            return;
        }
        if (const Class* cls = ClassRegistry::instance().getClass(type)) {
            walkClass(*cls, value, origin, depth + 1);
            return;
        }
        // A scalar leaf cannot declare a reference: a format declares one with a
        // typed ref field, never by a string that happens to name a file. A
        // composite value the engine has no class for is the case that needs
        // saying out loud.
        if (value.is_object() || value.is_array()) {
            issue(EAssetDeclarationIssue::UnclassifiedPayload, origin,
                  "composite value type is neither an asset reference nor a reflected class");
        }
    }

    void walkContainer(const reflection::ContainerPropertyExtension& extension,
                       const nlohmann::json&                       value,
                       const std::string&                          origin,
                       int                                         depth)
    {
        const type_index_t elementType = extension.containerAccessor->getElementTypeIndex();
        if (elementType == 0) {
            issue(EAssetDeclarationIssue::UnclassifiedPayload, origin, "container element type is not registered");
            return;
        }
        if (extension.containerAccessor->isMapLike()) {
            if (!value.is_object()) {
                issue(EAssetDeclarationIssue::MalformedDocument, origin, "expected an object for a map field");
                return;
            }
            // Map keys are identifiers, never references; entries are walked by value.
            for (auto it = value.begin(); it != value.end(); ++it) {
                walkValue(elementType, *it, origin + "[" + it.key() + "]", depth + 1);
            }
            return;
        }
        if (!value.is_array()) {
            issue(EAssetDeclarationIssue::MalformedDocument, origin, "expected an array for a sequence field");
            return;
        }
        for (std::size_t index = 0; index < value.size(); ++index) {
            walkValue(elementType, value[index], origin + "[" + std::to_string(index) + "]", depth + 1);
        }
    }

    void walkProperty(const Property& property, const nlohmann::json& value, const std::string& origin, int depth)
    {
        if (depth > kMaxWalkDepth) {
            issue(EAssetDeclarationIssue::UnclassifiedPayload, origin, "schema is nested deeper than the walk limit");
            return;
        }
        if (property.metadata.hasFlag(FieldFlags::NotSerialized)) {
            // The serializer never writes it; a value under this key is not this field.
            issue(EAssetDeclarationIssue::UnregisteredSchema, origin, "field is marked not-serialized");
            return;
        }
        if (isAssetRefType(property.typeIndex)) {
            reference(value, origin, property.typeIndex);
            return;
        }
        if (const auto* facet = referenceFacet(property.typeIndex)) {
            facet->walk(value, origin, result);
            return;
        }
        if (hasOwnJsonCodec(property.typeIndex)) {
            return;
        }
        if (property.bPointer) {
            if (property.pointeeTypeIndex == 0) {
                issue(EAssetDeclarationIssue::UnclassifiedPayload, origin, "pointer field has no pointee type");
                return;
            }
            walkValue(property.pointeeTypeIndex, value, origin, depth);
            return;
        }
        const reflection::ContainerPropertyExtension* extension = nullptr;
        try {
            extension = reflection::PropertyContainerHelper::getContainerExtension(property);
        }
        catch (const std::bad_any_cast&) {
            // The metadata this build holds is not the extension it was written as
            // (a reflection build problem, not a file problem). The field is
            // unclassified instead of being assumed reference-free.
            issue(EAssetDeclarationIssue::UnclassifiedPayload, origin,
                  "container metadata is not readable in this build");
            return;
        }
        if (extension != nullptr && extension->hasContainer()) {
            walkContainer(*extension, value, origin, depth);
            return;
        }
        if (const Class* cls = ClassRegistry::instance().getClass(property.typeIndex)) {
            walkClass(*cls, value, origin, depth + 1);
        }
        // Scalars, enums and plain strings. A string is NOT a reference because of
        // what it contains: a field that really stores an asset path declares it
        // with a typed ref.
    }
};

} // namespace

AssetReferenceWalkResult walkReflectedAssetReferences(const nlohmann::json& object,
                                                     type_index_t         typeIndex,
                                                     std::string          origin)
{
    // A producer is not an engine host: the registry may still be empty here.
    reflection::ensureRegistryReady();

    ReferenceWalker walker;
    const Class*    cls = ClassRegistry::instance().getClass(typeIndex);
    if (cls == nullptr) {
        walker.result.issues.push_back(AssetDeclarationIssue{
            EAssetDeclarationIssue::UnregisteredSchema, origin, "class is not registered"});
        return walker.result;
    }
    walker.walkClass(*cls, object, std::move(origin), 0);
    return walker.result;
}

AssetReferenceWalkResult walkReflectedAssetReferences(const nlohmann::json& object,
                                                     std::string_view     className,
                                                     std::string          origin)
{
    reflection::ensureRegistryReady();

    ReferenceWalker walker;
    const Class*    cls = ClassRegistry::instance().getClass(std::string(className));
    if (cls == nullptr) {
        walker.result.issues.push_back(AssetDeclarationIssue{
            EAssetDeclarationIssue::UnregisteredSchema, std::move(origin),
            "class '" + std::string(className) + "' is not registered"});
        return walker.result;
    }
    walker.walkClass(*cls, object, std::move(origin), 0);
    return walker.result;
}

} // namespace ya
