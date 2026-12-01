#include "stdafx.h"

#include <filesystem>
#include <fstream>

#include "gtest/gtest.h"

#include "Core/assetimport.h"
#include "Core/history.h"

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
                std::string read(const fs::path& path)
                {
                    std::ifstream file(path);
                    return std::string(std::istreambuf_iterator<char>(file), {});
                }

                // A new project, and a folder of files to import from
                struct ImportFixture
                {
                    fs::path root;
                    fs::path outside;
                    EditorProject project;
                    EditorFixture editor;
                    History history{editor.ecs};

                    explicit ImportFixture(const std::string& name)
                    {
                        root = fs::temp_directory_path() / ("pg_editor_import_" + name);
                        fs::remove_all(root);
                        outside = root / "outside";
                        fs::create_directories(outside);

                        std::string error;
                        EXPECT_TRUE(createProject((root / "game").string(), "x", project, error)) << error;
                    }

                    fs::path file(const std::string& name, const std::string& contents)
                    {
                        auto path = outside / name;
                        std::ofstream(path) << contents;
                        return path;
                    }

                    ProjectFile onDisk()
                    {
                        ProjectFile file;
                        std::vector<std::string> errors;
                        EXPECT_TRUE(readProjectFile(project.path("project.sz"), file, errors));
                        return file;
                    }
                };
            }

            TEST(asset_import_test, kind_from_the_file)
            {
                ImportFixture fixture("kind");

                EXPECT_EQ(kindOf(fixture.file("ball.png", "png").string()), AssetKind::Texture);

                fixture.file("tiles.json", "{}");
                EXPECT_EQ(kindOf(fixture.file("tiles.png", "png").string()), AssetKind::Atlas);

                EXPECT_EQ(kindOf(fixture.file("mono.ttf", "ttf").string()), AssetKind::Font);
                EXPECT_EQ(kindOf(fixture.file("mono.otf", "otf").string()), AssetKind::Font);
                EXPECT_EQ(kindOf(fixture.file("notes.txt", "txt").string()), std::nullopt);
            }

            TEST(asset_import_test, import_copies_and_adds_the_entry)
            {
                MockLogger logger;
                ImportFixture fixture("copy");

                std::string name, error;
                auto command = importAsset(fixture.project, fixture.file("ball.png", "png").string(), name, error);
                ASSERT_NE(command, nullptr) << error;
                EXPECT_EQ(name, "ball");

                fixture.history.execute(std::move(command));

                EXPECT_EQ(read(fixture.project.path("assets/ball.png")), "png");

                auto file = fixture.onDisk();
                ASSERT_EQ(file.assets.size(), 1u);
                EXPECT_EQ(file.assets[0].name, "ball");
                EXPECT_EQ(file.assets[0].path, "assets/ball.png");
                EXPECT_EQ(file.assets[0].kind, "texture");

                // The project in memory follows the file
                ASSERT_EQ(fixture.project.file.assets.size(), 1u);
            }

            TEST(asset_import_test, an_atlas_brings_its_description)
            {
                ImportFixture fixture("atlas");
                fixture.file("tiles.json", "{\"frames\": []}");

                std::string name, error;
                fixture.history.execute(importAsset(fixture.project, fixture.file("tiles.png", "png").string(), name, error));

                EXPECT_TRUE(fs::exists(fixture.project.path("assets/tiles.json")));

                auto file = fixture.onDisk();
                ASSERT_EQ(file.assets.size(), 1u);
                EXPECT_EQ(file.assets[0].kind, "atlas");
                EXPECT_EQ(file.assets[0].atlas, "assets/tiles.json");
            }

            TEST(asset_import_test, undo_removes_the_file_and_the_entry)
            {
                ImportFixture fixture("undo");

                std::string name, error;
                fixture.history.execute(importAsset(fixture.project, fixture.file("ball.png", "png").string(), name, error));

                ASSERT_TRUE(fixture.history.undo());
                EXPECT_FALSE(fs::exists(fixture.project.path("assets/ball.png")));
                EXPECT_TRUE(fixture.onDisk().assets.empty());
                EXPECT_TRUE(fixture.project.file.assets.empty());

                ASSERT_TRUE(fixture.history.redo());
                EXPECT_TRUE(fs::exists(fixture.project.path("assets/ball.png")));
                EXPECT_EQ(fixture.onDisk().assets.size(), 1u);
                EXPECT_EQ(fixture.project.file.assets.size(), 1u);
            }

            TEST(asset_import_test, a_second_file_of_that_name_gets_a_new_name)
            {
                ImportFixture fixture("second");

                std::string name, error;
                fixture.history.execute(importAsset(fixture.project, fixture.file("ball.png", "first").string(), name, error));

                fs::create_directories(fixture.outside / "other");
                auto second = fixture.outside / "other" / "ball.png";
                std::ofstream(second) << "second";

                fixture.history.execute(importAsset(fixture.project, second.string(), name, error));
                EXPECT_EQ(name, "ball_2");

                EXPECT_EQ(read(fixture.project.path("assets/ball.png")), "first");
                EXPECT_EQ(read(fixture.project.path("assets/ball_2.png")), "second");

                auto file = fixture.onDisk();
                ASSERT_EQ(file.assets.size(), 2u);
                EXPECT_EQ(file.assets[1].name, "ball_2");
                EXPECT_EQ(file.assets[1].path, "assets/ball_2.png");
            }

            TEST(asset_import_test, a_file_already_in_assets_is_not_copied)
            {
                ImportFixture fixture("inside");

                auto inside = fs::path(fixture.project.path("assets/hero.png"));
                std::ofstream(inside) << "hero";

                std::string name, error;
                fixture.history.execute(importAsset(fixture.project, inside.string(), name, error));

                EXPECT_EQ(name, "hero");
                EXPECT_EQ(read(inside), "hero");

                auto file = fixture.onDisk();
                ASSERT_EQ(file.assets.size(), 1u);
                EXPECT_EQ(file.assets[0].path, "assets/hero.png");

                // Undo forgets the entry, and leaves the file it did not copy
                fixture.history.undo();
                EXPECT_TRUE(fs::exists(inside));
            }

            TEST(asset_import_test, a_file_of_no_known_kind_is_refused)
            {
                ImportFixture fixture("unknown");

                std::string name, error;
                EXPECT_EQ(importAsset(fixture.project, fixture.file("notes.txt", "txt").string(), name, error), nullptr);
                EXPECT_NE(error.find("notes.txt"), std::string::npos) << error;
            }
        }
    }
}
