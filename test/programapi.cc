#include "stdafx.h"

#include <filesystem>
#include <fstream>
#include <chrono>
#include <memory>
#include <thread>

#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "Renderer/renderer.h"
#include "2D/position.h"
#include "2D/simple2dobject.h"
#include "Helpers/inputmodule_vm.h"
#include "Input/input.h"
#include "Systems/coresystems.h"
#include "Systems/windowmodule.h"
#include "Systems/windowrequests.h"
#include "UI/ttftext.h"
#include "UI/prefab.h"
#include "UI/prefabfactory.h"
#include "UI/enginefactories.h"
#include "UI/sizer.h"
#include "2D/texture.h"
#include "Input/inputcomponent.h"
#include <SDL_mouse.h>
#include "ECS/system.h"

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

        namespace
        {
            // Keeps every log message, to read what a script was told
            struct KeepSink : public Logger::LogSink
            {
                static std::vector<std::string>& messages()
                {
                    static std::vector<std::string> m;
                    return m;
                }

                virtual void processLog(const Logger::Info& log) override
                {
                    messages().push_back(log.message);
                }
            };

            // An ECS with what a widget tree needs: layout, prefabs, the engine factories, the render
            // systems of its pieces, a text system with a font and the mouse click system on an Input
            struct TreeFixture
            {
                EntitySystem ecs;
                MasterRenderer renderer;
                Input input;
                std::unique_ptr<VM> vm = std::make_unique<VM>();

                TreeFixture()
                {
                    auto saveFile = fs::temp_directory_path() / (std::string("pg_programapi_") + ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".sz");
                    fs::remove(saveFile);
                    ecs.getComponentRegistry()->setSystemSaveFile(saveFile.string());

                    ecs.createSystem<PositionComponentSystem>();
                    ecs.createSystem<LayoutSystem>();
                    ecs.createSystem<PrefabSystem>();
                    ecs.succeed<PositionComponentSystem, LayoutSystem>();
                    ecs.succeed<PositionComponentSystem, PrefabSystem>();

                    ecs.createSystem<Simple2DObjectSystem>(&renderer);
                    ecs.createSystem<RoundedRect2DObjectSystem>(&renderer);
                    ecs.createSystem<Texture2DComponentSystem>(&renderer);
                    auto ttf = ecs.createSystem<TTFTextSystem>(&renderer);
                    ttf->registerFont("fonts/Inter-Regular.ttf", "default", 16);

                    ecs.createSystem<MouseClickSystem>(&input);

                    registerEnginePrefabFactories(ecs.createSystem<PrefabFactoryRegistry>());

                    ecs.setupVm(*vm);
                }

                void settle() { ecs.executeOnce(); ecs.executeOnce(); ecs.executeOnce(); }

                // A left click at (x, y): press on one pass, release on the next
                void click(float x, float y)
                {
                    input.registerMouseMove(Point2D{x, y}, Point2D{0.0f, 0.0f});
                    input.registerMouseInput(SDL_BUTTON_LEFT, Input::InputState::MOUSEPRESS);
                    settle();

                    input.registerMouseInput(SDL_BUTTON_LEFT, Input::InputState::MOUSERELEASE);
                    settle();
                }

                Entity* entityOf(const std::string& global)
                {
                    return ecs.getEntity(static_cast<_unique_id>(AS_INT(vm->findGlobal(global))));
                }

                StandardSystemImpl* systemOf(const std::string& builderGlobal)
                {
                    auto builder = vm->findGlobal(builderGlobal);

                    if (not IS_INSTANCE(builder))
                        return nullptr;

                    auto impl = vm->asInstance(builder)->getField("__systemImpl");

                    if (not IS_CUSTOM_PTR(impl))
                        return nullptr;

                    return vm->asCustomPtr<StandardSystemImpl>(impl);
                }
            };

            // The tree of the tests: a panel holding a button and a text
            const std::string paletteTree =
                "var root = buildTree({kind: \"Panel\", name: \"palette\", x: 20, y: 30, width: 200, height: 120,\n"
                "    children: [{kind: \"Button\", name: \"save\", text: \"Save\"},\n"
                "               {kind: \"Text\", name: \"title\", text: \"Tiles\", font: \"default\"}]})\n";

            // A script system counting the OnButton events and keeping the last button's name
            const std::string clickCounter =
                "var clicks = createSystem(\"Clicks\")\n"
                "clicks.onInit(fun() { sysData.clicked = \"\"; sysData.count = 0 })\n"
                "clicks.onEvent(\"OnButton\", fun() { sysData.clicked = event.values.name; sysData.count = sysData.count + 1 })\n"
                "clicks.build()\n";

            // The centre of an entity's box
            Point2D centreOf(Entity* entity)
            {
                auto pos = entity->get<PositionComponent>();

                return Point2D{pos->x + pos->width / 2.0f, pos->y + pos->height / 2.0f};
            }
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
                "createSystem(\"Fonts\").onDelta(fun() { loadFont(\"" + fs::absolute("fonts/Inter-Regular.ttf").generic_string() + "\", \"x\") }).build()\n");

            ASSERT_EQ(fixture.vm->interpretFromFile(main), InterpretResult::OK);

            fixture.ecs.sendEvent(TickEvent{16.0f});
            fixture.ecs.executeOnce();

            EXPECT_FALSE(fixture.ttf->hasFont("x"));
        }
    
        TEST(program_api_test, a_tree_from_a_table)
        {
            MockLogger logger;

            TreeFixture fixture;

            auto result = fixture.vm->interpretFromText(
                "import \"ui\"\n" + paletteTree +
                "var title = find(root, \"title\")\n"
                "var text = title[\"TTFText\"].text\n"
                "var save = find(root, \"save\")\n"
                "var hasSave = save != none\n"
                "var nothing = find(root, \"nope\") == none\n");

            ASSERT_EQ(result, InterpretResult::OK);
            EXPECT_EQ(fixture.vm->asString(fixture.vm->findGlobal("text")), "Tiles");
            EXPECT_TRUE(AS_BOOL(fixture.vm->findGlobal("hasSave")));
            EXPECT_TRUE(AS_BOOL(fixture.vm->findGlobal("nothing")));
        }

        TEST(program_api_test, a_button_click_is_an_event)
        {
            MockLogger logger;

            TreeFixture fixture;

            auto main = writeProgram("button_click",
                "import \"ecs\"\n"
                "import \"ui\"\n" + paletteTree + clickCounter +
                "var save = find(root, \"save\")\n"
                "var saveId = save.__entityId\n");

            ASSERT_EQ(fixture.vm->interpretFromFile(main), InterpretResult::OK);

            fixture.settle();

            auto button = fixture.entityOf("saveId");
            ASSERT_NE(button, nullptr);
            ASSERT_TRUE(button->has<Prefab>());

            auto backdrop = button->get<Prefab>()->getEntity("MainEntity");
            ASSERT_NE(backdrop.id, 0u);

            const auto at = centreOf(backdrop.operator->());
            fixture.click(at.x, at.y);

            auto system = fixture.systemOf("clicks");
            ASSERT_NE(system, nullptr);
            EXPECT_EQ(system->getSystemData()["clicked"].get<std::string>(), "save");
        }

        TEST(program_api_test, a_click_on_a_button_s_text_is_the_button_s)
        {
            MockLogger logger;

            TreeFixture fixture;

            auto main = writeProgram("button_text_click",
                "import \"ecs\"\n"
                "import \"ui\"\n" + paletteTree + clickCounter +
                "var save = find(root, \"save\")\n"
                "var saveId = save.__entityId\n");

            ASSERT_EQ(fixture.vm->interpretFromFile(main), InterpretResult::OK);

            fixture.settle();

            auto button = fixture.entityOf("saveId");
            ASSERT_NE(button, nullptr);

            auto label = button->get<Prefab>()->getEntity("label");
            ASSERT_NE(label.id, 0u);
            ASSERT_GT(label->get<PositionComponent>()->width, 0.0f);

            const auto at = centreOf(label.operator->());
            fixture.click(at.x, at.y);

            auto system = fixture.systemOf("clicks");
            ASSERT_NE(system, nullptr);
            EXPECT_EQ(system->getSystemData()["count"].get<int>(), 1);
            EXPECT_EQ(system->getSystemData()["clicked"].get<std::string>(), "save");
        }

        TEST(program_api_test, a_tree_builds_without_errors)
        {
            MockLogger<KeepSink> logger;
            KeepSink::messages().clear();

            TreeFixture fixture;

            auto result = fixture.vm->interpretFromText(
                "import \"ui\"\n"
                "var root = buildTree({kind: \"Panel\", flow: \"vertical\", children: [{kind: \"Text\", text: \"a\", font: \"default\"}, {kind: \"Button\", name: \"b\"}]})\n");

            ASSERT_EQ(result, InterpretResult::OK);

            fixture.settle();

            for (const auto& message : KeepSink::messages())
                EXPECT_EQ(message.find("id 0"), std::string::npos) << message;
        }

        TEST(program_api_test, a_bad_tree_is_an_error_naming_the_node)
        {
            MockLogger<KeepSink> logger;
            KeepSink::messages().clear();

            TreeFixture fixture;
            fixture.settle();

            const size_t before = fixture.ecs.getNbEntities();

            auto result = fixture.vm->interpretFromText(
                "import \"ui\"\n"
                "var root = buildTree({kind: \"Panel\", children: [{kind: \"Panel\"}, {kind: \"Nope\"}, 5]})\n");

            EXPECT_EQ(result, InterpretResult::RUNTIME_ERROR);

            bool named = false;
            for (const auto& message : KeepSink::messages())
                if (message.find("children[2]") != std::string::npos and message.find("children[1]") != std::string::npos)
                    named = true;

            EXPECT_TRUE(named);

            fixture.settle();
            EXPECT_EQ(fixture.ecs.getNbEntities(), before);
        }
    
        TEST(program_api_test, requests_wait_for_the_frame)
        {
            MockLogger logger;

            WindowRequests requests;

            auto vm = std::make_unique<VM>();
            vm->addNativeModule("window", WindowModule{&requests});

            auto result = vm->interpretFromText(
                "import \"window\"\n"
                "setTitle(\"Tiles\")\n"
                "setSize(800, 600)\n"
                "setClearColor(10, 20, 30)\n");

            ASSERT_EQ(result, InterpretResult::OK);

            auto title = requests.takeTitle();
            ASSERT_TRUE(title.has_value());
            EXPECT_EQ(*title, "Tiles");

            auto size = requests.takeSize();
            ASSERT_TRUE(size.has_value());
            EXPECT_EQ(size->first, 800);
            EXPECT_EQ(size->second, 600);

            auto color = requests.clearColor();
            EXPECT_FLOAT_EQ(color[0], 10.0f / 255.0f);
            EXPECT_FLOAT_EQ(color[1], 20.0f / 255.0f);
            EXPECT_FLOAT_EQ(color[2], 30.0f / 255.0f);

            // Taken once: the window applies a request one time
            EXPECT_FALSE(requests.takeTitle().has_value());
            EXPECT_FALSE(requests.takeSize().has_value());
        }

        TEST(program_api_test, size_is_what_the_window_said)
        {
            MockLogger logger;

            WindowRequests requests;
            requests.setCurrentSize(1280, 720);

            auto vm = std::make_unique<VM>();
            vm->addNativeModule("window", WindowModule{&requests});

            auto result = vm->interpretFromText(
                "import \"window\"\n"
                "var s = size()\n"
                "var w = s.width\n"
                "var h = s.height\n");

            ASSERT_EQ(result, InterpretResult::OK);
            EXPECT_EQ(AS_INT(vm->findGlobal("w")), 1280);
            EXPECT_EQ(AS_INT(vm->findGlobal("h")), 720);
        }

        TEST(program_api_test, timings_are_what_the_window_measured)
        {
            MockLogger logger;

            WindowRequests requests;

            FrameTimings measured;
            measured.framesPerSecond = 60.0;
            measured.picturesPerSecond = 45.0;
            measured.passMs = 12.5;
            measured.passMaxMs = 20.0;
            requests.setTimings(measured);

            auto vm = std::make_unique<VM>();
            vm->addNativeModule("window", WindowModule{&requests});

            auto result = vm->interpretFromText(
                "import \"window\"\n"
                "var t = timings()\n"
                "var fps = t.framesPerSecond\n"
                "var pictures = t.picturesPerSecond\n"
                "var pass = t.passMs\n"
                "var longest = t.passMaxMs\n");

            ASSERT_EQ(result, InterpretResult::OK);
            EXPECT_DOUBLE_EQ(AS_DOUBLE(vm->findGlobal("fps")), 60.0);
            EXPECT_DOUBLE_EQ(AS_DOUBLE(vm->findGlobal("pictures")), 45.0);
            EXPECT_DOUBLE_EQ(AS_DOUBLE(vm->findGlobal("pass")), 12.5);
            EXPECT_DOUBLE_EQ(AS_DOUBLE(vm->findGlobal("longest")), 20.0);
        }

        TEST(program_api_test, clock_ms_moves_with_time)
        {
            MockLogger logger;

            WindowRequests requests;

            auto vm = std::make_unique<VM>();
            vm->addNativeModule("window", WindowModule{&requests});

            ASSERT_EQ(vm->interpretFromText("import \"window\"\nvar a = clockMs()\n"), InterpretResult::OK);
            ASSERT_TRUE(IS_DOUBLE(vm->findGlobal("a")));
            const double a = AS_DOUBLE(vm->findGlobal("a"));

            std::this_thread::sleep_for(std::chrono::milliseconds(20));

            ASSERT_EQ(vm->interpretFromText("import \"window\"\nvar b = clockMs()\n"), InterpretResult::OK);
            ASSERT_TRUE(IS_DOUBLE(vm->findGlobal("b")));
            const double b = AS_DOUBLE(vm->findGlobal("b"));

            EXPECT_GE(b - a, 19.0);
            EXPECT_LT(b - a, 5000.0);
        }

        // Two reads around work in one script: the optimizer keeps both, in place
        TEST(program_api_test, clock_ms_reads_around_work_differ)
        {
            MockLogger logger;

            WindowRequests requests;

            auto vm = std::make_unique<VM>();
            vm->addNativeModule("window", WindowModule{&requests});

            auto result = vm->interpretFromText(
                "import \"window\"\n"
                "var sum = 0\n"
                "var a = clockMs()\n"
                "for (var i = 0; i < 3000000; i++) { sum = sum + i }\n"
                "var b = clockMs()\n");

            ASSERT_EQ(result, InterpretResult::OK);
            ASSERT_TRUE(IS_DOUBLE(vm->findGlobal("a")));
            ASSERT_TRUE(IS_DOUBLE(vm->findGlobal("b")));
            EXPECT_GT(AS_DOUBLE(vm->findGlobal("b")) - AS_DOUBLE(vm->findGlobal("a")), 0.0);
            EXPECT_GT(AS_INT(vm->findGlobal("sum")), 0);
        }

        TEST(program_api_test, clock_ms_takes_no_argument)
        {
            MockLogger<KeepSink> logger;
            KeepSink::messages().clear();

            WindowRequests requests;

            auto vm = std::make_unique<VM>();
            vm->addNativeModule("window", WindowModule{&requests});

            EXPECT_EQ(vm->interpretFromText("import \"window\"\nvar a = clockMs(1)\n"), InterpretResult::RUNTIME_ERROR);

            bool named = false;
            for (const auto& message : KeepSink::messages())
                if (message.find("clockMs expects no argument") != std::string::npos)
                    named = true;

            EXPECT_TRUE(named);
        }

        TEST(program_api_test, a_font_from_an_event_handler_loads)
        {
            MockLogger logger;

            FontFixture fixture;

            // Event handlers run alone (no other system runs then): a font may load there
            auto main = writeProgram("font_from_event",
                "import \"ecs\"\n"
                "import \"ui\"\n"
                "createSystem(\"Fonts\").onEvent(\"Load\", fun() { loadFont(\"" + fs::absolute("fonts/Inter-Regular.ttf").generic_string() + "\", \"ev\") }).build()\n");

            ASSERT_EQ(fixture.vm->interpretFromFile(main), InterpretResult::OK);

            fixture.ecs.sendEvent(StandardEvent("Load"));
            fixture.ecs.executeOnce();

            EXPECT_TRUE(fixture.ttf->hasFont("ev"));
        }

        TEST(program_api_test, a_tree_from_a_delta_hook_is_refused)
        {
            MockLogger logger;

            TreeFixture fixture;

            // A delta hook runs alongside other systems: what it builds would only exist from the next pass
            auto main = writeProgram("tree_from_delta",
                "import \"ecs\"\n"
                "import \"ui\"\n"
                "var maker = createSystem(\"Maker\")\n"
                "maker.onInit(fun() { sysData.step = 0 })\n"
                "maker.onDelta(fun() { sysData.step = 1; var root = buildTree({kind: \"Panel\"}); sysData.step = 2 })\n"
                "maker.build()\n");

            ASSERT_EQ(fixture.vm->interpretFromFile(main), InterpretResult::OK);

            fixture.settle();
            const size_t before = fixture.ecs.getNbEntities();

            fixture.ecs.sendEvent(TickEvent{16.0f});
            fixture.settle();

            auto system = fixture.systemOf("maker");
            ASSERT_NE(system, nullptr);
            EXPECT_EQ(system->getSystemData()["step"].get<int>(), 1);
            EXPECT_EQ(fixture.ecs.getNbEntities(), before);
        }

        TEST(program_api_test, a_tree_from_an_event_handler_is_found_at_once)
        {
            MockLogger logger;

            TreeFixture fixture;

            auto main = writeProgram("tree_from_event",
                "import \"ecs\"\n"
                "import \"ui\"\n"
                "var maker = createSystem(\"Maker\")\n"
                "maker.onInit(fun() { sysData.text = \"\" })\n"
                "maker.onEvent(\"Make\", fun() {\n"
                "    var root = buildTree({kind: \"Panel\", children: [{kind: \"Text\", name: \"title\", text: \"Tiles\"}]})\n"
                "    var title = find(root, \"title\")\n"
                "    sysData.text = title[\"TTFText\"].text\n"
                "})\n"
                "maker.build()\n");

            ASSERT_EQ(fixture.vm->interpretFromFile(main), InterpretResult::OK);

            fixture.ecs.sendEvent(StandardEvent("Make"));
            fixture.settle();

            auto system = fixture.systemOf("maker");
            ASSERT_NE(system, nullptr);
            EXPECT_EQ(system->getSystemData()["text"].get<std::string>(), "Tiles");
        }

        TEST(program_api_test, a_text_without_a_font_uses_the_default)
        {
            MockLogger logger;

            TreeFixture fixture;

            auto result = fixture.vm->interpretFromText(
                "import \"ui\"\n"
                "var root = buildTree({kind: \"Panel\", children: [{kind: \"Text\", name: \"t\", text: \"Hi\"},\n"
                "                                                  {kind: \"Text\", name: \"own\", text: \"Hi\", font: \"mine\"}]})\n"
                "var t = find(root, \"t\")\n"
                "var font = t[\"TTFText\"].fontPath\n"
                "var own = find(root, \"own\")\n"
                "var ownFont = own[\"TTFText\"].fontPath\n");

            ASSERT_EQ(result, InterpretResult::OK);
            EXPECT_EQ(fixture.vm->asString(fixture.vm->findGlobal("font")), "default");
            EXPECT_EQ(fixture.vm->asString(fixture.vm->findGlobal("ownFont")), "mine");
        }
    }
}
