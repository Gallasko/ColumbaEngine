#include "stdafx.h"

#include <gtest/gtest.h>

#include "ECS/entitysystem.h"
#include "Scene/scenemanager.h"
#include "Compiler/vm.h"
#include "2D/position.h"

#include <filesystem>
#include <fstream>
#include <memory>

#include "mocklogger.h"

namespace pg
{
    namespace test
    {
        namespace
        {
            // What the probe's and the scene's destructors saw, read once the EntitySystem is gone
            struct Teardown
            {
                bool probeDeleted = false;      // ~ProbeSystem has run
                bool sceneDeleted = false;      // ~ProbeScene has run
                bool probeFound = false;        // The scene's getSystem<ProbeSystem>() gave a system
                bool probeAliveForScene = false; // And it was not deleted yet when the scene went
                int probeValue = 0;             // What the scene read from it then
                int scenesDeleted = 0;
            };

            Teardown teardown;

            // Created before the scene system: a lower id, so ~EntitySystem deletes it first
            struct ProbeSystem : public System<>
            {
                ~ProbeSystem() override { value = 0; teardown.probeDeleted = true; }

                int value = 42;
            };

            // A scene that reaches another system as it goes, as a scene's members may
            struct ProbeScene : public Scene
            {
                void init() override {}

                ~ProbeScene() override
                {
                    teardown.sceneDeleted = true;
                    teardown.scenesDeleted++;

                    auto probe = getSystem<ProbeSystem>();

                    teardown.probeFound = probe != nullptr;
                    teardown.probeAliveForScene = not teardown.probeDeleted;

                    // Read only from a system still there: a deleted one would be a use after free
                    if (probe and teardown.probeAliveForScene)
                        teardown.probeValue = probe->value;
                }
            };
        }

        // The scene loaded last is deleted with its EntitySystem, while the systems it may reach still stand
        TEST(scenesystem_test, the_scene_is_freed_with_the_ecs_before_any_system)
        {
            MockLogger logger;
            teardown = Teardown{};

            {
                EntitySystem ecs;

                auto probe = ecs.createSystem<ProbeSystem>();
                auto scenes = ecs.createSystem<SceneElementSystem>();

                // The ordering this test pins needs the probe deleted before the scene system
                ASSERT_LT(probe->_id, scenes->_id);

                scenes->loadSystemScene<ProbeScene>();

                for (int i = 0; i < 12; ++i)
                    ecs.executeOnce();

                ASSERT_NE(dynamic_cast<ProbeScene*>(scenes->systemScene), nullptr);
                EXPECT_FALSE(teardown.sceneDeleted);
            }

            EXPECT_TRUE(teardown.sceneDeleted);
            EXPECT_EQ(teardown.scenesDeleted, 1);
            EXPECT_TRUE(teardown.probeFound);
            EXPECT_TRUE(teardown.probeAliveForScene);
            EXPECT_EQ(teardown.probeValue, 42);
            EXPECT_TRUE(teardown.probeDeleted);
        }

        // A scene asked for and not loaded yet is freed too, once
        TEST(scenesystem_test, a_scene_waiting_to_load_is_freed_with_the_ecs)
        {
            MockLogger logger;
            teardown = Teardown{};

            {
                EntitySystem ecs;

                ecs.createSystem<ProbeSystem>();
                auto scenes = ecs.createSystem<SceneElementSystem>();

                scenes->loadSystemScene<ProbeScene>();

                ASSERT_NE(scenes->nextSystemScene, nullptr);
                EXPECT_EQ(scenes->systemScene, nullptr);
            }

            EXPECT_EQ(teardown.scenesDeleted, 1);
            EXPECT_TRUE(teardown.probeAliveForScene);
        }

        // A scene replaced by another is deleted then, and the new one with the ecs: each once
        TEST(scenesystem_test, a_replaced_scene_and_the_last_are_each_freed_once)
        {
            MockLogger logger;
            teardown = Teardown{};

            {
                EntitySystem ecs;

                ecs.createSystem<ProbeSystem>();
                auto scenes = ecs.createSystem<SceneElementSystem>();

                scenes->loadSystemScene<ProbeScene>();

                for (int i = 0; i < 12; ++i)
                    ecs.executeOnce();

                scenes->loadSystemScene<ProbeScene>();

                for (int i = 0; i < 12; ++i)
                    ecs.executeOnce();

                EXPECT_EQ(teardown.scenesDeleted, 1);
            }

            EXPECT_EQ(teardown.scenesDeleted, 2);
            EXPECT_TRUE(teardown.probeAliveForScene);
        }

        namespace
        {
            namespace fs = std::filesystem;

            // An ECS with the scene system and a script system owning Velocity; the current folder is a fresh one of the test's own
            struct SceneFixture
            {
                fs::path previous = fs::current_path();
                fs::path folder;
                EntitySystem ecs;
                SceneElementSystem* scenes = nullptr;
                std::unique_ptr<VM> vm = std::make_unique<VM>();

