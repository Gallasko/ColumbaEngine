#include "stdafx.h"

#include "gtest/gtest.h"

#include "Core/editorcore.h"
#include "Gui/sceneview.h"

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
        }
    }
}
