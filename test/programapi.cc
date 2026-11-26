#include "stdafx.h"

#include <filesystem>
#include <fstream>
#include <memory>

#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "Renderer/renderer.h"
#include "2D/position.h"
#include "2D/simple2dobject.h"
#include "Helpers/inputmodule_vm.h"
#include "Input/input.h"
#include "Systems/coresystems.h"
#include "UI/ttftext.h"

#include "mocklogger.h"

namespace pg
{
    namespace test
    {
        namespace
        {
            namespace fs = std::filesystem;

            // A fresh folder holding one main.pg, for the tests that need a file (function handlers do)
            std::string writeProgram(const std::string& name, const std::string& text)
            {
                auto folder = fs::temp_directory_path() / ("pg_programapi_" + name);
                fs::remove_all(folder);
                fs::create_directories(folder);

                auto path = folder / "main.pg";
                std::ofstream(path) << text;

                return path.string();
            }

            // An ECS with a text system and a VM on it; script systems save into a file of the test's own
            struct FontFixture
            {
                EntitySystem ecs;
                MasterRenderer renderer;
                TTFTextSystem* ttf;
                std::unique_ptr<VM> vm = std::make_unique<VM>();

                FontFixture()
                {
                    auto saveFile = fs::temp_directory_path() / (std::string("pg_programapi_") + ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".sz");
                    fs::remove(saveFile);
                    ecs.getComponentRegistry()->setSystemSaveFile(saveFile.string());

                    ecs.createSystem<PositionComponentSystem>();
                    ttf = ecs.createSystem<TTFTextSystem>(&renderer);

                    ecs.setupVm(*vm);
                }
            };
        }

        TEST(program_api_test, mouse_position_is_where_the_mouse_moved)
        {
            MockLogger logger;

            Input input;
            input.registerMouseMove({120.0f, 45.0f}, {0.0f, 0.0f});

            auto vm = std::make_unique<VM>();
            vm->addNativeModule("input", InputModuleVM{&input});

            auto result = vm->interpretFromText(
                "import \"input\"\n"
                "var p = mousePosition()\n"
                "var x = p.x\n"
                "var y = p.y\n");

            ASSERT_EQ(result, InterpretResult::OK);
            EXPECT_DOUBLE_EQ(AS_DOUBLE(vm->findGlobal("x")), 120.0);
            EXPECT_DOUBLE_EQ(AS_DOUBLE(vm->findGlobal("y")), 45.0);
        }

        TEST(program_api_test, a_held_button_is_down)
        {
            MockLogger logger;

            Input input;
            input.registerMouseInput(1, Input::InputState::MOUSEPRESS);

            auto vm = std::make_unique<VM>();
            vm->addNativeModule("input", InputModuleVM{&input});

            auto result = vm->interpretFromText(
                "import \"input\"\n"
                "var left = isMouseDown(MOUSE_LEFT)\n"
                "var right = isMouseDown(MOUSE_RIGHT)\n");

            ASSERT_EQ(result, InterpretResult::OK);
            EXPECT_TRUE(AS_BOOL(vm->findGlobal("left")));
            EXPECT_FALSE(AS_BOOL(vm->findGlobal("right")));

            input.registerMouseInput(1, Input::InputState::MOUSERELEASE);
            input.updateInput(1.0);

            result = vm->interpretFromText(
                "import \"input\"\n"
                "var after = isMouseDown(MOUSE_LEFT)\n");

            ASSERT_EQ(result, InterpretResult::OK);
            EXPECT_FALSE(AS_BOOL(vm->findGlobal("after")));
        }
    
        TEST(program_api_test, proxy_colours_read_ints_and_three_values)
        {
            MockLogger logger;

            EntitySystem ecs;
            MasterRenderer renderer;
            ecs.createSystem<PositionComponentSystem>();
            ecs.createSystem<Simple2DObjectSystem>(&renderer);

            auto vm = std::make_unique<VM>();
            ecs.setupVm(*vm);

            auto result = vm->interpretFromText(
                "import \"ecs\"\n"
                "var e = createEntity()\n"
                "e.attachComp(\"Position\", \"x\", 1)\n"
                "e.attachComp(\"Simple2DObject\", \"shape\", \"Square\")\n"
                "var id = e.__entityId\n"
                "var t = getEntity(id)\n"
                "t[\"Simple2DObject\"].colors = [10, 20, 30]\n");

            ASSERT_EQ(result, InterpretResult::OK);

            auto entity = ecs.getEntity(static_cast<_unique_id>(AS_INT(vm->findGlobal("id"))));
            ASSERT_NE(entity, nullptr);

            auto colors = entity->get<Simple2DObject>()->getColors();
            EXPECT_FLOAT_EQ(colors.x, 10.0f);
            EXPECT_FLOAT_EQ(colors.y, 20.0f);
            EXPECT_FLOAT_EQ(colors.z, 30.0f);
            EXPECT_FLOAT_EQ(colors.w, 255.0f);

            result = vm->interpretFromText(
                "import \"ecs\"\n"
                "t[\"Simple2DObject\"].colors = {x: 1, y: 2, z: 3, w: 4}\n");

            ASSERT_EQ(result, InterpretResult::OK);

            colors = entity->get<Simple2DObject>()->getColors();
            EXPECT_FLOAT_EQ(colors.x, 1.0f);
            EXPECT_FLOAT_EQ(colors.y, 2.0f);
            EXPECT_FLOAT_EQ(colors.z, 3.0f);
            EXPECT_FLOAT_EQ(colors.w, 4.0f);
        }
    
        TEST(program_api_test, a_missing_font_file_is_an_error)
        {
            MockLogger logger;

            FontFixture fixture;

            auto result = fixture.vm->interpretFromText(
                "import \"ui\"\n"
                "loadFont(\"nope.ttf\", \"x\")\n");

            EXPECT_EQ(result, InterpretResult::RUNTIME_ERROR);
            EXPECT_FALSE(fixture.ttf->hasFont("x"));
        }

        TEST(program_api_test, a_font_loads_before_the_program_runs)
        {
            MockLogger logger;

            FontFixture fixture;

            auto result = fixture.vm->interpretFromText(
                "import \"ui\"\n"
                "loadFont(\"fonts/Inter-Regular.ttf\", \"inter\", 16)\n");

            ASSERT_EQ(result, InterpretResult::OK);
            EXPECT_TRUE(fixture.ttf->hasFont("inter"));
        }

        TEST(program_api_test, a_font_from_a_hook_is_refused)
        {
            MockLogger logger;

            FontFixture fixture;

            auto main = writeProgram("font_from_hook",
                "import \"ecs\"\n"
                "import \"ui\"\n"
                "createSystem(\"Fonts\").onDelta(fun() { loadFont(\"" + fs::absolute("fonts/Inter-Regular.ttf").string() + "\", \"x\") }).build()\n");

            ASSERT_EQ(fixture.vm->interpretFromFile(main), InterpretResult::OK);

            fixture.ecs.sendEvent(TickEvent{16.0f});
            fixture.ecs.executeOnce();

            EXPECT_FALSE(fixture.ttf->hasFont("x"));
        }
    }
}
