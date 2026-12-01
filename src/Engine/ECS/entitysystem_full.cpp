/**
 * @file entitysystem_full.cpp
 * @brief Full build implementation of EntitySystem (non-minimal build features)
 *
 * This file contains implementations that are only included in non-minimal builds.
 * This avoids recompiling entitysystem.cpp with different flags.
 */

#include "stdafx.h"
#include "entitysystem.h"

// Full build modules
#include "Helpers/randommodule.h"
#include "Helpers/inputmodule_vm.h"
#include "Input/inputcomponent.h"
#include "2D/collisionsystem.h"
#include "2D/texturemodule.h"
#include "UI/uimodule.h"
#include "Scene/scenemodule.h"

namespace pg
{
    void EntitySystem::enableCollision()
    {
        if (getSystem<CollisionSystem>())
        {
            LOG_WARNING("ECS", "enableCollision called but collision is already enabled");
            return;
        }

        createSystem<CollisionSystem>();
        createSystem<CollisionHandlerSystem>();

        succeed<CollisionHandlerSystem, CollisionSystem>();
    }

    bool EntitySystem::registerScriptCollision(const std::string& compA, const std::string& compB, const std::string& scriptKey, std::string& error)
    {
        if (not getSystem<CollisionHandlerSystem>())
        {
            error = "collisions are off: the host must enable them (ecs.enableCollision())";
            return false;
        }

        // The filters look the names up as script components (Entity::has)
        for (const auto& name : {compA, compB})
        {
            if (not registry.hasStandardComponent(name))
            {
                error = "no system owns the component '" + name + "': own it with createSystem(...).ownComponent(\"" + name + "\")";
                return false;
            }
        }

        auto handle = std::make_unique<CollisionHandleScript>(this, scriptKey,
            [compA](Entity* entity) { return entity->has(compA); },
            [compB](Entity* entity) { return entity->has(compB); });

        handle->ordered = true;

        _attach<CollisionHandleComponent>(createEntity(), std::move(handle));

        return true;
    }

    void EntitySystem::setupVmFullModules(VM& vm)
    {
        vm.addNativeModule("random", RandomModule{});
        vm.addNativeModule("texture", TextureModule{this});
        vm.addNativeModule("ui", UIModule{this});
        vm.addNativeModule("scene", SceneModule{this});

        // Todo change this
        // Get the Input handler from the MouseClickSystem
        Input* inputHandler = nullptr;
        auto mouseClickSys = getSystem<MouseClickSystem>();
        if (mouseClickSys)
        {
            inputHandler = mouseClickSys->inputHandler;
        }

        // Add input module if we have an input handler
        if (inputHandler)
        {
            vm.addNativeModule("input", InputModuleVM{inputHandler});
        }
    }
}
