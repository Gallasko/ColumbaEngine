#include "stdafx.h"

#include <cmath>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#include "application.h"

#include "window.h"
#include "Renderer/renderer.h"

#include "logger.h"

#include "Systems/basicsystems.h"
#include "Systems/oneventcomponent.h"

#include "Gui/contextmenu.h"
#include "Gui/inspector.h"
#include "Gui/projectmanager.h"
#include "Gui/entitylist.h"
#include "Gui/sceneview.h"
#include "Gui/startscreen.h"
#include "Gui/assetpanel.h"

#include "Scene/scenemanager.h"

#include "UI/ttftext.h"
#include "UI/namedanchor.h"

#include "Compiler/vm.h"
#include "Systems/themenativemodule.h"
#include "UI/themesystem.h"

#include "UI/utils.h"

#include "Prefabs/foldablecard.h"

using namespace pg;
using namespace editor;

namespace
{
    static const char* const DOM = "Editor app";
}


EntityRef make9squarePrefab(EntitySystem* ecsRef)
{
    float margin = 5;

    auto prefabEnt = makeAnchoredPrefab(ecsRef, 10, 10, 1);
    auto prefab = prefabEnt.get<Prefab>();

    auto bg = makeUiSimple2DShape(ecsRef, Shape2D::Square, 150 + margin * 4, 150 + margin * 4, {155.0, 55.0, 55.0, 255.0});
    auto bgAnchor = bg.get<UiAnchor>();

    prefab->setMainEntity(bg);

    auto top  = bgAnchor->top;
    auto left = bgAnchor->left;

    for (int i = 0; i < 3; i++)
    {
        for (int j = 0; j < 3; j++)
        {
            auto sq = makeUiSimple2DShape(ecsRef, Shape2D::Square, 50, 50);
            auto sqAnchor = sq.get<UiAnchor>();
            sq.get<PositionComponent>()->setZ(10);

            sqAnchor->setTopAnchor(top);
            sqAnchor->setTopMargin(margin + (50 + margin) * i);
            sqAnchor->setLeftAnchor(left);
            sqAnchor->setLeftMargin(margin + (50 + margin) * j);

            prefab->addToPrefab(sq);
        }
    }

    return prefabEnt;
}

