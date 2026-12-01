#include "stdafx.h"

#include <filesystem>
#include <fstream>

#include "gtest/gtest.h"

#include "Project/projectfile.h"
#include "Project/projectapply.h"
#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "Renderer/renderer.h"
#include "Systems/windowrequests.h"
#include "Scene/scenemanager.h"
#include "2D/position.h"
#include "2D/simple2dobject.h"
#include "2D/texture.h"
#include "UI/ttftext.h"

#include <memory>

#include "mocklogger.h"

namespace pg
{
    namespace test
    {
        namespace
        {
            namespace fs = std::filesystem;

            // A fresh, empty folder of the test's own
            std::string tempFolder(const std::string& name)
            {
                auto folder = fs::temp_directory_path() / ("pg_projectfile_" + name);
                fs::remove_all(folder);
                fs::create_directories(folder);

                return folder.string();
            }

            ProjectAsset asset(const std::string& name, const std::string& path, const std::string& kind)
            {
                ProjectAsset a;
                a.name = name;
                a.path = path;
                a.kind = kind;

                return a;
            }

            // The example of the editor design, section 1
            ProjectFile specExample()
            {
                ProjectFile project;
                project.name = "Block breaker";
                project.width = 800;
                project.height = 600;
                project.title = "Block breaker";
                project.clear = {16, 16, 24};
                project.scene = "main";

                project.assets.push_back(asset("ball", "assets/ball.png", "texture"));

                auto tiles = asset("tiles", "assets/tiles.png", "atlas");
                tiles.atlas = "assets/tiles.json";
                project.assets.push_back(tiles);

                auto title = asset("title", "assets/font.ttf", "font");
                title.size = 32;
                project.assets.push_back(title);

                ProjectComponent brick;
                brick.name = "Brick";
                brick.fields["hp"] = ElementType{1};
                project.components.push_back(brick);

                ProjectComponent paddle;
                paddle.name = "Paddle";
                paddle.fields["speed"] = ElementType{400.0};
                project.components.push_back(paddle);

                project.scripts = {"systems/ball.pg", "systems/ball_brick.pg"};

                return project;
            }
        }

        TEST(project_file_test, write_then_read_is_the_same)
        {
            MockLogger logger;
            const auto path = tempFolder("roundtrip") + "/project.sz";

            std::string error;
            ASSERT_TRUE(saveProjectFile(path, specExample(), error)) << error;

            ProjectFile read;
            std::vector<std::string> errors;
            ASSERT_TRUE(readProjectFile(path, read, errors)) << (errors.empty() ? "" : errors[0]);

            EXPECT_EQ(read.name, "Block breaker");
            EXPECT_EQ(read.width, 800);
            EXPECT_EQ(read.height, 600);
            EXPECT_EQ(read.title, "Block breaker");
            EXPECT_EQ(read.clear, (std::array<int, 3>{16, 16, 24}));
            EXPECT_EQ(read.scene, "main");

            ASSERT_EQ(read.assets.size(), 3u);
            EXPECT_EQ(read.assets[0].name, "ball");
            EXPECT_EQ(read.assets[0].path, "assets/ball.png");
            EXPECT_EQ(parseAssetKind(read.assets[0].kind), AssetKind::Texture);
            EXPECT_EQ(parseAssetKind(read.assets[1].kind), AssetKind::Atlas);
            EXPECT_EQ(read.assets[1].atlas, "assets/tiles.json");
            EXPECT_EQ(parseAssetKind(read.assets[2].kind), AssetKind::Font);
            EXPECT_EQ(read.assets[2].size, 32);

            ASSERT_EQ(read.components.size(), 2u);
            EXPECT_EQ(read.components[0].name, "Brick");
            EXPECT_EQ(read.components[0].fields.at("hp").get<int>(), 1);
            EXPECT_EQ(read.components[1].name, "Paddle");
            EXPECT_EQ(read.components[1].fields.at("speed").getTypeString(), ElementType{400.0}.getTypeString());
            EXPECT_DOUBLE_EQ(read.components[1].fields.at("speed").get<double>(), 400.0);

            EXPECT_EQ(read.scripts, (std::vector<std::string>{"systems/ball.pg", "systems/ball_brick.pg"}));

            EXPECT_EQ(logger.getNbError(), 0);
        }

        TEST(project_file_test, missing_fields_take_defaults)
        {
            const auto path = tempFolder("defaults") + "/project.sz";

            // Only the name, written by hand in the engine's format
            std::ofstream(path) << "1.0.0\nproject: ProjectFile {\n\tname: __PGSA string {x}\n}\n";

            ProjectFile read;
            std::vector<std::string> errors;
            ASSERT_TRUE(readProjectFile(path, read, errors)) << (errors.empty() ? "" : errors[0]);

            EXPECT_EQ(read.name, "x");
            EXPECT_EQ(read.width, 1280);
            EXPECT_EQ(read.height, 720);
            EXPECT_EQ(read.scene, "");
            EXPECT_TRUE(read.assets.empty());
            EXPECT_TRUE(read.components.empty());
            EXPECT_TRUE(read.scripts.empty());
        }

