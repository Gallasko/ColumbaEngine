#include "stdafx.h"

#include <filesystem>
#include <fstream>

#include "gtest/gtest.h"

#include "Core/editorproject.h"
#include "Core/scenesession.h"
#include "Core/history.h"
#include "Core/commands.h"

#include "editorfixture.h"
#include "mocklogger.h"

namespace pg
{
    namespace editor
    {
        namespace test
        {
            namespace fs = std::filesystem;

            namespace
            {
                // A fresh, empty folder of the test's own
                std::string emptyFolder(const std::string& name)
                {
                    auto folder = fs::temp_directory_path() / ("pg_editor_project_" + name);
                    fs::remove_all(folder);
                    fs::create_directories(folder);

                    return folder.string();
                }
            }

            TEST(editor_project_test, create_then_open)
            {
                MockLogger logger;
                auto folder = emptyFolder("create");

                EditorProject created;
                std::string error;
                ASSERT_TRUE(createProject(folder, "My game", created, error)) << error;

                EXPECT_TRUE(fs::is_regular_file(fs::path(folder) / "project.sz"));
                EXPECT_TRUE(fs::is_regular_file(fs::path(folder) / "scenes" / "main.sz"));
                EXPECT_TRUE(fs::is_directory(fs::path(folder) / "assets"));
                EXPECT_TRUE(fs::is_directory(fs::path(folder) / "systems"));
                EXPECT_FALSE(fs::exists(fs::path(folder) / "main.pg"));

                EditorProject opened;
                std::vector<std::string> errors;
                ASSERT_TRUE(openProject(folder, opened, errors)) << (errors.empty() ? "" : errors[0]);

                EXPECT_EQ(opened.file.name, "My game");
                EXPECT_EQ(opened.file.scene, "main");
                EXPECT_EQ(opened.file.width, 1280);
                EXPECT_EQ(fs::path(opened.path("scenes/main.sz")), fs::path(folder) / "scenes" / "main.sz");
            }

            TEST(editor_project_test, create_refuses_a_non_empty_folder)
            {
                auto folder = emptyFolder("busy");
                std::ofstream(fs::path(folder) / "notes.txt") << "mine";

                EditorProject created;
                std::string error;
                EXPECT_FALSE(createProject(folder, "x", created, error));
                EXPECT_NE(error.find("not empty"), std::string::npos) << error;
                EXPECT_FALSE(fs::exists(fs::path(folder) / "project.sz"));
            }

            TEST(editor_project_test, open_without_project_sz_is_refused)
            {
                auto folder = emptyFolder("noproject");

                EditorProject opened;
                std::vector<std::string> errors;
                EXPECT_FALSE(openProject(folder, opened, errors));

                ASSERT_EQ(errors.size(), 1u);
                EXPECT_NE(errors[0].find(folder), std::string::npos) << errors[0];
            }

            TEST(editor_project_test, recent_keeps_ten_newest_first_and_drops_missing_folders)
            {
                Preferences preferences;

                std::vector<std::string> folders;

                for (int i = 0; i < 12; ++i)
                    folders.push_back(emptyFolder("recent" + std::to_string(i)));

                for (const auto& folder : folders)
                    addRecent(preferences, folder);

                ASSERT_EQ(preferences.recent.size(), 10u);
                EXPECT_EQ(preferences.recent[0], folders[11]);
                EXPECT_EQ(preferences.recent[9], folders[2]);

                // Opened again: back on top, once
                addRecent(preferences, folders[5]);
                EXPECT_EQ(preferences.recent[0], folders[5]);
                EXPECT_EQ(std::count(preferences.recent.begin(), preferences.recent.end(), folders[5]), 1);

                // A folder gone is dropped when the list is next touched
                fs::remove_all(folders[11]);
                addRecent(preferences, folders[4]);
                EXPECT_EQ(std::count(preferences.recent.begin(), preferences.recent.end(), folders[11]), 0);
            }

