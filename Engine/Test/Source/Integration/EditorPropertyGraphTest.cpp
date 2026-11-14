#include "GameEditor/Inspector/PropertyGraph.h"
#include "GameEditor/UI/Sections/EditorAutoPropertySection.h"
#include "GameEditor/UI/Dialogs/EditorAssetPicker.h"
#include "GameEditor/UI/Shell/EditorTheme.h"
#include "Core/Common/AssetRef.h"
#include "Core/Reflection/Reflection.h"
#include "Scene3D/TransformComponent.h"
#include "Physics/PhysicsBodyComponent.h"
#include "ECS/Component/Material/PBRMaterialComponent.h"
#include "ECS/Component/3D/EnvironmentLightingComponent.h"
#include "ECS/Component/3D/SkyboxComponent.h"
#include "ECS/Component/Mesh/StaticMeshComponent.h"
#include "ECS/Systems/Components/TerrainComponent.h"
#include "GUI/Layout/UILayout.h"
#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/Controls/ComboBox.h"
#include "GUI/Widgets/Controls/Container.h"
#include "GUI/Widgets/Controls/Image.h"
#include "GUI/Widgets/Controls/DragFloat.h"
#include "GUI/Widgets/Controls/ColorEdit.h"
#include "GUI/Widgets/Controls/Expander.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GUI/Widgets/Controls/TextField.h"
#include "GUI/Binding/UndoStack.h"
#include "GUI/Widgets/WidgetTree.h"
#include "GUI/Widgets/Style.h"

#include <array>
#include <map>
#include <gtest/gtest.h>
#include <string_view>
#include <vector>

namespace ya
{

/// Which row an asset control sits on, and in which order, is presentation:
/// the editor has already reshuffled it once (the buttons moved out of the
/// text row onto their own row so the thumbnail fits). Find controls by the
/// key the section authors for them, so a layout change cannot turn these
/// guards into ASSERT_NE(nullptr) on nothing.
///
/// The identity of a control is its authored key: DSL-built children keep it
/// in `_stableKey` and use `_name` for display text ("Browse"), while directly
/// constructed ones carry the key in `_name`.
template <typename T>
[[nodiscard]] T* findControlByKeySuffix(UIElement& root, std::string_view keySuffix)
{
    for (const auto& child : root.getChildren()) {
        if (!child) {
            continue;
        }
        const std::string& identity = child->_stableKey.empty() ? child->_name : child->_stableKey;
        if (identity.size() >= keySuffix.size() && identity.ends_with(keySuffix)) {
            if (auto* typed = dynamic_cast<T*>(child.get())) {
                return typed;
            }
        }
        if (auto* found = findControlByKeySuffix<T>(*child, keySuffix)) {
            return found;
        }
    }
    return nullptr;
}

[[nodiscard]] UITextField* assetPathField(UIElement& row)
{
    return findControlByKeySuffix<UITextField>(row, "_Path");
}

[[nodiscard]] UIButton* assetBrowseButton(UIElement& row)
{
    return findControlByKeySuffix<UIButton>(row, "_Browse");
}

[[nodiscard]] UIButton* assetLocateButton(UIElement& row)
{
    return findControlByKeySuffix<UIButton>(row, "_Locate");
}

[[nodiscard]] UIImage* assetPreviewImage(UIElement& row)
{
    return findControlByKeySuffix<UIImage>(row, "_Preview");
}

struct ValidationTestComponent
{
    float clamped = 5.0f;

    YA_REFLECT_BEGIN(ValidationTestComponent)
    YA_REFLECT_FIELD(clamped, .manipulate(0.0f, 10.0f, 0.5f))
    YA_REFLECT_END()
};

struct ColorTestComponent
{
    glm::vec3 tint{1.0f, 0.0f, 0.0f};
    glm::vec4 albedo{0.2f, 0.4f, 0.6f, 1.0f};
    glm::vec3 offset{1.0f, 2.0f, 3.0f};

    YA_REFLECT_BEGIN(ColorTestComponent)
    YA_REFLECT_FIELD(tint, .color())
    YA_REFLECT_FIELD(albedo, .color())
    YA_REFLECT_FIELD(offset)
    YA_REFLECT_END()
};

struct ContainerShapeTestComponent
{
    std::vector<float> values;

