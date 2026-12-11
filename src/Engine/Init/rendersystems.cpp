#include "stdafx.h"

#include "Init/rendersystems.h"

#include "ECS/entitysystem.h"
#include "Renderer/renderer.h"
#include "Renderer/renderernativemodule.h"
#include "2D/simple2dobject.h"
#include "2D/decoratedshapes.h"
#include "2D/texture.h"
#include "2D/position.h"
#include "UI/progressbar.h"
#include "UI/iconsystem.h"
#include "UI/prefab.h"
#include "Compiler/vm.h"
#include "Files/enginepaths.h"

namespace pg
{
    MasterRenderer* registerRenderSystems(EntitySystem* ecs, VM* vm, int width, int height)
    {
        auto* masterRenderer = ecs->createSystem<MasterRenderer>(enginePath("res/None.png"));
        vm->addNativeModule("renderer", RendererNativeModule{masterRenderer});
        vm->interpretFromFile(enginePath("res/setupRenderer.pg"));
        masterRenderer->setWindowSize(width, height);

        ecs->createSystem<Simple2DObjectSystem>(masterRenderer);
        ecs->createSystem<RoundedRect2DObjectSystem>(masterRenderer);
        ecs->createSystem<HatchRect2DObjectSystem>(masterRenderer);
        ecs->createSystem<DottedLine2DObjectSystem>(masterRenderer);
        ecs->createSystem<StrokeRect2DObjectSystem>(masterRenderer);
        ecs->createSystem<Texture2DComponentSystem>(masterRenderer);
        ecs->createSystem<IconSystem>(masterRenderer);
        ecs->createSystem<ProgressBarComponentSystem>(masterRenderer);

        // The renderer's order after the prefab and position systems is set in registerUiSystems:
        // they do not exist yet here, and an order asked before both systems exist is refused.

        return masterRenderer;
    }
}
