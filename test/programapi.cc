#include "stdafx.h"

#include <memory>

#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "Helpers/inputmodule_vm.h"
#include "Input/input.h"

#include "mocklogger.h"

namespace pg
{
    namespace test
    {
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
    }
}