    YA_REFLECT_BEGIN(ContainerShapeTestComponent)
    YA_REFLECT_FIELD(values)
    YA_REFLECT_END()
};

TEST(EditorPropertyGraphTest, ReflectsTransformInDeclaredOrder)
{
    TransformComponent transform;
    auto graph = PropertyGraph::build(type_index_v<TransformComponent>, {&transform});

    ASSERT_EQ(graph.getNodes().size(), 3u);
    EXPECT_EQ(graph.getNodes()[0].name, "_position");
    EXPECT_EQ(graph.getNodes()[1].name, "_rotation");
    EXPECT_EQ(graph.getNodes()[2].name, "_scale");
    EXPECT_EQ(graph.getNodes()[0].displayName, "Position");
    EXPECT_TRUE(graph.getNodes()[0].bEditable);
}

TEST(EditorPropertyGraphTest, Vec3BindingReportsMixedAndWritesAllInstances)
{
    TransformComponent first;
    TransformComponent second;
    second._position.x = 3.0f;
    auto graph = PropertyGraph::build(type_index_v<TransformComponent>, {&first, &second});
    const PropertyNode* position = graph.find("_position");

    ASSERT_NE(position, nullptr);
    EXPECT_TRUE(position->binding.isMixed());
    EXPECT_TRUE(position->binding.set(glm::vec3{4.0f, 5.0f, 6.0f}));
    EXPECT_EQ(first._position, glm::vec3(4.0f, 5.0f, 6.0f));
    EXPECT_EQ(second._position, glm::vec3(4.0f, 5.0f, 6.0f));
}

TEST(EditorPropertyGraphTest, MultiInstanceWritePreflightsAllAddresses)
{
    TransformComponent first;
    const auto graph = PropertyGraph::build(type_index_v<TransformComponent>, {&first, nullptr});
    const PropertyNode* position = graph.find("_position");

    ASSERT_NE(position, nullptr);
    EXPECT_FALSE(position->binding.set(glm::vec3{4.0f, 5.0f, 6.0f}));
    EXPECT_EQ(first._position, (glm::vec3{0.0f, 0.0f, 0.0f}));
}

TEST(EditorPropertyGraphTest, PropertyHandleRefreshesResolvedTopLevelInstance)
{
    TransformComponent first;
    TransformComponent replacement;
    void* current = &first;
    const auto graph = PropertyGraph::build(type_index_v<TransformComponent>, {current});
    const PropertyNode* position = graph.find("_position");

    ASSERT_NE(position, nullptr);
    PropertyHandle binding = position->binding;
    binding.setInstanceResolvers({[&current]() { return current; }});

    current = &replacement;
    EXPECT_TRUE(binding.set(glm::vec3{4.0f, 5.0f, 6.0f}));
    EXPECT_EQ(first._position, (glm::vec3{0.0f, 0.0f, 0.0f}));
    EXPECT_EQ(replacement._position, (glm::vec3{4.0f, 5.0f, 6.0f}));
}

TEST(EditorPropertyGraphTest, MultiInstanceContainerMutationPreflightsShape)
{
    std::vector<float> firstValues{1.0f, 2.0f};
    std::vector<float> secondValues{3.0f};

    ContainerShapeTestComponent first{firstValues};
    ContainerShapeTestComponent second{secondValues};

    const auto graph = PropertyGraph::build(type_index_v<ContainerShapeTestComponent>, {&first, &second});
    const PropertyNode* values = graph.find("values");
    ASSERT_NE(values, nullptr);
    EXPECT_FALSE(values->binding.removeAtIndex(1));
    EXPECT_EQ(first.values.size(), 2u);
    EXPECT_EQ(second.values.size(), 1u);
}

TEST(EditorPropertyGraphTest, AutoPropertySectionMaterializesVec3RowsOnce)
{
    TransformComponent transform;
    auto graph = PropertyGraph::build(type_index_v<TransformComponent>, {&transform});
    auto section = std::make_shared<EditorAutoPropertySection>("AutoTransform", std::move(graph));
    WidgetTree tree({.width = 320, .height = 200});

    ASSERT_TRUE(tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), section).valid());
    ASSERT_EQ(section->getChildren().size(), 1u);
    EXPECT_EQ(section->getChildren()[0]->getChildren().size(), 3u);

    tree.detach(*section);
    ASSERT_TRUE(tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), section).valid());
    EXPECT_EQ(section->getChildren().size(), 1u);
    EXPECT_EQ(section->getChildren()[0]->getChildren().size(), 3u);
}

TEST(EditorPropertyGraphTest, TransformProjectionCustomizesDisplayNamesWithoutChangingGraphShape)
{
    TransformComponent transform;
    auto graph = PropertyGraph::project(type_index_v<TransformComponent>, {&transform});

    ASSERT_EQ(graph.getNodes().size(), 3u);
    EXPECT_TRUE(graph.hasRetainedEditors());
    EXPECT_EQ(graph.find("_position")->displayName, "Position");
    EXPECT_EQ(graph.find("_rotation")->displayName, "Rotation");
    EXPECT_EQ(graph.find("_scale")->displayName, "Scale");
}

TEST(EditorPropertyGraphTest, PropertyLabelFromPathUsesLeafNameAndParentGroup)
{
    const FPropertyLabel visible = propertyLabelFromPath("bVisible");
    EXPECT_EQ(visible.displayName, "Visible");
    EXPECT_TRUE(visible.group.empty());

    const FPropertyLabel nested = propertyLabelFromPath("image.uvScale");
    EXPECT_EQ(nested.group, "Image");
    EXPECT_EQ(nested.displayName, "Uv Scale");

    const FPropertyLabel enable = propertyLabelFromPath("image.bEnable");
    EXPECT_EQ(enable.group, "Image");
    EXPECT_EQ(enable.displayName, "Enable");

    const FPropertyLabel indexed = propertyLabelFromPath("cubemapSource.files[0]");
    EXPECT_EQ(indexed.group, "Cubemap Source");
    EXPECT_EQ(indexed.displayName, "Files [0]");

    const FPropertyLabel sampler = propertyLabelFromPath("diffuseSlot.samplerConfig.filterMode");
    EXPECT_EQ(sampler.group, "Diffuse Slot / Sampler Config");
    EXPECT_EQ(sampler.displayName, "Filter Mode");
}

struct NestedInspectorComponent
{
    struct Image
    {
        bool bEnable = true;
        float uvScale = 1.0f;

        YA_REFLECT_BEGIN(Image)
        YA_REFLECT_FIELD(bEnable)
        YA_REFLECT_FIELD(uvScale)
        YA_REFLECT_END()
    };

    bool bVisible = true;
    Image image;

    YA_REFLECT_BEGIN(NestedInspectorComponent)
    YA_REFLECT_FIELD(bVisible)
    YA_REFLECT_FIELD(image)
    YA_REFLECT_END()
};

TEST(EditorPropertyGraphTest, AutoPropertySectionInsertsGroupHeaderForNestedFields)
{
    NestedInspectorComponent value;
    auto graph = PropertyGraph::build(type_index_v<NestedInspectorComponent>, {&value});
    ASSERT_EQ(graph.find("bVisible")->displayName, "Visible");
    ASSERT_EQ(graph.find("image.uvScale")->group, "Image");

    auto section = std::make_shared<EditorAutoPropertySection>("AutoNested", std::move(graph));
    WidgetTree tree({.width = 360, .height = 220});
    ASSERT_TRUE(tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), section).valid());
    ASSERT_EQ(section->getChildren()[0]->getChildren().size(), 2u);

    auto* group = dynamic_cast<UIExpander*>(section->getChildren()[0]->getChildren()[1].get());
    ASSERT_NE(group, nullptr);
    EXPECT_EQ(group->getTitle(), "Image");
    EXPECT_TRUE(group->isExpanded());
    EXPECT_EQ(group->getChildren().size(), 2u);

    auto* visibleLabel = dynamic_cast<UIText*>(section->getChildren()[0]->getChildren()[0]->getChildren()[0].get());
    ASSERT_NE(visibleLabel, nullptr);
    EXPECT_EQ(visibleLabel->getText(), "Visible");

    tree.detach(*section);
}

struct DeepNestedInspectorComponent
{
    struct DeepNestedSamplerConfig
    {
        int filterMode = 0;

        YA_REFLECT_BEGIN(DeepNestedSamplerConfig)
        YA_REFLECT_FIELD(filterMode)
        YA_REFLECT_END()
    };

