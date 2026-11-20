#include "stdafx.h"

#include <memory>

#include "gtest/gtest.h"

#include "Init/scriptmodules.h"

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "Renderer/renderer.h"
#include "Input/input.h"
#include "UI/themesystem.h"
#include "logger.h"

#include "mocklogger.h"

namespace pg
{
    namespace test
    {
        namespace
        {
            // What Window::initEngine has by the time it shares the modules
            struct ModulesFixture
            {
                EntitySystem ecs;
                MasterRenderer renderer;
                Input input;
                std::shared_ptr<Logger::LogSink> sink = std::make_shared<TerminalSink>();
                std::unique_ptr<VM> bootVm = std::make_unique<VM>();

                ModulesFixture()
                {
                    ecs.createSystem<ThemeSystem>();

                    // The window's VM is set up before the modules exist
                    ecs.setupVm(*bootVm);

                    registerScriptModules(&ecs, bootVm.get(), &renderer, &input, sink);
                }
            };
        }

        TEST(script_modules_test, a_vm_set_up_later_has_every_module)
        {
            MockLogger logger;

            ModulesFixture fixture;

            auto vm = std::make_unique<VM>();
            fixture.ecs.setupVm(*vm);

            auto result = vm->interpretFromText(
                "import \"renderer\"\n"
                "import \"input\"\n"
                "import \"log\"\n"
                "import \"theme\"\n"
                "var k = KEY_SPACE\n");

            ASSERT_EQ(result, InterpretResult::OK);
            EXPECT_TRUE(IS_INT(vm->findGlobal("k")));
        }

        TEST(script_modules_test, the_boot_vm_gets_input_and_theme)
        {
            MockLogger logger;

            ModulesFixture fixture;

            auto result = fixture.bootVm->interpretFromText(
                "import \"input\"\n"
                "import \"theme\"\n"
                "var k = KEY_SPACE\n");

            ASSERT_EQ(result, InterpretResult::OK);
            EXPECT_TRUE(IS_INT(fixture.bootVm->findGlobal("k")));
        }
    }
}
