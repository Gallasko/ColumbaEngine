#include "stdafx.h"

#include "Init/uisystems.h"

#include "ECS/entitysystem.h"
#include "2D/position.h"
#include "UI/namedanchor.h"
#include "UI/animation.h"
#include "UI/prefab.h"
#include "UI/sizer.h"
#include "UI/listview.h"
#include "UI/progressbar.h"
#include "UI/textinput.h"
#include "UI/tooltip.h"
#include "UI/themesystem.h"
#include "Scene/scenemanager.h"
#include "Renderer/renderer.h"

namespace pg
{
    void registerUiSystems(EntitySystem* ecs)
    {
        ecs->createSystem<PositionComponentSystem>();
        ecs->createSystem<NamedUiAnchorSystem>();
        ecs->createSystem<AnimationPositionSystem>();
        ecs->createSystem<SceneElementSystem>();
        ecs->createSystem<PrefabSystem>();
        ecs->createSystem<LayoutSystem>();
        ecs->createSystem<ListViewSystem>();
        ecs->createSystem<TooltipSystem>();

        // Last of the UI systems: it pairs ThemeComponent with every drawable registered so far.
        ecs->createSystem<ThemeSystem>();

        // Ordering
        ecs->succeed<LayoutSystem, PrefabSystem>();

        // No order between MouseHoverSystem and TooltipSystem: the hover system is a StoragePolicy
        // system with no task in the graph, its listeners run in the event dispatch that every task
        // already follows, so a hover diff has landed before the tooltip system runs.

        ecs->succeed<PositionComponentSystem, PrefabSystem>();
        ecs->succeed<PositionComponentSystem, NamedUiAnchorSystem>();
        ecs->succeed<PositionComponentSystem, ProgressBarComponentSystem>();
        ecs->succeed<PositionComponentSystem, ListViewSystem>();
        ecs->succeed<PositionComponentSystem, LayoutSystem>();
        // The order after TextInputSystem is set in registerInputSystems, which creates that system

        ecs->succeed<AnimationPositionSystem, PositionComponentSystem>();

        // Made in registerRenderSystems, before the prefab and position systems existed
        ecs->succeed<MasterRenderer, PrefabSystem>();
        ecs->succeed<MasterRenderer, PositionComponentSystem>();

        ecs->succeed<SceneElementSystem, MasterRenderer>();

        // A repaint lands before the frame renders.
        ecs->succeed<ThemeSystem, MasterRenderer>();
    }

    void settleUiInBasicTask(EntitySystem* ecs)
    {
        ecs->addSettleSystem<PrefabSystem>();
        ecs->addSettleSystem<LayoutSystem>();
        ecs->addSettleSystem<PositionComponentSystem>();
    }
}