    struct Slot
    {
        float uvScale = 1.0f;
        DeepNestedSamplerConfig samplerConfig;

        YA_REFLECT_BEGIN(Slot)
        YA_REFLECT_FIELD(uvScale)
        YA_REFLECT_FIELD(samplerConfig)
        YA_REFLECT_END()
    };

    Slot diffuseSlot;

    YA_REFLECT_BEGIN(DeepNestedInspectorComponent)
    YA_REFLECT_FIELD(diffuseSlot)
    YA_REFLECT_END()
};

TEST(EditorPropertyGraphTest, AutoPropertySectionNestsGroupHeadersByPath)
{
    DeepNestedInspectorComponent value;
    auto graph = PropertyGraph::build(type_index_v<DeepNestedInspectorComponent>, {&value});
    ASSERT_EQ(graph.find("diffuseSlot.uvScale")->group, "Diffuse Slot");
    ASSERT_EQ(graph.find("diffuseSlot.samplerConfig.filterMode")->group, "Diffuse Slot / Sampler Config");

    auto section = std::make_shared<EditorAutoPropertySection>("AutoDeepNested", std::move(graph));
    WidgetTree tree({.width = 360, .height = 280});
    ASSERT_TRUE(tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), section).valid());

    auto* slotGroup = dynamic_cast<UIExpander*>(section->getChildren()[0]->getChildren()[0].get());
    ASSERT_NE(slotGroup, nullptr);
    EXPECT_EQ(slotGroup->getTitle(), "Diffuse Slot");
    ASSERT_EQ(slotGroup->getChildren().size(), 2u);

    auto* samplerGroup = dynamic_cast<UIExpander*>(slotGroup->getChildren()[1].get());
    ASSERT_NE(samplerGroup, nullptr);
    EXPECT_EQ(samplerGroup->getTitle(), "Sampler Config");
    EXPECT_EQ(samplerGroup->getChildren().size(), 1u);

    tree.detach(*section);
}

TEST(EditorPropertyGraphTest, NestedBindingReplaysOwnerPathAfterRootReplacement)
{
    NestedInspectorComponent first;
    NestedInspectorComponent replacement;
    void* current = &first;
    auto graph = PropertyGraph::build(type_index_v<NestedInspectorComponent>, {current});
    PropertyNode* scale = graph.find("image.uvScale");

    ASSERT_NE(scale, nullptr);
    scale->binding.setInstanceResolvers({[&current]() { return current; }});
    current = &replacement;

    EXPECT_TRUE(scale->binding.set(4.0f));
    EXPECT_FLOAT_EQ(first.image.uvScale, 1.0f);
    EXPECT_FLOAT_EQ(replacement.image.uvScale, 4.0f);
}

TEST(EditorPropertyGraphTest, ProjectInstallsTransformSettersThatMarkDirty)
{
    TransformComponent transform;
    transform.clearLocalDirty();
    auto built = PropertyGraph::build(type_index_v<TransformComponent>, {&transform});
    ASSERT_TRUE(built.find("_position")->binding.set(glm::vec3{1.0f, 2.0f, 3.0f}));
    EXPECT_EQ(transform._position, glm::vec3(1.0f, 2.0f, 3.0f));
    EXPECT_FALSE(transform.isLocalDirty());

    transform.clearLocalDirty();
    auto projected = PropertyGraph::project(type_index_v<TransformComponent>, {&transform});
    ASSERT_TRUE(projected.find("_position")->binding.set(glm::vec3{4.0f, 5.0f, 6.0f}));
    EXPECT_EQ(transform.getPosition(), glm::vec3(4.0f, 5.0f, 6.0f));
    EXPECT_TRUE(transform.isLocalDirty());
}

TEST(EditorPropertyGraphTest, AutoPropertySectionDragMergeUndoesToPreDragValue)
{
    TransformComponent transform;
    auto graph = PropertyGraph::project(type_index_v<TransformComponent>, {&transform});
    UndoStack stack;
    auto section = std::make_shared<EditorAutoPropertySection>("AutoTransform", std::move(graph), &stack);
    WidgetTree tree({.width = 320, .height = 200});
    ASSERT_TRUE(tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), section).valid());

    ASSERT_EQ(section->getChildren().size(), 1u);
    ASSERT_FALSE(section->getChildren()[0]->getChildren().empty());
    const UIElementRef& row = section->getChildren()[0]->getChildren()[0];
    ASSERT_GE(row->getChildren().size(), 2u);
    auto* drag = dynamic_cast<UIDragFloat*>(row->getChildren()[1].get());
    ASSERT_NE(drag, nullptr);

    if (drag->_onDragBegan) {
        drag->_onDragBegan();
    }
    drag->setValue(1.0f);
    drag->setValue(4.0f);
    drag->setValue(8.0f);
    if (drag->_onDragEnded) {
        drag->_onDragEnded();
    }

    EXPECT_EQ(transform.getPosition().x, 8.0f);
    EXPECT_TRUE(transform.isLocalDirty());
    EXPECT_EQ(stack.undoCount(), 1u);
    EXPECT_TRUE(stack.undo());
    EXPECT_EQ(transform.getPosition().x, 0.0f);
    EXPECT_TRUE(stack.redo());
    EXPECT_EQ(transform.getPosition().x, 8.0f);

    tree.detach(*section);
}

TEST(EditorPropertyGraphTest, MixedVec3ShowsDashWritesAllAndUndoRestoresEach)
{
    TransformComponent first;
    TransformComponent second;
    second._position.x = 3.0f;
    auto graph = PropertyGraph::project(type_index_v<TransformComponent>, {&first, &second});
    ASSERT_TRUE(graph.find("_position")->binding.isMixed());
    EXPECT_TRUE(graph.find("_position")->binding.isMixedVec3Axis(0));
    EXPECT_FALSE(graph.find("_position")->binding.isMixedVec3Axis(1));

    UndoStack stack;
    auto section = std::make_shared<EditorAutoPropertySection>("AutoTransform", std::move(graph), &stack);
    WidgetTree tree({.width = 320, .height = 200});
    ASSERT_TRUE(tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), section).valid());
    section->sync(tree);

    const UIElementRef& row = section->getChildren()[0]->getChildren()[0];
    auto* dragX = dynamic_cast<UIDragFloat*>(row->getChildren()[1].get());
    auto* dragY = dynamic_cast<UIDragFloat*>(row->getChildren()[2].get());
    ASSERT_NE(dragX, nullptr);
    ASSERT_NE(dragY, nullptr);
    EXPECT_TRUE(dragX->isMixed());
    EXPECT_FALSE(dragY->isMixed());

    dragX->setValue(9.0f);
    EXPECT_EQ(first.getPosition().x, 9.0f);
    EXPECT_EQ(second.getPosition().x, 9.0f);
    EXPECT_FALSE(dragX->isMixed());

    EXPECT_TRUE(stack.undo());
    EXPECT_EQ(first.getPosition().x, 0.0f);
    EXPECT_EQ(second.getPosition().x, 3.0f);

    tree.detach(*section);
}

