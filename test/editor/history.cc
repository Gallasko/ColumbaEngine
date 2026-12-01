#include "stdafx.h"

#include <filesystem>
#include <fstream>
#include <memory>

#include "gtest/gtest.h"

#include "Core/history.h"
#include "Core/commands.h"

#include "editorfixture.h"

namespace pg
{
    namespace editor
    {
        namespace test
        {
            namespace fs = std::filesystem;

            TEST(history_test, set_field_undo_redo)
            {
                EditorFixture fixture;
                auto id = fixture.makeSprite(10);

                History history(fixture.ecs);

                history.execute(setField(id, "PositionComponent", "x", "10", "50"));
                fixture.run();
                EXPECT_FLOAT_EQ(fixture.x(id), 50.0f);

                ASSERT_TRUE(history.undo());
                fixture.run();
                EXPECT_FLOAT_EQ(fixture.x(id), 10.0f);

                ASSERT_TRUE(history.redo());
                fixture.run();
                EXPECT_FLOAT_EQ(fixture.x(id), 50.0f);
            }

            TEST(history_test, a_group_is_one_step)
            {
                EditorFixture fixture;
                auto id = fixture.makeSprite(10);

                History history(fixture.ecs);

                history.beginGroup("Move");
                history.execute(setField(id, "PositionComponent", "x", "10", "20"));
                history.execute(setField(id, "PositionComponent", "x", "20", "30"));
                history.execute(setField(id, "PositionComponent", "x", "30", "40"));
                history.endGroup();
                fixture.run();

                EXPECT_FLOAT_EQ(fixture.x(id), 40.0f);

                ASSERT_TRUE(history.undo());
                fixture.run();
                EXPECT_FLOAT_EQ(fixture.x(id), 10.0f);

                EXPECT_FALSE(history.undo());

                ASSERT_TRUE(history.redo());
                fixture.run();
                EXPECT_FLOAT_EQ(fixture.x(id), 40.0f);
            }

            TEST(history_test, undo_past_a_delete_follows_the_new_id)
            {
                EditorFixture fixture;
                auto id = fixture.makeSprite(10);

                History history(fixture.ecs);

                history.execute(setField(id, "PositionComponent", "x", "10", "50"));
                fixture.run();

                history.execute(deleteEntity(id));
                fixture.run();
                EXPECT_EQ(fixture.sceneIds().size(), 0u);

                // The delete undone: back, under a new id, where it was
                ASSERT_TRUE(history.undo());
                fixture.run();

                auto ids = fixture.sceneIds();
                ASSERT_EQ(ids.size(), 1u);
                EXPECT_FLOAT_EQ(fixture.x(ids[0]), 50.0f);

                // The move undone on the entity under its new id
                ASSERT_TRUE(history.undo());
                fixture.run();
                EXPECT_FLOAT_EQ(fixture.x(ids[0]), 10.0f);

                ASSERT_TRUE(history.redo());
                fixture.run();
                EXPECT_FLOAT_EQ(fixture.x(ids[0]), 50.0f);

                ASSERT_TRUE(history.redo());
                fixture.run();
                EXPECT_EQ(fixture.sceneIds().size(), 0u);
            }

            TEST(history_test, duplicate_is_a_copy_offset)
            {
                EditorFixture fixture;
                auto id = fixture.makeSprite(10);

                History history(fixture.ecs);

                history.execute(duplicateEntity(id, 16, 16));
                fixture.run();

                auto ids = fixture.sceneIds();
                ASSERT_EQ(ids.size(), 2u);

                auto copy = ids[0] == id ? ids[1] : ids[0];
                EXPECT_FLOAT_EQ(fixture.x(copy), 26.0f);
                EXPECT_FLOAT_EQ(fixture.ecs.getEntity(copy)->get<PositionComponent>()->y, 16.0f);
                EXPECT_TRUE(fixture.ecs.getEntity(copy)->has<Simple2DObject>());

                ASSERT_TRUE(history.undo());
                fixture.run();
                EXPECT_EQ(fixture.sceneIds(), std::vector<_unique_id>{id});
            }

