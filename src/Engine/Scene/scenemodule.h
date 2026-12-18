#pragma once

#include <filesystem>
#include <stdexcept>
#include <string>

#include "Compiler/native_module.h"
#include "Files/filemanager.h"
#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "Scene/scenemanager.h"

namespace pg
{
    /**
     * Scene Module
     * Loads a scene from the program's scenes/ folder; for example, load("main") loads scenes/main.sz.
     *
     * Loading a scene replaces the existing scene entities (the scene system first removes every
     * SceneElement entity), so loading the current scene again rebuilds it.
     */
    class SceneModule : public NativeModule
    {
    public:
        explicit SceneModule(EntitySystem* ecsRef)
        {
            EntitySystem* ecs = ecsRef;

            // load(name)
            // Loads the scene scenes/<name>.sz in place of the current one; a missing file raises an error
            // Errors: the name is not a string, the host has no scene system, or scenes/<name>.sz does not exist or is a folder
            addNativeFunction("load", [ecs](VM* vm, int argCount, Value* args) -> Value {
                if (argCount != 1 or not IS_STRING(args[0]))
                    throw std::runtime_error("scene.load expects 1 argument: the scene's name, a string");

                if (not ecs->getSystem<SceneElementSystem>())
                    throw std::runtime_error("scene.load: no scene system");

                const std::string path = "scenes/" + vm->asString(args[0]) + ".sz";

                if (not UniversalFileAccessor::exists(path) or UniversalFileAccessor::isFolder(path))
                    throw std::runtime_error("scene.load: no file " + path);

                ecs->sendEvent(LoadScene{path});

                return makeNoneValue();
            }, {loadSpec});
        }

        // It replaces the scene's entities, through an event: RunsScripts (native_spec.h)
        static inline const NativeSpec loadSpec{"none", {Param("string").named("name")}, RunsScripts};
    };
}