TEST(EditorPropertyGraphTest, PropertyHandleReportsRangeValidationError)
{
    ValidationTestComponent value{.clamped = 12.0f};
    auto graph = PropertyGraph::build(type_index_v<ValidationTestComponent>, {&value});
    const PropertyNode* node = graph.find("clamped");
    ASSERT_NE(node, nullptr);
    EXPECT_FALSE(node->binding.validationError().empty());

    value.clamped = 4.0f;
    EXPECT_TRUE(node->binding.validationError().empty());
}

TEST(EditorPropertyGraphTest, AutoPropertySectionShowsValidationErrorState)
{
    ValidationTestComponent value{.clamped = 12.0f};
    auto graph = PropertyGraph::build(type_index_v<ValidationTestComponent>, {&value});
    auto section = std::make_shared<EditorAutoPropertySection>("Validation", std::move(graph));
    WidgetTree tree({.width = 320, .height = 200});
    ASSERT_TRUE(tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), section).valid());
    section->sync(tree);

    const UIElementRef& row = section->getChildren()[0]->getChildren()[0];
    auto* drag = dynamic_cast<UIDragFloat*>(row->getChildren()[1].get());
    ASSERT_NE(drag, nullptr);
    EXPECT_TRUE(drag->hasError());
    EXPECT_FLOAT_EQ(drag->_min, 0.0f);
    EXPECT_FLOAT_EQ(drag->_max, 10.0f);

    value.clamped = 4.0f;
    section->sync(tree);
    EXPECT_FALSE(drag->hasError());

    tree.detach(*section);
}

TEST(EditorPropertyGraphTest, EnumPropertyBindsComboAndWritesAllInstances)
{
    PhysicsBodyComponent first;
    PhysicsBodyComponent second;
    second._shape = PhysicsBodyShape::Sphere;
    auto graph = PropertyGraph::build(type_index_v<PhysicsBodyComponent>, {&first, &second});
    const PropertyNode* shape = graph.find("_shape");
    ASSERT_NE(shape, nullptr);
    EXPECT_TRUE(shape->binding.isEnum());
    EXPECT_TRUE(shape->binding.isMixed());
    EXPECT_TRUE(graph.hasRetainedEditors());

    std::vector<std::string> labels;
    ASSERT_TRUE(shape->binding.enumLabels(labels));
    EXPECT_EQ(labels, (std::vector<std::string>{"Box", "Sphere"}));

    ASSERT_TRUE(shape->binding.setEnumByIndex(1));
    EXPECT_EQ(first._shape, PhysicsBodyShape::Sphere);
    EXPECT_EQ(second._shape, PhysicsBodyShape::Sphere);
}

TEST(EditorPropertyGraphTest, AutoPropertySectionEnumShowsMixedAndUndoRestoresEach)
{
    PhysicsBodyComponent first;
    PhysicsBodyComponent second;
    second._shape = PhysicsBodyShape::Sphere;
    auto graph = PropertyGraph::build(type_index_v<PhysicsBodyComponent>, {&first, &second});
    UndoStack stack;
    auto section = std::make_shared<EditorAutoPropertySection>("AutoPhysics", std::move(graph), &stack);
    WidgetTree tree({.width = 320, .height = 200});
    ASSERT_TRUE(tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), section).valid());
    section->sync(tree);

    const UIElementRef& row = section->getChildren()[0]->getChildren()[0];
    auto* combo = dynamic_cast<UIComboBox*>(row->getChildren()[1].get());
    ASSERT_NE(combo, nullptr);
    EXPECT_TRUE(combo->isMixed());

    combo->select(0);
    EXPECT_EQ(first._shape, PhysicsBodyShape::Box);
    EXPECT_EQ(second._shape, PhysicsBodyShape::Box);
    EXPECT_FALSE(combo->isMixed());

    EXPECT_TRUE(stack.undo());
    EXPECT_EQ(first._shape, PhysicsBodyShape::Box);
    EXPECT_EQ(second._shape, PhysicsBodyShape::Sphere);

    tree.detach(*section);
}