            TEST(history_test, detach_then_undo_keeps_the_fields)
            {
                EditorFixture fixture;
                auto id = fixture.makeSprite(10);

                History history(fixture.ecs);

                history.execute(detachComponent(id, "Simple2DObject"));
                fixture.run();
                EXPECT_FALSE(fixture.ecs.getEntity(id)->has<Simple2DObject>());

                ASSERT_TRUE(history.undo());
                fixture.run();

                ASSERT_TRUE(fixture.ecs.getEntity(id)->has<Simple2DObject>());

                auto colors = fixture.ecs.getEntity(id)->get<Simple2DObject>()->getColors();
                EXPECT_FLOAT_EQ(colors.x, 10.0f);
                EXPECT_FLOAT_EQ(colors.y, 20.0f);
                EXPECT_FLOAT_EQ(colors.z, 30.0f);
            }

            TEST(history_test, attach_then_undo_removes_it)
            {
                EditorFixture fixture;
                auto id = fixture.makeSprite(10);

                History history(fixture.ecs);

                history.execute(detachComponent(id, "Simple2DObject"));
                fixture.run();

                history.execute(attachComponent(id, "Simple2DObject"));
                fixture.run();
                EXPECT_TRUE(fixture.ecs.getEntity(id)->has<Simple2DObject>());

                ASSERT_TRUE(history.undo());
                fixture.run();
                EXPECT_FALSE(fixture.ecs.getEntity(id)->has<Simple2DObject>());
            }

            TEST(history_test, write_file_undo_restores_the_old_contents_or_absence)
            {
                EditorFixture fixture;
                History history(fixture.ecs);

                auto folder = fs::temp_directory_path() / "pg_editor_history_files";
                fs::remove_all(folder);
                fs::create_directories(folder);

                const auto fresh = (folder / "fresh.txt").string();
                const auto old = (folder / "old.txt").string();
                std::ofstream(old) << "old";

                auto read = [](const std::string& path) {
                    std::ifstream file(path);
                    return std::string(std::istreambuf_iterator<char>(file), {});
                };

                history.execute(writeFile(fresh, std::string("a")));
                EXPECT_EQ(read(fresh), "a");

                history.execute(writeFile(old, std::string("new")));
                EXPECT_EQ(read(old), "new");

                history.execute(writeFile(old, std::nullopt));
                EXPECT_FALSE(fs::exists(old));

                ASSERT_TRUE(history.undo());
                EXPECT_EQ(read(old), "new");

                ASSERT_TRUE(history.undo());
                EXPECT_EQ(read(old), "old");

                ASSERT_TRUE(history.undo());
                EXPECT_FALSE(fs::exists(fresh));

                ASSERT_TRUE(history.redo());
                EXPECT_EQ(read(fresh), "a");
            }

            TEST(history_test, copy_file_undo_removes_the_copy)
            {
                EditorFixture fixture;
                History history(fixture.ecs);

                auto folder = fs::temp_directory_path() / "pg_editor_history_copy";
                fs::remove_all(folder);
                fs::create_directories(folder);

                const auto from = (folder / "from.png").string();
                const auto to = (folder / "to.png").string();
                std::ofstream(from) << "png";

                history.execute(copyFile(from, to));
                EXPECT_TRUE(fs::exists(to));

                ASSERT_TRUE(history.undo());
                EXPECT_FALSE(fs::exists(to));
                EXPECT_TRUE(fs::exists(from));
            }

            TEST(history_test, revision_moves_on_every_change)
            {
                EditorFixture fixture;
                auto id = fixture.makeSprite(10);

                History history(fixture.ecs);

                auto r0 = history.revision();

                history.execute(setField(id, "PositionComponent", "x", "10", "50"));
                auto r1 = history.revision();
                EXPECT_NE(r1, r0);

                history.undo();
                auto r2 = history.revision();
                EXPECT_NE(r2, r1);

                history.redo();
                auto r3 = history.revision();
                EXPECT_NE(r3, r2);

                history.push(setField(id, "PositionComponent", "x", "50", "60"));
                EXPECT_NE(history.revision(), r3);
            }
        }
    }
}
