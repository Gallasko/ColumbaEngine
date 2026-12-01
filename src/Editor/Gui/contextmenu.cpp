#include "contextmenu.h"

#include <string>

#include "ECS/entitysystem.h"
#include "UI/sentencesystem.h"
#include "UI/textinput.h"
#include "2D/texture.h"
#include "Renderer/renderer.h"
#include "Scene/scenemanager.h"

#include "Helpers/tinyfiledialogs.h"

#include "2D/simple2dobject.h"

#include "inspector.h"

#include "Systems/coresystems.h"

namespace pg
{
    namespace
    {
        static constexpr char const * DOM = "Context Menu";
    }

namespace editor
{
    struct Noop {};

    ContextMenu::ContextMenu()
    {
        LOG_THIS_MEMBER(DOM);
    }

    ContextMenu::~ContextMenu()
    {
        LOG_THIS_MEMBER(DOM);
    }

    void ContextMenu::init()
    {
        LOG_THIS_MEMBER(DOM);

        auto themeManager = ecsRef->getSystem<ThemeSystem>();
        auto actionTab = makeEditorMenuBackground(ecsRef, themeManager, 1, 38);
        actionTab.get<PositionComponent>()->setZ(11);
        actionTab.attach<EntityName>("__ActionTab");

        auto windowEnt = ecsRef->getEntity("__MainWindow");
        auto windowUi = windowEnt->get<UiAnchor>();

        auto actionAnchor = actionTab.get<UiAnchor>();

        actionAnchor->setTopAnchor(windowUi->top);
        actionAnchor->setLeftAnchor(windowUi->left);
        actionAnchor->setRightAnchor(windowUi->right);

        auto file = makeEditorText(ecsRef, themeManager, 10.0f, 5.0f, 12.0f, "light", "Open", 0.5);
        ecsRef->attach<MouseLeftClickComponent>(file.entity, makeCallable<OpenFile>());

        auto save = makeEditorText(ecsRef, themeManager, 70.0f, 5.0f, 12.0f, "light", "Save", 0.5);
        ecsRef->attach<MouseLeftClickComponent>(save.entity, makeCallable<SaveFile>());

        parent = ecsRef->createEntity();
        parentPos = ecsRef->attach<PositionComponent>(parent);

        parentPos->setX(0);
        parentPos->setY(0);
        parentPos->setZ(12);
        parentPos->setWidth(200);
        parentPos->setHeight(200);

        parentUi = ecsRef->attach<UiAnchor>(parent);
        ecsRef->attach<MouseLeaveClickComponent>(parent, makeCallable<HideContextMenu>());

        auto backTexture = makeEditorPanel(ecsRef, themeManager, 1, 1);
        auto background = backTexture.entity;
        backgroundPos = backTexture.get<PositionComponent>();
        backgroundPos->setZ(10);
        backgroundC = backTexture.get<UiAnchor>();
        backgroundC->fillIn(parentUi);

        auto vLayout = makeVerticalLayout(ecsRef, 1, 1, 200, 200);
        auto layoutPos = vLayout.get<PositionComponent>();
        layoutPos->setZ(11);
        auto layoutAnchor = vLayout.get<UiAnchor>();
        // layoutAnchor->fillIn(parentUi);

        layoutAnchor->setTopAnchor(parentUi->top);
        layoutAnchor->setLeftAnchor(parentUi->left);
        layoutAnchor->setWidthConstrain(PosConstrain{parent.id, AnchorType::Width});
        layoutAnchor->setHeightConstrain(PosConstrain{parent.id, AnchorType::Height});

        auto layoutComp = vLayout.get<VerticalLayout>();

        layoutComp->spacing = 8.0f;

        layout = vLayout.entity;

        setContextList("Add Sprite", makeCallable<CreateElement>(UiComponentType::TEXTURE),
                       "Add Shape",  makeCallable<CreateElement>(UiComponentType::SHAPE2D),
                       "Add Text",   makeCallable<CreateElement>(UiComponentType::TTFTEXT));

        hide();
    }

    void ContextMenu::setContextList(const std::string& text, CallablePtr callable)
    {
        addItemInContextMenu(text, callable);
    }