TEST(EditorPropertyGraphTest, ColorPropertyReadsVec3AndVec4ThroughPropertyHandle)
{
    ColorTestComponent value;
    auto graph = PropertyGraph::build(type_index_v<ColorTestComponent>, {&value});
    const PropertyNode* tint = graph.find("tint");
    const PropertyNode* albedo = graph.find("albedo");
    const PropertyNode* offset = graph.find("offset");
    ASSERT_NE(tint, nullptr);
    ASSERT_NE(albedo, nullptr);
    ASSERT_NE(offset, nullptr);
    EXPECT_TRUE(tint->bColor);
    EXPECT_TRUE(albedo->bColor);
    EXPECT_FALSE(offset->bColor);
    EXPECT_TRUE(tint->binding.isColor());
    EXPECT_TRUE(albedo->binding.isColor());

    glm::vec4 tintColor{};
    glm::vec4 albedoColor{};
    ASSERT_TRUE(tint->binding.tryGetColor(tintColor));
    ASSERT_TRUE(albedo->binding.tryGetColor(albedoColor));
    EXPECT_EQ(tintColor, glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
    EXPECT_EQ(albedoColor, glm::vec4(0.2f, 0.4f, 0.6f, 1.0f));

    ASSERT_TRUE(tint->binding.setColor(glm::vec4(0.0f, 1.0f, 0.0f, 1.0f)));
    EXPECT_EQ(value.tint, glm::vec3(0.0f, 1.0f, 0.0f));
    EXPECT_TRUE(graph.hasRetainedEditors());
}

TEST(EditorPropertyGraphTest, AutoPropertySectionColorShowsMixedAndUndoRestoresEach)
{
    ColorTestComponent first;
    ColorTestComponent second;
    second.tint = glm::vec3(0.0f, 1.0f, 0.0f);
    auto graph = PropertyGraph::build(type_index_v<ColorTestComponent>, {&first, &second});
    UndoStack stack;
    auto section = std::make_shared<EditorAutoPropertySection>("AutoColor", std::move(graph), &stack);
    WidgetTree tree({.width = 320, .height = 200});
    ASSERT_TRUE(tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), section).valid());
    section->sync(tree);

    const UIElementRef& tintRow = section->getChildren()[0]->getChildren()[0];
    auto* tintEdit = dynamic_cast<UIColorEdit*>(tintRow->getChildren()[1].get());
    ASSERT_NE(tintEdit, nullptr);
    auto* tintRowBox = dynamic_cast<UIContainer*>(tintRow.get());
    ASSERT_NE(tintRowBox, nullptr);
    const UIBoxSlot* colorSlot = tintRowBox->getBoxSlot(*tintEdit);
    ASSERT_NE(colorSlot, nullptr);
    EXPECT_EQ(colorSlot->getPreferredSize().y, editor_density::kColorRowHeight);
    EXPECT_EQ(colorSlot->getSizeRule(), EUIBoxSlotSizeRule::Fill);
    EXPECT_TRUE(tintEdit->isMixed());

    tintEdit->setColor(glm::vec4(0.0f, 0.0f, 1.0f, 1.0f));
    EXPECT_EQ(first.tint, glm::vec3(0.0f, 0.0f, 1.0f));
    EXPECT_EQ(second.tint, glm::vec3(0.0f, 0.0f, 1.0f));
    EXPECT_FALSE(tintEdit->isMixed());

    EXPECT_TRUE(stack.undo());
    EXPECT_EQ(first.tint, glm::vec3(1.0f, 0.0f, 0.0f));
    EXPECT_EQ(second.tint, glm::vec3(0.0f, 1.0f, 0.0f));

    tree.detach(*section);
}

TEST(EditorPropertyGraphTest, RecursiveProjectionFlattensNestedMaterialPropertiesAndInstallsChangeHooks)
{
    PBRMaterialComponent material;

    auto graph = PropertyGraph::project(type_index_v<PBRMaterialComponent>, {&material});
    PropertyNode* albedo = graph.find("_params.albedo");
    PropertyNode* metallic = graph.find("_params.metallic");
    PropertyNode* albedoSlot = graph.find("_albedoSlot.textureRef");
    ASSERT_NE(albedo, nullptr);
    ASSERT_NE(metallic, nullptr);
    ASSERT_NE(albedoSlot, nullptr);
    EXPECT_TRUE(graph.hasRetainedEditors());
    EXPECT_EQ(albedo->displayName, "Albedo");
    EXPECT_EQ(albedo->group, "Params");
    EXPECT_EQ(albedoSlot->displayName, "Texture Ref");
    EXPECT_EQ(albedoSlot->group, "Albedo Slot");

    EXPECT_TRUE(albedo->binding.setColor(glm::vec4(0.2f, 0.3f, 0.4f, 1.0f)));
    EXPECT_EQ(material.getParams().albedo, glm::vec3(0.2f, 0.3f, 0.4f));

    int changeHookCount = 0;
    metallic->binding.setChangeHook([&changeHookCount]() { ++changeHookCount; });
    EXPECT_TRUE(metallic->binding.set(0.7f));
    EXPECT_FLOAT_EQ(material.getParams().metallic, 0.7f);
    EXPECT_EQ(changeHookCount, 1);

    EXPECT_TRUE(albedoSlot->binding.setAssetPath(canonicalizeAssetPath("Content/Textures/Nested.png")));
    EXPECT_EQ(material.getTextureSlot(EPBRMaterialTextureSlot::Albedo)->textureRef.getPath(), canonicalizeAssetPath("Content/Textures/Nested.png"));
}

TEST(EditorPropertyGraphTest, TerrainVec2AndIntegerPropertiesSupportMixedEditingAndUndo)
{
    TerrainComponent first;
    TerrainComponent second;
    second._size.x = 256.0f;
    second._gridResolution = 256;

    auto graph = PropertyGraph::project(type_index_v<TerrainComponent>, {&first, &second});
    const PropertyNode* size = graph.find("_size");
    const PropertyNode* resolution = graph.find("_gridResolution");
    ASSERT_NE(size, nullptr);
    ASSERT_NE(resolution, nullptr);
    EXPECT_TRUE(graph.hasRetainedEditors());
    EXPECT_TRUE(size->binding.isMixedVecAxis(0, 2));
    EXPECT_TRUE(resolution->binding.isMixed());

    UndoStack stack;
    auto section = std::make_shared<EditorAutoPropertySection>("AutoTerrain", std::move(graph), &stack);
    WidgetTree tree({.width = 360, .height = 220});
    ASSERT_TRUE(tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), section).valid());
    section->sync(tree);

    const UIElementRef& sizeRow = section->getChildren()[0]->getChildren()[1];
    auto* sizeX = dynamic_cast<UIDragFloat*>(sizeRow->getChildren()[1].get());
    auto* sizeY = dynamic_cast<UIDragFloat*>(sizeRow->getChildren()[2].get());
    ASSERT_NE(sizeX, nullptr);
    ASSERT_NE(sizeY, nullptr);
    EXPECT_TRUE(sizeX->isMixed());
    EXPECT_FALSE(sizeY->isMixed());

    sizeX->setValue(512.0f);
    EXPECT_EQ(first._size.x, 512.0f);
    EXPECT_EQ(second._size.x, 512.0f);
    EXPECT_TRUE(stack.undo());
    EXPECT_EQ(first._size.x, 100.0f);
    EXPECT_EQ(second._size.x, 256.0f);

    section->sync(tree);
    const UIElementRef& resolutionRow = section->getChildren()[0]->getChildren()[4];
    auto* resolutionDrag = dynamic_cast<UIDragFloat*>(resolutionRow->getChildren()[1].get());
    ASSERT_NE(resolutionDrag, nullptr);
    EXPECT_TRUE(resolutionDrag->isMixed());

    resolutionDrag->setValue(384.0f);
    EXPECT_EQ(first._gridResolution, 384u);
    EXPECT_EQ(second._gridResolution, 384u);
    EXPECT_TRUE(stack.undo());
    EXPECT_EQ(first._gridResolution, 128u);
    EXPECT_EQ(second._gridResolution, 256u);

    tree.detach(*section);
}