EditorApp::EditorApp(const std::string &appName, const std::string& projectFolder) : engine(appName)
{
    engine.setSetupFunction([this, projectFolder](EntitySystem& ecs, Window& window)
    {
        auto ttfSys = ecs.createSystem<TTFTextSystem>(window.masterRenderer);

        // The theme system comes from the engine boot; the editor's colours are res/editor/theme.json.
        auto theme = ecs.getSystem<ThemeSystem>();
        theme->loadTheme("res/editor/theme.json");

        window.vm->addNativeModule("theme", ThemeNativeModule{theme});

        window.vm->interpretFromFile("res/sysThema.pg");

        #ifdef __EMSCRIPTEN__
            // Need to fix this
            ttfSys->registerFont("/res/font/Inter/static/Inter_28pt-Light.ttf", "light");
            ttfSys->registerFont("/res/font/Inter/static/Inter_28pt-Bold.ttf", "bold");
            ttfSys->registerFont("/res/font/Inter/static/Inter_28pt-Italic.ttf", "italic");
        #else
            ttfSys->registerFont("res/font/Inter/static/Inter_28pt-Light.ttf", "light");
            ttfSys->registerFont("res/font/Inter/static/Inter_28pt-Bold.ttf", "bold");
            ttfSys->registerFont("res/font/Inter/static/Inter_28pt-Italic.ttf", "italic");
        #endif

        // A text made in a scene names the runner's font, "default"
        ttfSys->registerFont("res/font/Inter/static/Inter_28pt-Light.ttf", "default");

        window.masterRenderer->processTextureRegister();

        // The one history and the selection: before every system that edits through them
        ecs.createSystem<EditorCore>();

        // The open project and its scene; the start screen until one is open
        ecs.createSystem<ProjectSystem>(window.masterRenderer, &window.windowRequests);

        ecs.createSystem<ConfiguredKeySystem<EditorKeyConfig>>(scancodeMap);

        // ecs.createSystem<FpsSystem>();

        ecs.createSystem<MoveToSystem>();
        ecs.createSystem<ContextMenu>();

        auto inspector = ecs.createSystem<InspectorSystem>();

        // inspector->registerCustomDrawer("Entity", [](InspectorSystem* sys, SerializedInfoHolder& parent, CompRef<VerticalLayout> view) {
        //     LOG_INFO("Inspector", "Custom drawer for Entity");

        //     for (auto& child : parent.children)
        //     {
        //         if (child.className != "")
        //         {
        //             sys->printChildren(child, view);
        //         }
        //         else
        //         {
        //             LOG_INFO("Inspector", "Entity: " << child.name);
        //         }
        //     }
        // });

        // inspector->registerCustomDrawer<UiAnchor>([](InspectorSystem*, SerializedInfoHolder&, CompRef<VerticalLayout>) {
        //     LOG_ERROR("Inspector", "Todo ! : Custom drawer for UiAnchor, right now it skips it entirely");
        // });

        // inspector->registerCustomDrawer<NamedUiAnchor>([](InspectorSystem* sys, SerializedInfoHolder& parent, CompRef<VerticalLayout> view) {
        //     // If no class name then we got an attribute
        //     if (parent.className == "")
        //     {
        //         sys->addNewAttribute(parent.name, parent.value, view);
        //     }
        //     // We got a class name then it is a class ! So no type nor value
        //     else
        //     {
        //         view = sys->addNewText(parent.className, view);
        //     }

        //     // auto ent = make9squarePrefab(sys->ecsRef);

        //     // sys->view->addEntity(makeFoldableCard(sys->ecsRef));

        //     // LOG_INFO("Inspector", "Ent: " << ent.id);

        //     // sys->view->addEntity(ent);

        //     // Process children but skip internal flags
        //     for (auto& child : parent.children)
        //     {
        //         // Skip all the internal has* flags
        //         if (child.name == "hasTopAnchor"        or
        //             child.name == "hasLeftAnchor"       or
        //             child.name == "hasRightAnchor"      or
        //             child.name == "hasBottomAnchor"     or
        //             child.name == "hasVerticalCenter"   or
        //             child.name == "hasHorizontalCenter" or
        //             child.name == "hasWidthConstrain"   or
        //             child.name == "hasHeightConstrain"  or
        //             child.name == "hasZConstrain")
        //         {
        //             continue; // Skip these internal flags
        //         }

        //         // Draw everything else normally
        //         sys->printChildren(child, view);
        //     }
        // });

        // mainWindow->ecs.succeed<InspectorSystem, ListViewSystem>();

        auto ent = ecs.createEntity();

        std::function callback = [&ecs, &window](const OnMouseClick& event) {
            if (event.button == SDL_BUTTON_RIGHT)
            {
                ecs.sendEvent(ShowContextMenu{window.getInputHandler()});
            }
        };

        ecs.attach<OnEventComponent>(ent, callback);

        // The scene view's camera, game frame and grid: scene entities draw through it
        ecs.createSystem<SceneCameraSystem>(window.masterRenderer, 1280.0f, 720.0f);

        // The project's assets, along the bottom of the scene view
        ecs.createSystem<AssetPanel>(window.masterRenderer);

        ecs.createSystem<EntityFinder>();
        ecs.createSystem<DragSystem>();
        ecs.createSystem<EntityListSystem>();

        ecs.createSystem<FoldCardSystem>();

        // Last: during setup an event is handled at once, so every system that hears of the project must exist
        if (not projectFolder.empty())
            ecs.sendEvent(OpenProjectEvent{projectFolder});

        ecs.dumbTaskflow(false, "graph.dot");
    });
}

EditorApp::~EditorApp()
{
}

int EditorApp::exec()
{
    return engine.exec();
}