    void ContextMenu::addItemInContextMenu(const std::string& text, CallablePtr callable)
    {
        auto themeManager = ecsRef->getSystem<ThemeSystem>();
        auto addItem = makeEditorText(ecsRef, themeManager, 0, 0, 11.0f, "light", text, 0.5);
        auto addItemEntity = addItem.entity;

        ecsRef->attach<MouseLeftClickComponent>(addItemEntity, callable);

        auto vLayout = layout->get<VerticalLayout>();

        vLayout->addEntity(addItemEntity);
    }

    void ContextMenu::hide()
    {
        LOG_THIS_MEMBER(DOM);

        parentPos->setVisibility(false);

        backgroundPos->setVisibility(false);

        layout->get<PositionComponent>()->setVisibility(false);
    }

    void ContextMenu::onProcessEvent(const ShowContextMenu& event)
    {
        LOG_THIS_MEMBER(DOM);

        LOG_INFO(DOM, "Show context menu");

        auto pos = event.inputHandler->getMousePos();

        parentPos->setVisibility(true);

        currentX = pos.x;
        currentY = pos.y;

        parentPos->setX(pos.x);
        parentPos->setY(pos.y);

        backgroundPos->setVisibility(true);

        layout->get<PositionComponent>()->setVisibility(true);
    }

    void ContextMenu::onProcessEvent(const HideContextMenu&)
    {
        LOG_THIS_MEMBER(DOM);

        LOG_INFO(DOM, "Hide context menu");

        hide();
    }

    void ContextMenu::onProcessEvent(const CreateElement& event)
    {
        const float x = currentX, y = currentY;

        EntityRef entity;
        std::string label;

        // A scene entity: what the runner draws as it is, styled by its own fields, not by the editor's theme
        switch (event.type)
        {
            case UiComponentType::TEXTURE:
            {
                auto sprite = makeUiTexture(ecsRef, 64.0f, 64.0f, "None");
                sprite.get<PositionComponent>()->setX(x);
                sprite.get<PositionComponent>()->setY(y);

                entity = sprite.entity;
                label = "Add sprite";
                break;
            }

            case UiComponentType::SHAPE2D:
            {
                auto shape = makeSimple2DShape(ecsRef, Shape2D::Square, 64.0f, 64.0f, {200.0f, 80.0f, 70.0f, 255.0f});
                shape.get<PositionComponent>()->setX(x);
                shape.get<PositionComponent>()->setY(y);

                entity = shape.entity;
                label = "Add shape";
                break;
            }

            case UiComponentType::TTFTEXT:
            {
                auto text = makeTTFText(ecsRef, x, y, 0.0f, "default", "New Text", 0.5f);

                entity = text.entity;
                label = "Add text";
                break;
            }

            default:
                hide();
                return;
        }

        ecsRef->attach<SceneElement>(entity);
        ecsRef->attach<EntityName>(entity, label.substr(4) + " " + std::to_string(entity.id));

        ecsRef->sendEvent(EditorEntityCreated{entity.id, label});
        ecsRef->sendEvent(InspectEvent{entity.id});

        hide();
    }

    void ContextMenu::onEvent(const OpenFile&)
    {
        LOG_INFO("Context Menu", "Open file");

        char * lTheOpenFileName;
    	char const * lFilterPatterns[1] = { "*.sc" };

        lTheOpenFileName = tinyfd_openFileDialog(
            "Open a scene file",
            "", // Starting path
            1, // Number of patterns
            lFilterPatterns, // List of patterns
            "Scene files (.sc)",
            1);

        if (lTheOpenFileName)
        {
            LOG_INFO("Context Menu", lTheOpenFileName);
            ecsRef->sendEvent(LoadScene{lTheOpenFileName});
        }
    }

    void ContextMenu::onEvent(const SaveFile&)
    {
        LOG_INFO("Context Menu", "Save file");

        char * lTheSaveFileName;
    	char const * lFilterPatterns[1] = { "*.sc" };

        lTheSaveFileName = tinyfd_saveFileDialog(
            "Save a scene file",
            "./scene.sc",
            1,
            lFilterPatterns,
            NULL);

        if (lTheSaveFileName)
        {
            LOG_INFO("Context Menu", lTheSaveFileName);
            ecsRef->sendEvent(SaveScene{lTheSaveFileName});
        }
    }

    void ContextMenu::execute()
    {
    }

}
}