// Inspector error display reads only the slot state, so the slot needs no
// texture behind it.
AssetHandle<Texture> textureSlotInState(EAssetSlotState state)
{
    auto slot   = std::make_shared<AssetSlot<Texture>>();
    slot->state = state;
    return slot;
}

struct AssetRefTestComponent
{
    TextureRef albedo{"Content/Textures/Albedo.png"};
    ModelRef model{"Content/Models/Test.glb"};

    YA_REFLECT_BEGIN(AssetRefTestComponent)
    YA_REFLECT_FIELD(albedo)
    YA_REFLECT_FIELD(model)
    YA_REFLECT_END()
};

TEST(EditorPropertyGraphTest, AssetRefPropertyHandleReadsWritesMixedAndResolveError)
{
    AssetRefTestComponent first;
    AssetRefTestComponent second;
    second.model.setPath("Content/Models/Other.glb");
    auto graph = PropertyGraph::build(type_index_v<AssetRefTestComponent>, {&first, &second});
    const PropertyNode* model = graph.find("model");
    ASSERT_NE(model, nullptr);
    EXPECT_TRUE(model->binding.isAssetRef());
    const std::optional<AssetTypeDesc> modelDesc = model->binding.assetTypeDesc();
    ASSERT_TRUE(modelDesc.has_value());
    EXPECT_EQ(modelDesc->refType, ya::type_index_v<ModelRef>);
    EXPECT_TRUE(model->binding.isMixed());
    EXPECT_TRUE(graph.hasRetainedEditors());

    std::string path;
    ASSERT_TRUE(model->binding.tryGetAssetPath(path));
    EXPECT_EQ(path, "Content/Models/Test.glb");
    ASSERT_TRUE(model->binding.setAssetPath(canonicalizeAssetPath("Content/Models/Shared.glb")));
    EXPECT_EQ(first.model.getPath(), canonicalizeAssetPath("Content/Models/Shared.glb"));
    EXPECT_EQ(second.model.getPath(), canonicalizeAssetPath("Content/Models/Shared.glb"));

    first.albedo._handle = textureSlotInState(EAssetSlotState::Failed);
    EXPECT_TRUE(graph.find("albedo")->binding.hasAssetResolveError());
}

TEST(EditorPropertyGraphTest, AutoPropertySectionAssetPathCommitBrowseAndUndo)
{
    AssetRefTestComponent value;
    auto graph = PropertyGraph::build(type_index_v<AssetRefTestComponent>, {&value});
    UndoStack stack;
    type_index_t requestedType = ya::type_index_v<TextureRef>;
    std::string requestedPath;
    std::string revealedPath;
    auto section = std::make_shared<EditorAutoPropertySection>(
        "AutoAsset",
        std::move(graph),
        &stack,
        std::string{},
        [&](type_index_t refType, std::string currentPath, std::function<void(std::string)> onPicked) {
            requestedType = refType;
            requestedPath = currentPath;
            onPicked("Content/Textures/Picked.png");
        },
        [&](std::string path) { revealedPath = std::move(path); });
    WidgetTree tree({.width = 360, .height = 220});
    ASSERT_TRUE(tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), section).valid());
    section->sync(tree);

    const UIElementRef& modelRow = section->getChildren()[0]->getChildren()[1];
    auto* pathField = assetPathField(*modelRow);
    auto* browse = assetBrowseButton(*modelRow);
    auto* locate = assetLocateButton(*modelRow);
    ASSERT_NE(pathField, nullptr);
    ASSERT_NE(browse, nullptr);
    ASSERT_NE(locate, nullptr);
    EXPECT_EQ(pathField->getText(), "Content/Models/Test.glb");

    pathField->setText("Content/Models/Typed.glb");
    if (pathField->_onCommit) {
        pathField->_onCommit(pathField->getText());
    }
    EXPECT_EQ(value.model.getPath(), canonicalizeAssetPath("Content/Models/Typed.glb"));

    browse->onClicked.broadcast();
    EXPECT_EQ(requestedType, ya::type_index_v<ModelRef>);
    EXPECT_EQ(requestedPath, "Content/Models/Typed.glb");
    EXPECT_EQ(value.model.getPath(), canonicalizeAssetPath("Content/Textures/Picked.png"));

    locate->onClicked.broadcast();
    EXPECT_EQ(revealedPath, "Content/Textures/Picked.png");

    EXPECT_TRUE(stack.undo());
    EXPECT_EQ(value.model.getPath(), canonicalizeAssetPath("Content/Models/Typed.glb"));
    EXPECT_TRUE(stack.undo());
    EXPECT_EQ(value.model.getPath(), canonicalizeAssetPath("Content/Models/Test.glb"));

    tree.detach(*section);
}

TEST(EditorPropertyGraphTest, AutoPropertySectionAssetShowsResolveErrorState)
{
    AssetRefTestComponent value;
    value.albedo._handle = textureSlotInState(EAssetSlotState::Failed);
    auto graph = PropertyGraph::build(type_index_v<AssetRefTestComponent>, {&value});
    auto section = std::make_shared<EditorAutoPropertySection>("AutoAssetError", std::move(graph));
    WidgetTree tree({.width = 360, .height = 220});
    ASSERT_TRUE(tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), section).valid());
    section->sync(tree);

    const UIElementRef& albedoRow = section->getChildren()[0]->getChildren()[0];
    auto* pathField = assetPathField(*albedoRow);
    ASSERT_NE(pathField, nullptr);
    EXPECT_TRUE(pathField->hasError());

    value.albedo._handle = textureSlotInState(EAssetSlotState::Ready);
    section->sync(tree);
    EXPECT_FALSE(pathField->hasError());

    tree.detach(*section);
}

struct SequenceTestComponent
{
    std::array<std::string, 2> files{"posx.hdr", "negx.hdr"};

    YA_REFLECT_BEGIN(SequenceTestComponent)
    YA_REFLECT_FIELD(files)
    YA_REFLECT_END()
};

