#include "stdafx.h"

#include "gtest/gtest.h"

#include "Core/editorcore.h"
#include "Gui/sceneview.h"
#include "2D/texture.h"

#include "editorfixture.h"

namespace pg
{
    namespace editor
    {
        namespace test
        {
            TEST(editor_core_test, a_drag_is_one_undo_step)
            {
                EditorFixture fixture;

                auto core = fixture.ecs.createSystem<EditorCore>();
                fixture.ecs.createSystem<DragSystem>();
                fixture.run();

                auto id = fixture.makeSprite(10);

                // Press on the square (10..30, 0..20), move by 30 in two steps, release
                fixture.ecs.sendEvent(OnMouseClick{Point2D{15.0f, 5.0f}, SDL_BUTTON_LEFT});
                fixture.run();
                fixture.ecs.sendEvent(OnMouseMove{Point2D{30.0f, 5.0f}, nullptr});
                fixture.run();
                fixture.ecs.sendEvent(OnMouseMove{Point2D{45.0f, 5.0f}, nullptr});
                fixture.run();
                fixture.ecs.sendEvent(OnMouseRelease{Point2D{45.0f, 5.0f}, SDL_BUTTON_LEFT});
                fixture.run(3);

                EXPECT_FLOAT_EQ(fixture.x(id), 40.0f);

                ASSERT_TRUE(core->history->undo());
                fixture.run();
                EXPECT_FLOAT_EQ(fixture.x(id), 10.0f);

                EXPECT_FALSE(core->history->undo());
            }

            TEST(editor_core_test, delete_and_duplicate_act_on_the_selection)
            {
                EditorFixture fixture;

                auto core = fixture.ecs.createSystem<EditorCore>();
                fixture.run();

                auto id = fixture.makeSprite(10);

                core->duplicateSelection();
                fixture.run();
                EXPECT_EQ(fixture.sceneIds().size(), 1u);

                fixture.ecs.sendEvent(InspectEvent{id});
                fixture.run();

                core->duplicateSelection();
                fixture.run();
                EXPECT_EQ(fixture.sceneIds().size(), 2u);

                core->deleteSelection();
                fixture.run();
                EXPECT_EQ(fixture.sceneIds().size(), 1u);
                EXPECT_EQ(core->selected, 0u);

                core->undo();
                fixture.run();
                EXPECT_EQ(fixture.sceneIds().size(), 2u);
            }

            namespace
            {
                // Runs a command from inside a pass, as the editor's systems do while the ECS runs
                struct RunInPass : public System<>
                {
                    void execute() override
                    {
                        if (command and core)
                            core->history->execute(std::move(command));
                    }

                    EditorCore* core = nullptr;
                    std::unique_ptr<Command> command;
                };
            }

            TEST(editor_core_test, an_attach_made_while_the_ecs_runs_is_undone_by_its_type_name)
            {
                EditorFixture fixture;

                auto core = fixture.ecs.createSystem<EditorCore>();
                auto runner = fixture.ecs.createSystem<RunInPass>();
                runner->core = core;
                fixture.run();

                auto id = fixture.makeSprite(10);

                // Texture2D is attached under one name and stored under another (Texture2DComponent)
                runner->command = attachComponent(id, "Texture2D");
                fixture.run();
                ASSERT_TRUE(fixture.ecs.getEntity(id)->has<Texture2DComponent>());

                ASSERT_TRUE(core->history->undo());
                fixture.run();
                EXPECT_FALSE(fixture.ecs.getEntity(id)->has<Texture2DComponent>());
            }

            TEST(editor_core_test, an_entity_that_has_the_component_does_not_get_it_twice)
            {
                EditorFixture fixture;
                auto id = fixture.makeSprite(10);

                History history(fixture.ecs);

                // It has a Position already: nothing to attach, nothing to undo
                history.execute(attachComponent(id, "Position"));
                fixture.run();

                ASSERT_TRUE(history.undo());
                fixture.run();
                EXPECT_TRUE(fixture.ecs.getEntity(id)->has<PositionComponent>());
            }

            TEST(editor_core_test, a_press_on_a_panel_does_not_reach_the_scene)
            {
                EditorFixture fixture;

                // The renderer as the app has it: the system owning the 2D cameras
                auto renderer = fixture.ecs.createSystem<MasterRenderer>();
                auto camera = fixture.ecs.createSystem<SceneCameraSystem>(renderer, 820.0f, 640.0f);
                fixture.ecs.createSystem<EditorCore>();
                fixture.ecs.createSystem<DragSystem>();
                fixture.run();

                // At the home view a world x of -130 is screen x 90: under the entity list (0..200)
                auto id = fixture.makeSprite(-130);
                const auto screen = worldToScreen(camera->view, -120.0f, 10.0f);
                ASSERT_LT(screen.x, 200.0f);

                fixture.ecs.sendEvent(OnMouseClick{Point2D{screen.x, screen.y}, SDL_BUTTON_LEFT});
                fixture.run();
                fixture.ecs.sendEvent(OnMouseMove{Point2D{400.0f, 300.0f}, nullptr});
                fixture.run();
                fixture.ecs.sendEvent(OnMouseRelease{Point2D{400.0f, 300.0f}, SDL_BUTTON_LEFT});
                fixture.run();

                EXPECT_FLOAT_EQ(fixture.x(id), -130.0f);
            }

            TEST(editor_core_test, a_placement_is_in_the_world_and_on_the_grid)
            {
                EditorFixture fixture;

                // The renderer as the app has it: the system owning the 2D cameras
                auto renderer = fixture.ecs.createSystem<MasterRenderer>();
                auto camera = fixture.ecs.createSystem<SceneCameraSystem>(renderer, 820.0f, 640.0f);
                fixture.run();

                camera->view = EditorCameraView{-220.0f, -60.0f, 2.0f};

                // Screen (403, 301) at zoom 2 from (-220, -60) is world (-18.5, 90.5): on a 16 grid (-16, 96)
                const auto placed = scenePlacement(&fixture.ecs, 403.0f, 301.0f);
                EXPECT_FLOAT_EQ(placed.x, -16.0f);
                EXPECT_FLOAT_EQ(placed.y, 96.0f);
            }
        }
    }
}