                explicit SceneFixture(const std::string& name)
                {
                    folder = fs::temp_directory_path() / ("pg_scenefile_" + name);
                    fs::remove_all(folder);
                    fs::create_directories(folder / "scenes");
                    fs::current_path(folder);

                    ecs.createSystem<PositionComponentSystem>();
                    scenes = ecs.createSystem<SceneElementSystem>();

                    ecs.setupVm(*vm);

                    EXPECT_EQ(vm->interpretFromText(
                        "import \"ecs\"\n"
                        "createSystem(\"Movers\").ownComponent(\"Velocity\", \"vx\", 0, \"vy\", 0).noSave().build()\n"), InterpretResult::OK);
                }

                ~SceneFixture() { fs::current_path(previous); }

                // A scene entity at x with a Velocity of vx
                _unique_id makeMover(int x, int vx)
                {
                    EXPECT_EQ(vm->interpretFromText(
                        "import \"ecs\"\n"
                        "var e = createEntity()\n"
                        "e.attachComp(\"Position\", \"x\", " + std::to_string(x) + ")\n"
                        "e.attachComp(\"Velocity\", \"vx\", " + std::to_string(vx) + ")\n"
                        "var id = e.__entityId\n"), InterpretResult::OK);

                    auto id = static_cast<_unique_id>(AS_INT(vm->findGlobal("id")));
                    ecs.attach<SceneElement>(ecs.getEntity(id));

                    return id;
                }

                void run(int passes = 12)
                {
                    for (int i = 0; i < passes; ++i)
                        ecs.executeOnce();
                }

                std::vector<Entity*> sceneEntities()
                {
                    std::vector<Entity*> result;

                    for (const auto& element : scenes->view<SceneElement>())
                        result.push_back(ecs.getEntity(element->entity.id));

                    return result;
                }
            };
        }

        TEST(scenesystem_test, a_script_component_round_trips_through_a_scene)
        {
            MockLogger logger;
            SceneFixture fixture("roundtrip");

            fixture.makeMover(10, 3);

            fixture.ecs.sendEvent(SaveScene{"scenes/main.sz"});
            fixture.run(2);

            ASSERT_TRUE(fs::exists("scenes/main.sz"));

            fixture.ecs.sendEvent(LoadScene{"scenes/main.sz"});
            fixture.run();

            auto entities = fixture.sceneEntities();
            ASSERT_EQ(entities.size(), 1u);

            ASSERT_TRUE(entities[0]->has<PositionComponent>());
            EXPECT_FLOAT_EQ(entities[0]->get<PositionComponent>()->x, 10.0f);

            auto velocity = fixture.ecs.getComponent("Velocity", entities[0]->id);
            ASSERT_NE(velocity, nullptr);
            EXPECT_EQ(velocity->get<int>("vx"), 3);
        }

        TEST(scenesystem_test, loading_the_scene_again_replaces_it)
        {
            MockLogger logger;
            SceneFixture fixture("reload");

            fixture.makeMover(10, 3);

            fixture.ecs.sendEvent(SaveScene{"scenes/main.sz"});
            fixture.run(2);

            fixture.ecs.sendEvent(LoadScene{"scenes/main.sz"});
            fixture.run();

            fixture.ecs.sendEvent(LoadScene{"scenes/main.sz"});
            fixture.run();

            EXPECT_EQ(fixture.sceneEntities().size(), 1u);
        }

        TEST(scenesystem_test, a_file_scene_can_be_renamed)
        {
            MockLogger logger;
            SceneFixture fixture("rename");

            fixture.makeMover(10, 3);

            fixture.ecs.sendEvent(SaveScene{"scenes/a.sz"});
            fixture.run(2);

            fixture.ecs.sendEvent(LoadScene{"scenes/a.sz"});
            fixture.run();

            fixture.ecs.sendEvent(NameScene{"scenes/b.sz"});
            fixture.run(2);

            fixture.ecs.sendEvent(SaveScene{});
            fixture.run(2);

            EXPECT_TRUE(fs::exists("scenes/b.sz"));
            EXPECT_EQ(logger.getNbError(), 0);
        }

        TEST(scenesystem_test, scene_load_from_script)
        {
            MockLogger logger;
            SceneFixture fixture("module");

            fixture.makeMover(10, 3);

            fixture.ecs.sendEvent(SaveScene{"scenes/main.sz"});
            fixture.run(2);

            // The saved one goes, so the one found after is the loaded one
            for (auto entity : fixture.sceneEntities())
                fixture.ecs.removeEntity(entity);

            fixture.run(2);
            ASSERT_EQ(fixture.sceneEntities().size(), 0u);

            EXPECT_EQ(fixture.vm->interpretFromText("import \"scene\"\nload(\"main\")\n"), InterpretResult::OK);
            fixture.run();

            EXPECT_EQ(fixture.sceneEntities().size(), 1u);

            EXPECT_EQ(fixture.vm->interpretFromText("import \"scene\"\nload(\"nope\")\n"), InterpretResult::RUNTIME_ERROR);
            EXPECT_NE(logger.getLastMessage().message.find("no file scenes/nope.sz"), std::string::npos) << logger.getLastMessage().message;
        }
    }
}