TEST(EditorPropertyGraphTest, SequenceLeavesBindIndexedPathsAndWriteElements)
{
    SequenceTestComponent first;
    SequenceTestComponent second;
    second.files[0] = "other.hdr";

    auto graph = PropertyGraph::build(type_index_v<SequenceTestComponent>, {&first, &second});
    const PropertyNode* face0 = graph.find("files[0]");
    const PropertyNode* face1 = graph.find("files[1]");
    ASSERT_NE(face0, nullptr);
    ASSERT_NE(face1, nullptr);
    EXPECT_EQ(face0->valueType, type_index_v<std::string>);
    EXPECT_EQ(face0->displayName, "Files [0]");
    EXPECT_TRUE(face0->binding.isMixed());
    EXPECT_FALSE(face1->binding.isMixed());

    std::string value;
    ASSERT_TRUE(face0->binding.tryGet(value));
    EXPECT_EQ(value, "posx.hdr");
    EXPECT_TRUE(face0->binding.set(std::string{"front.hdr"}));
    EXPECT_EQ(first.files[0], "front.hdr");
    EXPECT_EQ(second.files[0], "front.hdr");
    EXPECT_EQ(first.files[1], "negx.hdr");
    EXPECT_EQ(second.files[1], "negx.hdr");
}

TEST(EditorPropertyGraphTest, AutoPropertySectionSequenceStringUndoRestoresEach)
{
    SequenceTestComponent first;
    SequenceTestComponent second;
    second.files[0] = "other.hdr";

    auto graph = PropertyGraph::build(type_index_v<SequenceTestComponent>, {&first, &second});
    UndoStack stack;
    auto section = std::make_shared<EditorAutoPropertySection>("AutoSequence", std::move(graph), &stack);
    WidgetTree tree({.width = 360, .height = 200});
    ASSERT_TRUE(tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), section).valid());
    ASSERT_EQ(section->getChildren().size(), 1u);
    ASSERT_EQ(section->getChildren()[0]->getChildren().size(), 2u);

    const UIElementRef& row = section->getChildren()[0]->getChildren()[0];
    auto* field = dynamic_cast<UITextField*>(row->getChildren()[1].get());
    ASSERT_NE(field, nullptr);
    field->setText("front.hdr");
    if (field->_onCommit) {
        field->_onCommit(field->getText());
    }

    EXPECT_EQ(first.files[0], "front.hdr");
    EXPECT_EQ(second.files[0], "front.hdr");
    EXPECT_EQ(stack.undoCount(), 1u);
    EXPECT_TRUE(stack.undo());
    EXPECT_EQ(first.files[0], "posx.hdr");
    EXPECT_EQ(second.files[0], "other.hdr");
    EXPECT_TRUE(stack.redo());
    EXPECT_EQ(first.files[0], "front.hdr");
    EXPECT_EQ(second.files[0], "front.hdr");

    tree.detach(*section);
}

TEST(EditorPropertyGraphTest, SkyboxCubemapFilesExpandAsIndexedStringLeaves)
{
    SkyboxComponent skybox;
    skybox.cubemapSource.files[0] = "px.hdr";
    auto graph = PropertyGraph::build(type_index_v<SkyboxComponent>, {&skybox});
    const PropertyNode* face0 = graph.find("cubemapSource.files[0]");
    const PropertyNode* face5 = graph.find("cubemapSource.files[5]");
    ASSERT_NE(face0, nullptr);
    ASSERT_NE(face5, nullptr);
    EXPECT_EQ(face0->valueType, type_index_v<std::string>);
    EXPECT_EQ(face0->displayName, "Files [0]");
    EXPECT_EQ(face0->group, "Cubemap Source");

    std::string value;
    ASSERT_TRUE(face0->binding.tryGet(value));
    EXPECT_EQ(value, "px.hdr");
    EXPECT_TRUE(face0->binding.set(std::string{"front.hdr"}));
    EXPECT_EQ(skybox.cubemapSource.files[0], "front.hdr");
    EXPECT_TRUE(skybox.cubemapSource.files[1].empty());
}

struct DynamicSequenceComponent
{
    std::vector<std::string> tags{"alpha", "beta"};

    YA_REFLECT_BEGIN(DynamicSequenceComponent)
    YA_REFLECT_FIELD(tags)
    YA_REFLECT_END()
};

struct MapComponent
{
    std::map<std::string, int> slots{{"sword", 2}, {"shield", 1}};

    YA_REFLECT_BEGIN(MapComponent)
    YA_REFLECT_FIELD(slots)
    YA_REFLECT_END()
};

TEST(EditorPropertyGraphTest, DynamicSequenceAddRemoveRebuildsRowsAndUndo)
{
    DynamicSequenceComponent value;
    auto graph = PropertyGraph::build(type_index_v<DynamicSequenceComponent>, {&value});
    ASSERT_NE(graph.find("tags"), nullptr);
    EXPECT_EQ(graph.find("tags")->kind, PropertyNode::Kind::Sequence);
    ASSERT_NE(graph.find("tags[0]"), nullptr);
    ASSERT_NE(graph.find("tags[1]"), nullptr);

    UndoStack stack;
    auto section = std::make_shared<EditorAutoPropertySection>("AutoTags", std::move(graph), &stack);
    WidgetTree tree({.width = 360, .height = 240});
    ASSERT_TRUE(tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), section).valid());
    ASSERT_EQ(section->getChildren()[0]->getChildren().size(), 3u);

    const UIElementRef& header = section->getChildren()[0]->getChildren()[0];
    auto* add = dynamic_cast<UIButton*>(header->getChildren()[1].get());
    ASSERT_NE(add, nullptr);
    add->onClicked.broadcast();
    EXPECT_EQ(value.tags.size(), 3u);
    EXPECT_EQ(section->getChildren()[0]->getChildren().size(), 4u);

    EXPECT_TRUE(stack.undo());
    EXPECT_EQ(value.tags.size(), 2u);

    tree.detach(*section);
}

TEST(EditorPropertyGraphTest, MapLeavesEditAndRemoveKeys)
{
    MapComponent value;
    auto graph = PropertyGraph::build(type_index_v<MapComponent>, {&value});
    ASSERT_NE(graph.find("slots"), nullptr);
    EXPECT_EQ(graph.find("slots")->kind, PropertyNode::Kind::Map);
    const PropertyNode* sword = graph.find("slots[\"sword\"]");
    ASSERT_NE(sword, nullptr);
    EXPECT_EQ(sword->valueType, type_index_v<int>);
    int64_t amount = 0;
    ASSERT_TRUE(sword->binding.tryGetInteger(amount));
    EXPECT_EQ(amount, 2);
    EXPECT_TRUE(sword->binding.setInteger(9));
    EXPECT_EQ(value.slots["sword"], 9);
    EXPECT_TRUE(sword->binding.removeMapKey());
    EXPECT_EQ(value.slots.count("sword"), 0u);
}

