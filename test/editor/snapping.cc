#include "stdafx.h"

#include "gtest/gtest.h"

#include "Core/snapping.h"

namespace pg
{
    namespace editor
    {
        namespace test
        {
            TEST(snapping_test, snap_rounds_to_the_nearest_step)
            {
                EXPECT_FLOAT_EQ(snap(17.0f, 16.0f), 16.0f);
                EXPECT_FLOAT_EQ(snap(24.0f, 16.0f), 32.0f);
                EXPECT_FLOAT_EQ(snap(-9.0f, 16.0f), -16.0f);
                EXPECT_FLOAT_EQ(snap(7.3f, 0.0f), 7.3f);
                EXPECT_FLOAT_EQ(snap(7.3f, -4.0f), 7.3f);
            }

            TEST(snapping_test, screen_world_round_trip)
            {
                for (float zoom : {1.0f, 2.0f, 0.5f})
                {
                    EditorCameraView camera{-120.0f, 40.0f, zoom};

                    auto world = screenToWorld(camera, 300.0f, 200.0f);
                    EXPECT_FLOAT_EQ(world.x, -120.0f + 300.0f / zoom);
                    EXPECT_FLOAT_EQ(world.y, 40.0f + 200.0f / zoom);

                    auto screen = worldToScreen(camera, world.x, world.y);
                    EXPECT_FLOAT_EQ(screen.x, 300.0f);
                    EXPECT_FLOAT_EQ(screen.y, 200.0f);
                }
            }

            TEST(snapping_test, zoom_keeps_the_point_under_the_mouse)
            {
                EditorCameraView camera{100.0f, 50.0f, 1.0f};

                auto before = screenToWorld(camera, 400.0f, 300.0f);
                auto zoomed = zoomAt(camera, 2.0f, 400.0f, 300.0f);
                auto after = screenToWorld(zoomed, 400.0f, 300.0f);

                EXPECT_FLOAT_EQ(zoomed.zoom, 2.0f);
                EXPECT_FLOAT_EQ(after.x, before.x);
                EXPECT_FLOAT_EQ(after.y, before.y);

                // Clamped to 0.25..8
                EXPECT_FLOAT_EQ(zoomAt(camera, 100.0f, 0.0f, 0.0f).zoom, 8.0f);
                EXPECT_FLOAT_EQ(zoomAt(camera, 0.01f, 0.0f, 0.0f).zoom, 0.25f);
            }
        }
    }
}