        TEST(project_file_test, each_problem_is_named_by_its_path)
        {
            ProjectFile project;
            project.name = "bad";
            project.width = 0;

            project.assets.push_back(asset("nopath", "", "texture"));
            project.assets.push_back(asset("noise", "assets/noise.wav", "sound"));
            project.assets.push_back(asset("ball", "assets/ball.png", "texture"));
            project.assets.push_back(asset("ball", "assets/ball2.png", "texture"));

            auto font = asset("mono", "assets/mono.ttf", "font");
            font.size = 0;
            project.assets.push_back(font);

            std::vector<std::string> errors;
            EXPECT_FALSE(checkProjectFile(project, errors));

            EXPECT_EQ(errors, (std::vector<std::string>{
                "width: must be positive",
                "assets[0].path: missing",
                "assets[1].kind: must be \"texture\", \"atlas\" or \"font\"",
                "assets[3].name: \"ball\" is used twice",
                "assets[4].size: must be positive",
            }));
        }

        TEST(project_file_test, a_file_without_a_project_is_one_error)
        {
            const auto folder = tempFolder("noproject");

            const auto scene = folder + "/scene.sz";
            std::ofstream(scene) << "1.0.0\nscenedata: SaveData {\n\tonEnterScript: __PGSA string {}\n}\n";

            const auto empty = folder + "/empty.sz";
            std::ofstream(empty) << "";

            for (const auto& path : {scene, empty})
            {
                ProjectFile read;
                std::vector<std::string> errors;
                EXPECT_FALSE(readProjectFile(path, read, errors));

                ASSERT_EQ(errors.size(), 1u) << path;
                EXPECT_EQ(errors[0].rfind("project.sz: no project in this file", 0), 0u) << errors[0];
            }
        }

        TEST(project_file_test, a_missing_file_is_one_error)
        {
            const auto path = tempFolder("missing") + "/project.sz";

            ProjectFile read;
            std::vector<std::string> errors;
            EXPECT_FALSE(readProjectFile(path, read, errors));

            ASSERT_EQ(errors.size(), 1u);
            EXPECT_NE(errors[0].find("no file"), std::string::npos) << errors[0];
        }

        namespace
        {
            // An ECS, a renderer and window requests, the current folder a fresh one of the test's own
            struct ApplyFixture
            {
                fs::path previous = fs::current_path();
                EntitySystem ecs;
                MasterRenderer renderer;
                WindowRequests window;
                std::unique_ptr<VM> vm = std::make_unique<VM>();

                explicit ApplyFixture(const std::string& name)
                {
                    auto folder = fs::path(tempFolder("apply_" + name));
                    fs::current_path(folder);
                }

                ~ApplyFixture() { fs::current_path(previous); }

                void run(int passes = 2)
                {
                    for (int i = 0; i < passes; ++i)
                        ecs.executeOnce();
                }
            };
        }

        TEST(project_apply_test, components_are_owned_with_their_defaults)
        {
            MockLogger logger;
            ApplyFixture fixture("components");

            ProjectFile project;
            project.name = "x";

            ProjectComponent brick;
            brick.name = "Brick";
            brick.fields["hp"] = ElementType{1};
            project.components.push_back(brick);

            std::vector<std::string> errors;
            ASSERT_TRUE(applyProjectSetup(fixture.ecs, fixture.renderer, fixture.window, project, errors)) << (errors.empty() ? "" : errors[0]);

            fixture.ecs.setupVm(*fixture.vm);

            auto result = fixture.vm->interpretFromText(
                "import \"ecs\"\n"
                "var e = createEntity()\n"
                "e.attachComp(\"Brick\")\n"
                "var id = e.__entityId\n");

            ASSERT_EQ(result, InterpretResult::OK) << logger.getLastMessage().message;
            fixture.run();

            auto id = static_cast<_unique_id>(AS_INT(fixture.vm->findGlobal("id")));
            auto component = fixture.ecs.getComponent("Brick", id);
            ASSERT_NE(component, nullptr);
            EXPECT_EQ(component->get<int>("hp"), 1);
        }

        TEST(project_apply_test, a_missing_asset_file_is_an_error)
        {
            MockLogger logger;
            ApplyFixture fixture("missing");

            ProjectFile project;
            project.name = "x";
            project.assets.push_back(asset("ball", "assets/ball.png", "texture"));

            std::vector<std::string> errors;
            EXPECT_FALSE(applyProjectSetup(fixture.ecs, fixture.renderer, fixture.window, project, errors));
            EXPECT_EQ(errors, (std::vector<std::string>{"assets[0] \"ball\": no file assets/ball.png"}));
        }

        TEST(project_apply_test, the_project_sample_loads)
        {
            MockLogger logger;

            const auto sample = fs::path(__FILE__).parent_path().parent_path() / "examples" / "Columba" / "samples" / "project";

            ProjectFile project;
            std::vector<std::string> errors;
            ASSERT_TRUE(readProjectFile((sample / "project.sz").string(), project, errors)) << (errors.empty() ? "" : errors[0]);

            // As the runner: in the project's folder, the project applied around the program
            const auto previous = fs::current_path();
            fs::current_path(sample);

            {
                EntitySystem ecs;
                MasterRenderer renderer;
                WindowRequests window;

                ecs.createSystem<PositionComponentSystem>();
                ecs.createSystem<Simple2DObjectSystem>(&renderer);
                ecs.createSystem<Texture2DComponentSystem>(&renderer);
                ecs.createSystem<TTFTextSystem>(&renderer);
                auto scenes = ecs.createSystem<SceneElementSystem>();

                EXPECT_TRUE(applyProjectSetup(ecs, renderer, window, project, errors)) << (errors.empty() ? "" : errors[0]);
                applyProjectStart(ecs, project);

                for (int i = 0; i < 12; ++i)
                    ecs.executeOnce();

                size_t count = 0;

                for (const auto& element : scenes->view<SceneElement>())
                {
                    (void)element;
                    ++count;
                }

                EXPECT_EQ(count, 5u);
            }

            fs::current_path(previous);
        }
    }
}