TEST(EditorPropertyGraphTest, TextureAssetRowShowsRetainedPreview)
{
    AssetRefTestComponent value;
    auto graph = PropertyGraph::build(type_index_v<AssetRefTestComponent>, {&value});
    auto section = std::make_shared<EditorAutoPropertySection>("AutoAssetPreview", std::move(graph));
    WidgetTree tree({.width = 360, .height = 220});
    FCanvasSlotArgs hostSlot;
    hostSlot.anchorMin = {0.0f, 0.0f};
    hostSlot.anchorMax = {1.0f, 1.0f};
    ASSERT_TRUE(tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), section, hostSlot).valid());
    section->sync(tree);

    const UIElementRef& albedoRow = section->getChildren()[0]->getChildren()[0];
    ASSERT_GE(albedoRow->getChildren().size(), 2u);
    auto* preview = assetPreviewImage(*albedoRow);
    ASSERT_NE(preview, nullptr);
    EXPECT_EQ(preview->_assetPath, "Content/Textures/Albedo.png");
    EXPECT_EQ(preview->getScaleMode(), EImageScaleMode::Contain);

    tree.layout();
    auto* pathField = assetPathField(*albedoRow);
    ASSERT_NE(pathField, nullptr);
    EXPECT_GT(pathField->_layoutRect.extent.x, editor_density::kAssetThumbSize);
    EXPECT_GT(preview->_layoutRect.pos.y, pathField->_layoutRect.pos.y + pathField->_layoutRect.extent.y - 1.0f);

    tree.detach(*section);
}

TEST(EditorPropertyGraphTest, EditorThemeBakesEditorTypeScaleOnOverlayKeys)
{
    auto theme = buildEditorTheme(true);
    ASSERT_TRUE(theme);

    auto editorField = theme->find<FTextFieldStyle>(editorStyle(StyleKey::TextField));
    ASSERT_TRUE(editorField);
    EXPECT_EQ(editorField->value().fontSize, editor_type::kBody);
    EXPECT_EQ(editorField->value().padding, editor_density::kFieldPadding);

    auto familyField = theme->find<FTextFieldStyle>(std::string(StyleKey::TextField));
    ASSERT_TRUE(familyField);
    EXPECT_EQ(familyField->value().fontSize, gui_type::kBody);

    auto muted = theme->find<FTextStyle>(std::string(StyleKey::TextMuted));
    ASSERT_TRUE(muted);
    EXPECT_EQ(muted->value().fontSize, editor_type::kBody);

    auto header = theme->find<FTextStyle>(std::string(StyleKey::TextHeader));
    ASSERT_TRUE(header);
    EXPECT_EQ(header->value().fontSize, editor_type::kHeader);

    auto drag = theme->find<FDragFloatStyle>(editorStyle(StyleKey::DragFloat));
    ASSERT_TRUE(drag);
    EXPECT_EQ(drag->value().fontSize, editor_type::kBody);
    EXPECT_EQ(drag->value().padding, editor_density::kFieldPadding);

    auto color = theme->find<FColorEditStyle>(editorStyle(StyleKey::ColorEdit));
    ASSERT_TRUE(color);
    EXPECT_EQ(color->value().fontSize, editor_type::kBody);
    EXPECT_EQ(color->value().padding, editor_density::kFieldPadding);
}

bool setEnumByLabel(const PropertyHandle& binding, std::string_view label)
{
    std::vector<std::string> labels;
    if (!binding.enumLabels(labels)) {
        return false;
    }
    const auto it = std::find(labels.begin(), labels.end(), label);
    if (it == labels.end()) {
        return false;
    }
    return binding.setEnumByIndex(static_cast<int>(it - labels.begin()));
}

TEST(EditorPropertyGraphTest, ProjectedMeshPrimitiveWriteInvalidatesResolvedCache)
{
    StaticMeshComponent mesh;
    mesh._mesh._bResolved  = true;
    mesh._mesh._cachedMesh = reinterpret_cast<Mesh*>(1);

    auto graph = PropertyGraph::project(type_index_v<StaticMeshComponent>, {&mesh});
    PropertyNode* primitive = graph.find("_mesh._primitiveGeometry");
    ASSERT_NE(primitive, nullptr);
    ASSERT_TRUE(primitive->binding.isEnum());

    ASSERT_TRUE(setEnumByLabel(primitive->binding, "Sphere"));
    EXPECT_EQ(mesh._mesh._primitiveGeometry, EPrimitiveGeometry::Sphere);
    EXPECT_FALSE(mesh.isResolved());
    EXPECT_EQ(mesh._mesh._cachedMesh, nullptr);
}

TEST(EditorPropertyGraphTest, ProjectedSkyboxAndTerrainWritesBumpAuthoringVersion)
{
    SkyboxComponent skybox;
    const uint64_t skyboxBefore = skybox.authoringVersion;
    auto skyboxGraph = PropertyGraph::project(type_index_v<SkyboxComponent>, {&skybox});
    PropertyNode* sourceType = skyboxGraph.find("sourceType");
    ASSERT_NE(sourceType, nullptr);
    ASSERT_TRUE(setEnumByLabel(sourceType->binding, "Cylindrical"));
    EXPECT_EQ(skybox.sourceType, ESkyboxSourceType::Cylindrical);
    EXPECT_GT(skybox.authoringVersion, skyboxBefore);

    TerrainComponent terrain;
    const uint64_t terrainBefore = terrain.getAuthoringVersion();
    auto terrainGraph = PropertyGraph::project(type_index_v<TerrainComponent>, {&terrain});
    PropertyNode* size = terrainGraph.find("_size");
    ASSERT_NE(size, nullptr);
    ASSERT_TRUE(size->binding.set(glm::vec2(50.0f, 75.0f)));
    EXPECT_EQ(terrain._size, glm::vec2(50.0f, 75.0f));
    EXPECT_GT(terrain.getAuthoringVersion(), terrainBefore);
}

} // namespace ya
