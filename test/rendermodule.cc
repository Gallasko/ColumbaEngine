#include "stdafx.h"

#include <memory>

#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "Renderer/renderer.h"
#include "Renderer/renderernativemodule.h"
#include "Helpers/openglobject.h"

#include "mocklogger.h"

namespace pg
{
    namespace test
    {
        namespace
        {
            // A VM with the renderer module on a renderer that has no GL: what is queued is not run
            struct RenderFixture
            {
                MasterRenderer renderer;
                std::unique_ptr<VM> vm = std::make_unique<VM>();

                RenderFixture()
                {
                    vm->addNativeModule("renderer", RendererNativeModule{&renderer});
                }

                InterpretResult run(const std::string& text)
                {
                    return vm->interpretFromText("import \"renderer\"\n" + text);
                }

                int64_t intOf(const std::string& global) { return AS_INT(vm->findGlobal(global)); }
            };
        }

        TEST(render_module_test, image_size_reads_a_png)
        {
            MockLogger logger;

            RenderFixture fixture;

            ASSERT_EQ(fixture.run("var s = imageSize(\"res/sprites/bazooka.png\")\nvar w = s.width\nvar h = s.height\n"), InterpretResult::OK);

            EXPECT_EQ(fixture.intOf("w"), 128);
            EXPECT_EQ(fixture.intOf("h"), 64);
        }

        TEST(render_module_test, a_missing_image_is_an_error)
        {
            MockLogger logger;

            RenderFixture fixture;

            EXPECT_EQ(fixture.run("var s = imageSize(\"nope.png\")\n"), InterpretResult::RUNTIME_ERROR);
        }

        TEST(render_module_test, a_grid_atlas_counts_its_frames)
        {
            MockLogger logger;

            RenderFixture fixture;

            ASSERT_EQ(fixture.run(
                "var a = loadGridAtlas(\"g\", \"res/sprites/bazooka.png\", 16, 32)\n"
                "var c = a.columns\nvar r = a.rows\nvar n = a.count\n"), InterpretResult::OK);

            EXPECT_EQ(fixture.intOf("c"), 8);
            EXPECT_EQ(fixture.intOf("r"), 2);
            EXPECT_EQ(fixture.intOf("n"), 16);
        }

        TEST(render_module_test, a_frame_larger_than_the_image_is_an_error)
        {
            MockLogger logger;

            RenderFixture fixture;

            EXPECT_EQ(fixture.run("var a = loadGridAtlas(\"g\", \"res/sprites/bazooka.png\", 256, 16)\n"), InterpretResult::RUNTIME_ERROR);
            EXPECT_EQ(fixture.run("var b = loadGridAtlas(\"g\", \"res/sprites/bazooka.png\", 0, 16)\n"), InterpretResult::RUNTIME_ERROR);
        }
    
        // A frame asked before its atlas is in (an atlas loaded from a hook is added by the next render pass)
        TEST(render_module_test, an_unknown_atlas_gives_an_empty_frame)
        {
            MockLogger logger;

            MasterRenderer renderer;

            EXPECT_NO_THROW(renderer.getAtlasTexture("nope", "3"));
        }

        // The desktop shader prelude: web and Android get the ES one, behind PG_GLES
        TEST(Gles, TheDesktopShaderPrelude)
        {
            EXPECT_EQ(shaderPrelude(), "#version 330 core\n");
        }
    }
}
