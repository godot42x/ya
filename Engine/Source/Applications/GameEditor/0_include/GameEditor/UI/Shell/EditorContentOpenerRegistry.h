#pragma once

#include "Core/Api.h"
#include "Core/TypeIndex.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{

struct EditorLayer;

/// Opens one content-browser file. `utf8Path` is the filesystem path as
/// stored; the opener decides whether to turn it into a VFS path.
using EditorContentOpener = std::function<void(EditorLayer& layer, std::string utf8Path)>;

struct FEditorContentOpener
{
    type_index_t        refType = 0;
    EditorContentOpener open;
};

/// Asset type -> content opener. The key is the ref type whose module declares the
/// format; path -> type is AssetTypeRegistry's answer (longest declared extension
/// wins), so this table never compares a file suffix itself. `get()` is the
/// process-wide table the content browser queries; it is seeded with the built-in
/// openers, so another module can add or replace an opener for its own type.
class YA_GAME_EDITOR_API EditorContentOpenerRegistry
{
    std::vector<FEditorContentOpener> _openers;

  public:
    static EditorContentOpenerRegistry& get();

    /// Replace the opener for this asset type, or append it. An empty opener is
    /// ignored. A type that declares no extension never matches a path, but the
    /// registration is still accepted: the type, not this table, owns the suffix.
    void registerOpener(type_index_t refType, EditorContentOpener opener);

    /// Opener of the asset type that owns `utf8Path`, or nullptr when no registered
    /// type claims the path or the claiming type has no opener. The pointer is
    /// invalidated by the next registerOpener that grows the table.
    [[nodiscard]] const EditorContentOpener* openerForPath(std::string_view utf8Path) const;

    [[nodiscard]] const std::vector<FEditorContentOpener>& all() const { return _openers; }
};

/// The built-in content openers: scene, prefab, Lua script, UI document, material,
/// sprite animation set and sequence. Does not clear openers already registered for
/// other types.
YA_GAME_EDITOR_API void registerBuiltinContentOpeners(EditorContentOpenerRegistry& registry);

} // namespace ya
