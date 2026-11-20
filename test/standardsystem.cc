#include "stdafx.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "ECS/system.h"
#include "Systems/coresystems.h"

#include "mocklogger.h"

namespace pg
{
    namespace test
    {
        namespace
        {
            namespace fs = std::filesystem;

            // A fresh empty folder for one test's scripts
            fs::path makeFolder(const std::string& name)
            {
                auto folder = fs::temp_directory_path() / ("pg_standardsystem_" + name);
                fs::remove_all(folder);
                fs::create_directories(folder);
                return folder;
            }

            // Write a script and give its absolute path
            std::string writeScript(const fs::path& folder, const std::string& name, const std::string& text)
            {
                auto path = folder / name;
                fs::create_directories(path.parent_path());
                std::ofstream(path) << text;
                return path.string();
            }

            // An ECS and a VM set up on it, to run the scripts that build systems
            struct SystemFixture
            {
                EntitySystem ecs;
                std::unique_ptr<VM> vm = std::make_unique<VM>();

                SystemFixture()
                {
                    ecs.setupVm(*vm);
                }

                // One frame: time passes, every system runs once
                void step()
                {
                    ecs.sendEvent(TickEvent{16.0f});
                    ecs.executeOnce();
                }

                // The system built by the builder held in a global of the VM
                StandardSystemImpl* systemOf(const std::string& builderGlobal)
                {
                    auto builder = vm->findGlobal(builderGlobal);

                    if (not IS_INSTANCE(builder))
                        return nullptr;

                    auto impl = vm->asInstance(builder)->getField("__systemImpl");

                    return vm->asCustomPtr<StandardSystemImpl>(impl);
                }
            };
        }

        TEST(standard_system_test, nested_event_writes_survive)
        {
            MockLogger logger;

            SystemFixture fixture;
            auto folder = makeFolder("nested");

            auto init = writeScript(folder, "init.pg", "import \"ecs\"\nsysData.count = 0\nsendEvent(\"Fill\")\nsysData.after = sysData.count\n");
            auto fill = writeScript(folder, "fill.pg", "sysData.count = 50\n");

            // The init runs inside build(), the ECS not running: Fill runs nested inside it
            auto result = fixture.vm->interpretFromText(
                "import \"ecs\"\n"
                "var filler = createSystem(\"Filler\")\n"
                "filler.onInit(\"" + init + "\").onEvent(\"Fill\", \"" + fill + "\").build()\n");

            ASSERT_EQ(result, InterpretResult::OK);

            auto system = fixture.systemOf("filler");
            ASSERT_NE(system, nullptr);

            auto& data = system->getSystemData();
            ASSERT_TRUE(data.find("count") != data.end());
            EXPECT_EQ(data["count"].get<int>(), 50);

            // The sender reads the handler's write once the event is handled
            ASSERT_TRUE(data.find("after") != data.end());
            EXPECT_EQ(data["after"].get<int>(), 50);

            fs::remove_all(folder);
        }
    }
}
