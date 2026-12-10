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
#include "2D/position.h"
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

                    if (not IS_CUSTOM_PTR(impl))
                        return nullptr;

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

            // Only what was saved comes back: no stray entry from reading the save
            auto& data = fixture.systemOf("keeper")->getSystemData();
            EXPECT_EQ(data.size(), 2u);
            EXPECT_TRUE(data.find("") == data.end());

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

        namespace
        {
            // Run a program written into its own temp file (a handler function needs its file)
            InterpretResult runProgram(SystemFixture& fixture, const std::string& name, const std::string& text)
            {
                auto folder = makeFolder(name);
                auto main = writeScript(folder, "main.pg", text);

                return fixture.vm->interpretFromFile(main);
            }

            int intData(StandardSystemImpl* system, const std::string& key)
            {
                auto& data = system->getSystemData();
                auto it = data.find(key);

                return it == data.end() ? -1 : it->second.get<int>();
            }
        }

        TEST(standard_system_test, function_handlers_run_with_hook_globals)
        {
            MockLogger logger;

            SystemFixture fixture;

            auto result = runProgram(fixture, "inline",
                "import \"ecs\"\n"
                "var inline = createSystem(\"Inline\")\n"
                "inline.onInit(fun() { sysData.ticks = 0; sysData.seen = \"\" })\n"
                "inline.onDelta(fun() { sysData.ticks = sysData.ticks + 1 })\n"
                "inline.onEvent(\"Ping\", fun() { sysData.seen = event.values.who })\n"
                "inline.build()\n");

            ASSERT_EQ(result, InterpretResult::OK);

            auto system = fixture.systemOf("inline");
            ASSERT_NE(system, nullptr);

            fixture.step();
            fixture.step();
            fixture.step();

            fixture.ecs.sendEvent(StandardEvent("Ping", "who", std::string("me")));
            fixture.step();

            // Three steps, then the one that handles Ping: the delta ran four times
            EXPECT_EQ(intData(system, "ticks"), 4);
            EXPECT_EQ(system->getSystemData()["seen"].get<std::string>(), "me");
        }

        TEST(standard_system_test, a_change_reaches_its_listener)
        {
            MockLogger logger;

            SystemFixture fixture;

            auto result = runProgram(fixture, "changed_listened",
                "import \"ecs\"\n"
                "var scores = createSystem(\"Scores\")\n"
                "scores.ownComponent(\"Score\", \"value\", 0)\n"
                "scores.onInit(fun() { sysData.seen = 0 })\n"
                "scores.onDelta(fun() {\n"
                "    for (var e : getEntities(\"Score\"))\n"
                "    {\n"
                "        var score = e[\"Score\"]\n"
                "        score.value = 7\n"
                "    }\n"
                "})\n"
                "scores.onEvent(\"ChangedScore\", fun() { sysData.seen = event.values.newValue })\n"
                "scores.noSave()\n"
                "scores.build()\n"
                "createEntity().attachComp(\"Score\")\n");

            ASSERT_EQ(result, InterpretResult::OK);

            auto system = fixture.systemOf("scores");
            ASSERT_NE(system, nullptr);

            // The entity is made, the delta writes the score, the change is handled
            fixture.step();
            fixture.step();
            fixture.step();

            EXPECT_EQ(intData(system, "seen"), 7);
        }

        TEST(standard_system_test, a_change_nobody_listens_to_sends_nothing)
        {
            MockLogger logger;

            SystemFixture fixture;

            auto result = runProgram(fixture, "changed_unheard",
                "import \"ecs\"\n"
                "var scores = createSystem(\"Scores\")\n"
                "scores.ownComponent(\"Score\", \"value\", 0)\n"
                "scores.onDelta(fun() {\n"
                "    for (var e : getEntities(\"Score\"))\n"
                "    {\n"
                "        var score = e[\"Score\"]\n"
                "        score.value = score.value + 1\n"
                "    }\n"
                "})\n"
                "scores.noSave()\n"
                "scores.build()\n"
                "createEntity().attachComp(\"Score\")\n");

            ASSERT_EQ(result, InterpretResult::OK);

            fixture.step();
            fixture.step();
            fixture.step();

            // The pass wrote the score; no one listens to ChangedScore, so nothing waits for the next pass
            EXPECT_FALSE(fixture.ecs.hasPendingWork());
        }

        TEST(standard_system_test, a_named_function_is_a_handler)
        {
            MockLogger logger;

            SystemFixture fixture;

            auto result = runProgram(fixture, "named",
                "import \"ecs\"\n"
                "fun tick() { if (sysData.n == none) { sysData.n = 0 } sysData.n = sysData.n + 1 }\n"
                "var named = createSystem(\"Named\")\n"
                "named.onDelta(tick).build()\n");

            ASSERT_EQ(result, InterpretResult::OK);

            auto system = fixture.systemOf("named");
            ASSERT_NE(system, nullptr);

            fixture.step();
            fixture.step();

            EXPECT_EQ(intData(system, "n"), 2);

            // A named function that reads a top-level variable is refused at build()
            SystemFixture other;

            auto refused = runProgram(other, "named_bad",
                "import \"ecs\"\n"
                "var total = 0\n"
                "fun bad() { total = 1 }\n"
                "var badSystem = createSystem(\"Bad\")\n"
                "badSystem.onDelta(bad).build()\n");

            EXPECT_EQ(refused, InterpretResult::RUNTIME_ERROR);
            EXPECT_EQ(other.systemOf("badSystem"), nullptr);
        }

        TEST(standard_system_test, one_function_for_two_systems)
        {
            MockLogger logger;

            SystemFixture fixture;

            auto result = runProgram(fixture, "shared",
                "import \"ecs\"\n"
                "var count = fun() { if (sysData.n == none) { sysData.n = 0 } sysData.n = sysData.n + 1 }\n"
                "var a = createSystem(\"A\")\n"
                "a.onDelta(count).build()\n"
                "var b = createSystem(\"B\")\n"
                "b.onDelta(count).build()\n");

            ASSERT_EQ(result, InterpretResult::OK);

            fixture.step();
            fixture.step();

            EXPECT_EQ(intData(fixture.systemOf("a"), "n"), 2);
            EXPECT_EQ(intData(fixture.systemOf("b"), "n"), 2);
        }

        TEST(standard_system_test, a_bad_handler_stops_the_script_at_build)
        {
            MockLogger logger;

            SystemFixture fixture;

            auto result = runProgram(fixture, "bad",
                "import \"ecs\"\n"
                "var score = 0\n"
                "var bad = createSystem(\"Bad\")\n"
                "bad.onDelta(fun() { score = 1 }).build()\n");

            EXPECT_EQ(result, InterpretResult::RUNTIME_ERROR);
            EXPECT_EQ(fixture.systemOf("bad"), nullptr);
        }

        TEST(standard_system_test, on_collision_runs_a_function_with_ordered_entities)
        {
            MockLogger logger;

            SystemFixture fixture;
            fixture.ecs.createSystem<PositionComponentSystem>();
            fixture.ecs.enableCollision();

            // The wall is made first: its entity would come first if nothing ordered the pair
            auto result = runProgram(fixture, "collision",
                "import \"ecs\"\n"
                "createSystem(\"Things\").ownComponent(\"Ball\").ownComponent(\"Wall\").build()\n"
                "var w = createEntity()\n"
                "w.attachComp(\"Position\", \"x\", 5, \"y\", 5, \"width\", 10, \"height\", 10)\n"
                "w.attachComp(\"Collision\")\n"
                "w.attachComp(\"Wall\", \"hit\", 0)\n"
                "var b = createEntity()\n"
                "b.attachComp(\"Position\", \"x\", 0, \"y\", 0, \"width\", 10, \"height\", 10)\n"
                "b.attachComp(\"Collision\")\n"
                "b.attachComp(\"Ball\", \"hit\", 0)\n"
                "var ballId = b.__entityId\n"
                "var wallId = w.__entityId\n"
                "onCollision(\"Ball\", \"Wall\", fun() { ent1[\"Ball\"].hit = 1; ent2[\"Wall\"].hit = 2 })\n");

            ASSERT_EQ(result, InterpretResult::OK);

            fixture.ecs.executeOnce();
            fixture.ecs.executeOnce();

            auto registry = fixture.ecs.getComponentRegistry();
            auto ball = registry->retrieveStandardComponent("Ball")->getComponent(static_cast<_unique_id>(AS_INT(fixture.vm->findGlobal("ballId"))));
            auto wall = registry->retrieveStandardComponent("Wall")->getComponent(static_cast<_unique_id>(AS_INT(fixture.vm->findGlobal("wallId"))));

            ASSERT_NE(ball, nullptr);
            ASSERT_NE(wall, nullptr);

            EXPECT_EQ(ball->get<int>("hit"), 1);
            EXPECT_EQ(wall->get<int>("hit"), 2);
        }

        TEST(standard_system_test, a_failing_on_collision_handler_tells_the_host)
        {
            MockLogger logger;

            SystemFixture fixture;
            fixture.ecs.createSystem<PositionComponentSystem>();
            fixture.ecs.enableCollision();

            std::vector<std::string> failed;
            fixture.ecs.setHookErrorHandler([&failed](const std::string& name) { failed.push_back(name); });

            auto result = runProgram(fixture, "collisionfail",
                "import \"ecs\"\n"
                "createSystem(\"Things\").ownComponent(\"Ball\").ownComponent(\"Wall\").build()\n"
                "var w = createEntity()\n"
                "w.attachComp(\"Position\", \"x\", 5, \"y\", 5, \"width\", 10, \"height\", 10)\n"
                "w.attachComp(\"Collision\")\n"
                "w.attachComp(\"Wall\", \"hit\", 0)\n"
                "var b = createEntity()\n"
                "b.attachComp(\"Position\", \"x\", 0, \"y\", 0, \"width\", 10, \"height\", 10)\n"
                "b.attachComp(\"Collision\")\n"
                "b.attachComp(\"Ball\", \"hit\", 0)\n"
                "onCollision(\"Ball\", \"Wall\", fun() { var x = 1 + none })\n");

            ASSERT_EQ(result, InterpretResult::OK);

            fixture.ecs.executeOnce();
            fixture.ecs.executeOnce();

            EXPECT_GE(failed.size(), 1u);
        }

        TEST(standard_system_test, on_collision_without_collisions_is_an_error)
        {
            MockLogger logger;

            SystemFixture fixture;

            auto result = runProgram(fixture, "nocollision",
                "import \"ecs\"\n"
                "createSystem(\"Things\").ownComponent(\"Ball\").ownComponent(\"Wall\").build()\n"
                "onCollision(\"Ball\", \"Wall\", fun() { ent1[\"Ball\"].hit = 1 })\n");

            EXPECT_EQ(result, InterpretResult::RUNTIME_ERROR);
        }

        TEST(standard_system_test, sysdata_knows_its_keys_and_none_removes_one)
        {
            MockLogger logger;

            SystemFixture fixture;
            auto folder = makeFolder("contain");

            auto init = writeScript(folder, "init.pg",
                "import \"algorithm\"\n"
                "sysData.k = 5\n"
                "sysData.had = contain(sysData, \"k\")\n"
                "sysData.k = none\n"
                "sysData.gone = not contain(sysData, \"k\")\n");

            auto result = fixture.vm->interpretFromText(
                "import \"ecs\"\n"
                "var keys = createSystem(\"Keys\")\n"
                "keys.onInit(\"" + init + "\").build()\n");

            ASSERT_EQ(result, InterpretResult::OK);

            auto& data = fixture.systemOf("keys")->getSystemData();

            EXPECT_TRUE(data["had"].get<bool>());
            EXPECT_TRUE(data["gone"].get<bool>());
            EXPECT_TRUE(data.find("k") == data.end());

            fs::remove_all(folder);
        }
    }
}