            TEST(editor_project_test, preferences_round_trip)
            {
                auto folder = emptyFolder("preferences");
                auto path = (fs::path(folder) / "editor.sz").string();

                Preferences preferences;
                preferences.recent = {folder};
                preferences.gridStep = 32.0f;
                preferences.gridSnap = false;

                savePreferences(path, preferences);

                auto read = loadPreferences(path);
                EXPECT_EQ(read.recent, preferences.recent);
                EXPECT_FLOAT_EQ(read.gridStep, 32.0f);
                EXPECT_FALSE(read.gridSnap);

                // A missing file gives the defaults
                auto none = loadPreferences((fs::path(folder) / "none.sz").string());
                EXPECT_TRUE(none.recent.empty());
                EXPECT_FLOAT_EQ(none.gridStep, 16.0f);
                EXPECT_TRUE(none.gridSnap);
            }

            TEST(scene_session_test, dirty_follows_the_history)
            {
                EditorFixture fixture;
                auto id = fixture.makeSprite(10);

                History history(fixture.ecs);
                SceneSession session;
                session.name = "main";
                session.savedRevision = history.revision();

                EXPECT_FALSE(session.dirty(history));

                history.execute(setField(id, "PositionComponent", "x", "10", "50"));
                EXPECT_TRUE(session.dirty(history));

                session.savedRevision = history.revision();
                EXPECT_FALSE(session.dirty(history));

                history.undo();
                EXPECT_TRUE(session.dirty(history));
            }

            TEST(scene_session_test, save_then_load_brings_the_scene_back)
            {
                MockLogger logger;
                auto folder = emptyFolder("session");

                EditorProject project;
                std::string error;
                ASSERT_TRUE(createProject(folder, "x", project, error)) << error;

                EditorFixture fixture;
                fixture.makeSprite(40);

                History history(fixture.ecs);
                SceneSession session;
                session.name = "main";

                history.execute(setField(fixture.sceneIds()[0], "PositionComponent", "x", "40", "44"));

                saveScene(fixture.ecs, project, session, history);
                fixture.run();

                EXPECT_FALSE(session.dirty(history));

                loadScene(fixture.ecs, project, session, "main");
                fixture.run(12);

                auto ids = fixture.sceneIds();
                ASSERT_EQ(ids.size(), 1u);
                EXPECT_FLOAT_EQ(fixture.x(ids[0]), 44.0f);
            }

            TEST(scene_session_test, a_saved_scene_has_world_positions_and_viewport_0)
            {
                MockLogger logger;
                auto folder = emptyFolder("viewport");

                EditorProject project;
                std::string error;
                ASSERT_TRUE(createProject(folder, "x", project, error)) << error;

                {
                    EditorFixture fixture;
                    auto id = fixture.makeSprite(40);

                    // In the editor a scene entity draws through the editor camera's viewport
                    auto viewport = fixture.ecs.getComponent<ViewportComponent>(id);
                    ASSERT_NE(viewport, nullptr);
                    viewport->setViewport(1);
                    fixture.run();

                    History history(fixture.ecs);
                    SceneSession session;
                    session.name = "main";

                    saveScene(fixture.ecs, project, session, history);
                    fixture.run();

                    // Saving leaves the editor's view as it was
                    EXPECT_EQ(fixture.ecs.getComponent<ViewportComponent>(id)->viewport, 1u);
                }

                // What the runner gets: the world position, viewport 0
                EditorFixture reader;
                SceneSession session;
                loadScene(reader.ecs, project, session, "main");
                reader.run(12);

                auto ids = reader.sceneIds();
                ASSERT_EQ(ids.size(), 1u);
                EXPECT_FLOAT_EQ(reader.x(ids[0]), 40.0f);

                auto viewport = reader.ecs.getComponent<ViewportComponent>(ids[0]);
                ASSERT_NE(viewport, nullptr);
                EXPECT_EQ(viewport->viewport, 0u);
            }
        }
    }
}
