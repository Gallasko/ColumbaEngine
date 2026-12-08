#include "stdafx.h"

#include <filesystem>
#include <fstream>
#include <memory>

#include "gtest/gtest.h"

#include "Init/scriptmodules.h"

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "Renderer/renderer.h"
#include "Renderer/renderernativemodule.h"
#include "Input/input.h"
#include "UI/themesystem.h"
#include "Systems/windowrequests.h"
#include "logger.h"

#include "mocklogger.h"
#include "bundlefixture.h"
#include "Helpers/osmodule.h"

namespace pg
{
    namespace test
    {
        namespace
        {
            // What Window::initEngine has by the time it shares the modules
            struct ModulesFixture
            {
                EntitySystem ecs;
                MasterRenderer renderer;
                Input input;
                WindowRequests window;
                std::shared_ptr<Logger::LogSink> sink = std::make_shared<TerminalSink>();
                std::unique_ptr<VM> bootVm = std::make_unique<VM>();

                ModulesFixture()
                {
                    ecs.createSystem<ThemeSystem>();

                    // The window's VM is set up before the modules exist
                    ecs.setupVm(*bootVm);

                    registerScriptModules(&ecs, bootVm.get(), &renderer, &input, sink, &window);
                }
            };
        }

        TEST(script_modules_test, a_vm_set_up_later_has_every_module)
        {
            MockLogger logger;

            ModulesFixture fixture;

            auto vm = std::make_unique<VM>();
            fixture.ecs.setupVm(*vm);

            auto result = vm->interpretFromText(
                "import \"renderer\"\n"
                "import \"input\"\n"
                "import \"log\"\n"
                "import \"theme\"\n"
                "var k = KEY_SPACE\n");

            ASSERT_EQ(result, InterpretResult::OK);
            EXPECT_TRUE(IS_INT(vm->findGlobal("k")));
        }

        TEST(script_modules_test, every_vm_reaches_the_window)
        {
            MockLogger logger;

            ModulesFixture fixture;
            fixture.window.setCurrentSize(640, 480);

            auto vm = std::make_unique<VM>();
            fixture.ecs.setupVm(*vm);

            auto result = vm->interpretFromText(
                "import \"window\"\n"
                "setTitle(\"Hooks\")\n"
                "var s = size()\n"
                "var w = s.width\n");

            ASSERT_EQ(result, InterpretResult::OK);
            EXPECT_EQ(AS_INT(vm->findGlobal("w")), 640);

            auto title = fixture.window.takeTitle();
            ASSERT_TRUE(title.has_value());
            EXPECT_EQ(*title, "Hooks");
        }

        TEST(script_modules_test, the_boot_vm_gets_input_and_theme)
        {
            MockLogger logger;

            ModulesFixture fixture;

            auto result = fixture.bootVm->interpretFromText(
                "import \"input\"\n"
                "import \"theme\"\n"
                "var k = KEY_SPACE\n");

            ASSERT_EQ(result, InterpretResult::OK);
            EXPECT_TRUE(IS_INT(fixture.bootVm->findGlobal("k")));
        }

        namespace
        {
            // A 1x1 PNG written to the temp folder, so a load gets past stbi to the GL upload
            std::string writeTinyPng(const std::string& name)
            {
                static const unsigned char bytes[] = { 0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0xfc, 0xcf, 0xc0, 0x50, 0x0f, 0x00, 0x04, 0x85, 0x01, 0x80, 0x84, 0xa9, 0x8c, 0x21, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82 };

                auto path = std::filesystem::temp_directory_path() / name;
                std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes), sizeof(bytes));

                return path.string();
            }

            // A renderer that cannot upload now (no ECS: no GL context, no render pass),
            // as a hook running on an ECS worker sees it, and a VM with its renderer module
            struct RendererModuleFixture
            {
                MasterRenderer renderer;
                std::unique_ptr<VM> vm = std::make_unique<VM>();

