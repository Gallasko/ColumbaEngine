#include "stdafx.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "ECS/system.h"
#include "ECS/standardevent.h"
#include "Systems/coresystems.h"
#include "serialization.h"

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
                    // Script systems save by default: each test saves into a fresh file of its own, not the shared save/systems.sz
                    auto saveFile = fs::temp_directory_path() / (std::string("pg_standardsystem_") + ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".sz");
                    fs::remove(saveFile);
                    ecs.getComponentRegistry()->setSystemSaveFile(saveFile.string());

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

        namespace
        {
            // The StandardComponent `name` of the entity whose id is the global `idGlobal`
            StandardComponent* componentOf(SystemFixture& fixture, const std::string& idGlobal, const std::string& name)
            {
                auto entity = fixture.ecs.getEntity(static_cast<_unique_id>(AS_INT(fixture.vm->findGlobal(idGlobal))));

                if (not entity or not entity->has(name))
                    return nullptr;

                auto owner = fixture.ecs.getComponentRegistry()->retrieveStandardComponent(name);

                return owner ? owner->getComponent(entity->id) : nullptr;
            }
        }

        TEST(standard_system_test, script_defaults_fill_missing_keys)
        {
            MockLogger logger;

            SystemFixture fixture;

            auto result = fixture.vm->interpretFromText(
                "import \"ecs\"\n"
                "createSystem(\"Movers\").ownComponent(\"Velocity\", \"vx\", 5, \"vy\", 2.5).build()\n"
                "var e = createEntity()\n"
                "e.attachComp(\"Velocity\")\n"
                "var id = e.__entityId\n");

            ASSERT_EQ(result, InterpretResult::OK);

            auto velocity = componentOf(fixture, "id", "Velocity");
            ASSERT_NE(velocity, nullptr);

            ASSERT_TRUE(velocity->has("vx"));
            ASSERT_TRUE(velocity->has("vy"));
            EXPECT_EQ(velocity->get<int>("vx"), 5);
            EXPECT_DOUBLE_EQ(velocity->get<double>("vy"), 2.5);
        }

        TEST(standard_system_test, an_explicit_value_beats_the_default)
        {
            MockLogger logger;

            SystemFixture fixture;

            // Both attach paths: the entity's attachComp and the module's
            auto result = fixture.vm->interpretFromText(
                "import \"ecs\"\n"
                "createSystem(\"Movers\").ownComponent(\"Velocity\", \"vx\", 5, \"vy\", 2.5).build()\n"
                "var e = createEntity()\n"
                "e.attachComp(\"Velocity\", \"vx\", 9)\n"
                "var id = e.__entityId\n"
                "var f = createEntity()\n"
                "attachComp(f, \"Velocity\", \"vx\", 8)\n"
                "var id2 = f.__entityId\n");

            ASSERT_EQ(result, InterpretResult::OK);

            for (const auto& [global, vx] : {std::pair<std::string, int>{"id", 9}, {"id2", 8}})
            {
                auto velocity = componentOf(fixture, global, "Velocity");
                ASSERT_NE(velocity, nullptr) << global;

                EXPECT_EQ(velocity->get<int>("vx"), vx) << global;
                ASSERT_TRUE(velocity->has("vy")) << global;
                EXPECT_DOUBLE_EQ(velocity->get<double>("vy"), 2.5) << global;
            }
        }

        namespace
        {
            // Build Keeper from scripts in `folder`: count set by init, raised by Add, loaded marked by onLoad
            void buildKeeper(SystemFixture& fixture, const fs::path& folder, bool save)
            {
                auto init = writeScript(folder, "init.pg", "sysData.count = 0\nsysData.loaded = false\n");
                auto add = writeScript(folder, "add.pg", "sysData.count = sysData.count + 7\n");
                auto load = writeScript(folder, "load.pg", "sysData.loaded = true\n");

                auto result = fixture.vm->interpretFromText(
                    "import \"ecs\"\n"
                    "var keeper = createSystem(\"Keeper\")\n"
                    "keeper.onInit(\"" + init + "\").onEvent(\"Add\", \"" + add + "\").onLoad(\"" + load + "\")" + (save ? "" : ".noSave()") + ".build()\n");

                ASSERT_EQ(result, InterpretResult::OK);
            }

            void expectKeeper(SystemFixture& fixture, int count, bool loaded)
            {
                auto system = fixture.systemOf("keeper");
                ASSERT_NE(system, nullptr);

                auto& data = system->getSystemData();
                EXPECT_EQ(data["count"].get<int>(), count);
                EXPECT_EQ(data["loaded"].get<bool>(), loaded);
            }

            // First life: nothing saved yet, Add raises the count to 7; then the system goes away
            void firstKeeperLife(SystemFixture& fixture, const fs::path& folder, bool save)
            {
                buildKeeper(fixture, folder, save);

                fixture.ecs.sendEvent(StandardEvent("Add"));
                fixture.step();

                expectKeeper(fixture, 7, false);

                fixture.ecs.deleteSystem(fixture.systemOf("keeper")->_id);
            }
        }

        TEST(standard_system_test, sysdata_survives_a_rebuild)
        {
            MockLogger logger;

            SystemFixture fixture;
            auto folder = makeFolder("keeper");

            firstKeeperLife(fixture, folder, true);

            // Init set 0, the load put the saved 7 back, then onLoad ran
            buildKeeper(fixture, folder, true);
            expectKeeper(fixture, 7, true);

            fs::remove_all(folder);
        }

        TEST(standard_system_test, no_save_starts_fresh)
        {
            MockLogger logger;

            SystemFixture fixture;
            auto folder = makeFolder("keeper_nosave");

            firstKeeperLife(fixture, folder, false);

            buildKeeper(fixture, folder, false);
            expectKeeper(fixture, 0, false);

            fs::remove_all(folder);
        }

        TEST(standard_system_test, a_standard_component_comes_back_with_its_entity)
        {
            MockLogger logger;

            SystemFixture fixture;

            auto result = fixture.vm->interpretFromText(
                "import \"ecs\"\n"
                "createSystem(\"Squares\").ownComponent(\"Square\").build()\n"
                "var e = createEntity()\n"
                "e.attachComp(\"Square\", \"vx\", 5, \"tag\", \"red\")\n"
                "var id = e.__entityId\n");

            ASSERT_EQ(result, InterpretResult::OK);

            auto entity = fixture.ecs.getEntity(static_cast<_unique_id>(AS_INT(fixture.vm->findGlobal("id"))));
            ASSERT_NE(entity, nullptr);

            // Written as the scene save writes its entities
            Archive archive;
            serialize(archive, "entity0", *entity);

            UnserializedObject saved(archive.container.str(), "entity0");
            ASSERT_FALSE(saved.isNull());

            // Read back as the scene load does: every class child is a component
            auto copy = fixture.ecs.createEntity();

            for (const auto& child : saved.children)
            {
                if (child.isClassObject())
                    fixture.ecs.deserializeComponent(copy, child);
            }

            auto owner = fixture.ecs.getComponentRegistry()->retrieveStandardComponent("Square");
            ASSERT_NE(owner, nullptr);

            auto square = owner->getComponent(copy.id);
            ASSERT_NE(square, nullptr);

            EXPECT_EQ(square->get<int>("vx"), 5);
            EXPECT_EQ(square->get<std::string>("tag"), "red");
        }
    }
}
