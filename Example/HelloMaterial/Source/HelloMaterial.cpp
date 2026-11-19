#include "HelloMaterial.h"

#include "Core/Math/Math.h"
#include "GUI/Widgets/Controls/Border.h"
#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GUI/Widgets/UITypeRegistry.h"
#include "Render/Resources/FontManager.h"
#include "Resource/AssetManager.h"
#include "Scene/Core/Scene.h"
#include "GameRuntime/App.h"

void HelloMaterialModule::onAttach(ya::App& app)
{
    render = app.getRenderServices().getRender();
    createCubeMesh();
    loadResources();
}

void HelloMaterialModule::onDetach(ya::App&)
{
    cubeMesh.reset();
    render = nullptr;
}

void HelloMaterialModule::onSceneActivated(ya::App& app, ya::Scene* scene)
{
    YA_INFO("HelloMaterial scene initialized.");
    createUIDemo(app, scene);
}

void HelloMaterialModule::createUIDemo(ya::App& app, ya::Scene* scene)
{
    // Automation runs exist to photograph the renderer. Demo chrome would put a
    // panel and text into every capture, and font rasterisation makes those
    // pixels incomparable between machines: the same frame would differ for
    // reasons that are not the renderer.
    const auto& automation = app.getDesc().automation;
    if (automation.screenshotPath.has_value() || automation.configPath.has_value()) {
        return;
    }
    // The panel is a demo of this example, not something every scene gets: a
    // verification scene must show only the state it is testing.
    if (!scene || scene->getName().find("HelloMaterial") == std::string::npos) {
        return;
    }

    // Game UI demo (WidgetTree): widgets join the presented world's Game UI
    // content layer via the host; the controller unmounts them when the scene
    // deactivates, so re-entering (PIE) never accumulates.
    auto* gameUIHost = app.getGameUIHost();
    if (!scene || !gameUIHost) {
        return;
    }

    auto& registry = ya::UITypeRegistry::instance();
    auto  panel    = registry.createInstance("engine.border");
    static_cast<ya::UIBorder*>(panel.get())->setColor({0.12f, 0.14f, 0.22f, 0.88f});
    ya::FCanvasSlotArgs panelSlot;
    panelSlot.offset = {20.0f, 20.0f};
    panelSlot.fixedSize = {300.0f, 120.0f};
    gameUIHost->addToWorld(*scene, panel, panelSlot);

    auto title = registry.createInstance("engine.text");
    static_cast<ya::UIText*>(title.get())->setText("Game UI (WidgetTree)");
    static_cast<ya::UIText*>(title.get())->_fontSize = 16;
    static_cast<ya::UIText*>(title.get())->setColor({1.0f, 0.85f, 0.4f, 1.0f});
    ya::FCanvasSlotArgs titleSlot;
    titleSlot.offset = {36.0f, 30.0f};
    titleSlot.fixedSize = {260.0f, 26.0f};
    gameUIHost->addToWorld(*scene, title, titleSlot);

    auto label = registry.createInstance("engine.text");
    static_cast<ya::UIText*>(label.get())->setText("Click the button below");
    static_cast<ya::UIText*>(label.get())->_fontSize = 16;
    ya::FCanvasSlotArgs labelSlot;
    labelSlot.offset = {36.0f, 66.0f};
    labelSlot.fixedSize = {260.0f, 20.0f};
    gameUIHost->addToWorld(*scene, label, labelSlot);

    auto button = registry.createInstance("engine.button");
    auto* buttonWidget = static_cast<ya::UIButton*>(button.get());
    buttonWidget->onClicked.addLambda([label]() {
        auto* text = static_cast<ya::UIText*>(label.get());
        text->setText((text->getText() == "Button clicked!") ? "Click the button below" : "Button clicked!");
    });
    ya::FCanvasSlotArgs buttonSlot;
    buttonSlot.offset = {36.0f, 96.0f};
    buttonSlot.fixedSize = {140.0f, 30.0f};
    gameUIHost->addToWorld(*scene, button, buttonSlot);
}

void HelloMaterialModule::createCubeMesh()
{
    // Primitives come from PrimitiveMeshCache; the module keeps no mesh of its
    // own. Kept as a named hook so onAttach reads as the same sequence.
}

void HelloMaterialModule::loadResources()
{
    if (render) {
        ya::FontManager::get()->loadFont(*render, "Engine/Content/Fonts/JetBrainsMono-Medium.ttf", "JetBrainsMono-Medium", 18);
    }
    ya::AssetManager::get()->loadTexture(ya::AssetManager::TextureLoadRequest{
        .filepath = "Engine/Content/TestTextures/icons8-light-64.png",
        .name     = "light",
    });
}