                RendererModuleFixture()
                {
                    vm->addNativeModule("renderer", RendererNativeModule{&renderer});
                }
            };
        }

        TEST(renderer_module_test, load_texture_waits_for_the_render_pass)
        {
            MockLogger logger;

            RendererModuleFixture fixture;
            auto png = writeTinyPng("pg_renderer_module_tex.png");

            auto result = fixture.vm->interpretFromText("import \"renderer\"\nloadTexture(\"tiny\", \"" + png + "\")\n");

            ASSERT_EQ(result, InterpretResult::OK);

            // Queued for the render pass: no GL call happened on this thread
            EXPECT_FALSE(fixture.renderer.hasTexture("tiny"));
        }

        TEST(renderer_module_test, load_atlas_texture_waits_for_the_render_pass)
        {
            MockLogger logger;

            RendererModuleFixture fixture;
            auto png = writeTinyPng("pg_renderer_module_atlas.png");

            auto result = fixture.vm->interpretFromText("import \"renderer\"\nloadAtlasTexture(\"tinyAtlas\", \"" + png + "\", \"none.atlas\")\n");

            ASSERT_EQ(result, InterpretResult::OK);
            EXPECT_FALSE(fixture.renderer.hasTexture("tinyAtlas"));
        }

        TEST(renderer_module_test, load_shader_is_refused_when_it_cannot_compile_now)
        {
            MockLogger logger;

            RendererModuleFixture fixture;

            auto result = fixture.vm->interpretFromText("import \"renderer\"\nloadShader(\"s\", \"a.vs\", \"a.fs\")\n");

            EXPECT_EQ(result, InterpretResult::RUNTIME_ERROR);
        }

        TEST(BundledReads, ListDirSeesTheBundle)
        {
            MockLogger logger;

            BundleOnly b({{"bundle_d/a.txt", "a"}, {"bundle_d/s/b.txt", "b"}});

            EntitySystem ecs;
            VM vm;
            ecs.setupVm(vm);
            vm.addNativeModule("os", OsModule{});

            ASSERT_EQ(vm.interpretFromText("import \"os\" as os\nfor (var n : os.listDir(\"bundle_d\"))\n{\n    __dprint(n)\n}\n"), InterpretResult::OK);
            EXPECT_EQ(vm.testOutput, "a.txt\ns\n");

            EXPECT_EQ(vm.interpretFromText("import \"os\" as os\nos.listDir(\"bundle_d/a.txt\")\n"), InterpretResult::RUNTIME_ERROR);
            EXPECT_EQ(vm.interpretFromText("import \"os\" as os\nos.listDir(\"bundle_d/missing\")\n"), InterpretResult::RUNTIME_ERROR);
        }

        // A folder of the bundle is a folder to isDir, as it is one to listDir
        TEST(BundledReads, IsDirSeesTheBundle)
        {
            MockLogger logger;

            BundleOnly b({{"bundle_i/a.txt", "a"}, {"bundle_i/s/b.txt", "b"}});

            EntitySystem ecs;
            VM vm;
            ecs.setupVm(vm);
            vm.addNativeModule("os", OsModule{});

            ASSERT_EQ(vm.interpretFromText("import \"os\" as os\n__dprint(os.isDir(\"bundle_i\"))\n__dprint(os.isDir(\"bundle_i/s\"))\n"
                                           "__dprint(os.isDir(\"bundle_i/a.txt\"))\n__dprint(os.isDir(\"bundle_i/missing\"))\n"), InterpretResult::OK);
            EXPECT_EQ(vm.testOutput, "true\ntrue\nfalse\nfalse\n");
        }

        TEST(BundledReads, FileNativesReadTheBundle)
        {
            MockLogger logger;

            BundleOnly b({{"bundle_r/t.txt", "hi"}});

            EntitySystem ecs;
            VM vm;
            ecs.setupVm(vm);

            ASSERT_EQ(vm.interpretFromText("import \"file\"\n__dprint(readFileExact(\"bundle_r/t.txt\"))\n__dprint(fileExists(\"bundle_r/t.txt\"))\n__dprint(fileExists(\"bundle_r/none.txt\"))\n"), InterpretResult::OK);
            EXPECT_EQ(vm.testOutput, "hi\ntrue\nfalse\n");
        }
    }
}
