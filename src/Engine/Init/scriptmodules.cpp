#include "stdafx.h"

#include "Init/scriptmodules.h"

#include "ECS/entitysystem.h"
#include "ECS/entitysystem_vm_modules.h"
#include "Renderer/renderernativemodule.h"
#include "Helpers/inputmodule_vm.h"
#include "Systems/lognativemodule.h"
#include "Systems/themenativemodule.h"
#include "Systems/windowmodule.h"
#include "UI/themesystem.h"
#include "Compiler/vm.h"

namespace pg
{
    void registerScriptModules(EntitySystem* ecs, VM* bootVm, MasterRenderer* renderer, Input* input, std::shared_ptr<Logger::LogSink> logSink, WindowRequests* window)
    {
        ecs->registerCustomVmModule("renderer", RendererNativeModule{renderer});
        ecs->registerCustomVmModule("input", InputModuleVM{input});
        ecs->registerCustomVmModule("log", LogNativeModule{logSink});

        bootVm->addNativeModule("input", InputModuleVM{input});

        if (window)
        {
            ecs->registerCustomVmModule("window", WindowModule{window});
            bootVm->addNativeModule("window", WindowModule{window});
        }

        if (auto theme = ecs->getSystem<ThemeSystem>())
        {
            ecs->registerCustomVmModule("theme", ThemeNativeModule{theme});
            bootVm->addNativeModule("theme", ThemeNativeModule{theme});
        }
    }
}
