#include "stdafx.h"

#include "Init/inputsystems.h"

#include "ECS/entitysystem.h"
#include "Input/inputcomponent.h"
#include "Input/input.h"
#include "UI/textinput.h"
#include "2D/position.h"
#include "Systems/coresystems.h"

namespace pg
{
    void registerInputSystems(EntitySystem* ecs, Input* inputHandler)
    {
        ecs->createSystem<MouseClickSystem>(inputHandler);
        ecs->createSystem<MouseLeaveClickSystem>(inputHandler);
        ecs->createSystem<MouseWheelSystem>(inputHandler);
        ecs->createSystem<MouseHoverSystem>();
        ecs->createSystem<TextInputSystem>(inputHandler);

        // Ordering
        ecs->succeed<MouseClickSystem, TickingSystem>();

        // Made in registerUiSystems, before this one
        ecs->succeed<PositionComponentSystem, TextInputSystem>();
    }
}
