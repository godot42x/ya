-- Offline projection of a Game UI document: .yaui -> laid-out tree JSON.
--
-- WHY IT EXISTS: seeing a Game UI currently requires opening the editor
-- (Window -> UI Designer) or a running game. This program does neither: it
-- instantiates the document, runs the engine's own layout, and dumps the tree,
-- so a reviewer or an agent can inspect a UI from a terminal and hand the JSON
-- to any viewer.
--
-- It is NOT a second renderer and NOT a second layout engine: it publishes what
-- WidgetTree already computed. Paint, fonts and device state stay out of scope
-- except for the optional offscreen --gpu-shot, which uses the same compose pass
-- as a window host.
target("ya-ui-render")
    set_kind("binary")
    add_files("Source/*.cpp")
    -- ya-gui-widgets carries WidgetTree, UIDocument, UITypeRegistry and the dump.
    add_deps("ya-foundation-core", "ya-gui-widgets", "ya-gui-compose")
    add_deps("ya-render-2d", "ya-render-resources", "ya-rhi")
    -- Compiles the Sprite2D shaders at startup.
    add_deps("ya-shader-slang")
    ya_add_rhi_backend_deps()
    add_packages("glm", "nlohmann_json", "cxxopts")
