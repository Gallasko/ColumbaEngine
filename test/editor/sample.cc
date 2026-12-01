#include "stdafx.h"

#include <cstdlib>
#include <filesystem>

#include "gtest/gtest.h"

#include "2D/texture.h"
#include "UI/ttftext.h"
#include "Systems/coresystems.h"

#include "Core/assetimport.h"
#include "Core/editorproject.h"
#include "Core/history.h"
#include "Core/scenesession.h"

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
                const fs::path repo = fs::path(__FILE__).parent_path().parent_path().parent_path();
            }

            // The phase 1 sample project, made with the editor's own code: what New project, Import, the context
            // menu, a drag onto the scene and Save do. Set EDITOR_SAMPLE_OUT to write it somewhere (the repo's
            // /examples/Columba/samples/project); otherwise it goes to a temp folder and is only checked
            TEST(editor_sample_test, the_project_sample_is_made_by_the_editor_core)
            {
                MockLogger logger;

                const char* out = std::getenv("EDITOR_SAMPLE_OUT");
                const fs::path folder = out ? fs::path(out) : fs::temp_directory_path() / "pg_editor_sample";
                fs::remove_all(folder);

                EditorProject project;
                std::string error;
                ASSERT_TRUE(createProject(folder.string(), "Project sample", project, error)) << error;

                project.file.width = 800;
                project.file.height = 600;
                project.file.title = "Project sample";
                project.file.clear = {24, 26, 40};
                ASSERT_TRUE(project.save(error)) << error;

                EditorFixture editor;
                editor.ecs.createSystem<Texture2DComponentSystem>(&editor.renderer);
                auto ttf = editor.ecs.createSystem<TTFTextSystem>(&editor.renderer);
                editor.run();

                History history(editor.ecs);

                std::string name;
                history.execute(importAsset(project, (repo / "examples/Columba/samples/hooks/pointer.png").string(), name, error));
                ASSERT_EQ(name, "pointer") << error;

                history.execute(importAsset(project, (repo / "res/font/Inter/static/Inter_24pt-Regular.ttf").string(), name, error));
                ASSERT_EQ(name, "Inter_24pt-Regular") << error;

                ttf->registerFont(project.path("assets/Inter_24pt-Regular.ttf"), "Inter_24pt-Regular", 48);

                auto place = [&](EntityRef entity, const std::string& label) {
                    editor.ecs.attach<SceneElement>(entity);
                    editor.ecs.attach<EntityName>(entity, label);
                };

                // Three sprites on the grid, one half outside the game frame
                for (const auto& [x, y] : std::vector<std::pair<float, float>>{{96, 96}, {320, 96}, {784, 288}})
                {
                    auto sprite = makeUiTexture(&editor.ecs, 32.0f, 32.0f, "pointer");
                    sprite.get<PositionComponent>()->setX(x);
                    sprite.get<PositionComponent>()->setY(y);
                    place(sprite.entity, "pointer");
                }

                auto shape = makeSimple2DShape(&editor.ecs, Shape2D::Square, 128.0f, 64.0f, {220.0f, 60.0f, 50.0f, 255.0f});
                shape.get<PositionComponent>()->setX(336);
                shape.get<PositionComponent>()->setY(400);
                place(shape.entity, "red block");

                auto text = makeTTFText(&editor.ecs, 96.0f, 480.0f, 0.0f, "Inter_24pt-Regular", "Made in the editor", 0.75f);
                place(text.entity, "title");

                editor.run(3);
                ASSERT_EQ(editor.sceneIds().size(), 5u);

                SceneSession session;
                session.name = "main";
                saveScene(editor.ecs, project, session, history);

                // What the runner reads: the project, its assets and the scene's five entities
                EditorProject reopened;
                std::vector<std::string> errors;
                ASSERT_TRUE(openProject(folder.string(), reopened, errors)) << (errors.empty() ? "" : errors[0]);
                EXPECT_EQ(reopened.file.assets.size(), 2u);
                EXPECT_EQ(reopened.file.width, 800);

                EditorFixture reader;
                reader.ecs.createSystem<Texture2DComponentSystem>(&reader.renderer);
                reader.ecs.createSystem<TTFTextSystem>(&reader.renderer);
                reader.run();

                SceneSession readSession;
                loadScene(reader.ecs, reopened, readSession, "main");
                reader.run(12);

                EXPECT_EQ(reader.sceneIds().size(), 5u);
            }
        }
    }
}
