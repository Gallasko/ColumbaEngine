#include "stdafx.h"

#include <memory>
#include <queue>
#include <string>
#include <vector>

#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "Interpreter/lexer.h"
#include "Interpreter/statement.h"

#include "mocklogger.h"

namespace pg
{
    namespace test
    {
        namespace
        {
            // The function of the closure held in a global
            ObjFunction* functionOf(VM& vm, const std::string& global)
            {
                auto value = vm.findGlobal(global);

                if (not IS_CLOSURE(value))
                    return nullptr;

                return vm.asClosure(value)->function;
            }

            std::queue<Token> tokensOf(const std::string& source)
            {
                Lexer lexer;
                lexer.readFromText(source);

                return lexer.getTokens();
            }
        }

        TEST(function_source_test, an_anonymous_function_knows_its_fun_token)
        {
            MockLogger logger;

            EntitySystem ecs;
            auto vm = std::make_unique<VM>();
            ecs.setupVm(*vm);

            ASSERT_EQ(vm->interpretFromText("var f = 0\nf = fun() {\n    return 1\n}\n"), InterpretResult::OK);

            auto function = functionOf(*vm, "f");
            ASSERT_NE(function, nullptr);

            EXPECT_EQ(function->sourceLine, 2);
            EXPECT_EQ(function->sourceColumn, 5);
        }

        TEST(function_source_test, a_declared_function_knows_its_name_token)
        {
            MockLogger logger;

            EntitySystem ecs;
            auto vm = std::make_unique<VM>();
            ecs.setupVm(*vm);

            ASSERT_EQ(vm->interpretFromText("fun move() {\n}\nvar g = move\n"), InterpretResult::OK);

            auto function = functionOf(*vm, "g");
            ASSERT_NE(function, nullptr);

            EXPECT_EQ(function->sourceLine, 1);
            EXPECT_EQ(function->sourceColumn, 5);
        }

        TEST(function_source_test, the_transform_sees_and_changes_the_program)
        {
            MockLogger logger;

            EntitySystem ecs;
            auto vm = std::make_unique<VM>();
            ecs.setupVm(*vm);

            // Keep only the last top-level statement
            vm->astTransform = [](std::queue<StatementPtr>& statements, std::string&) {
                while (statements.size() > 1)
                    statements.pop();

                return true;
            };

            ASSERT_EQ(vm->interpretFromText("var a = 1\nvar b = 2\n"), InterpretResult::OK);

            EXPECT_TRUE(IS_UNDEFINED(vm->findGlobal("a")));
            ASSERT_TRUE(IS_INT(vm->findGlobal("b")));
            EXPECT_EQ(AS_INT(vm->findGlobal("b")), 2);
        }

        TEST(function_source_test, bytecode_in_memory_runs)
        {
            MockLogger logger;

            EntitySystem ecs;
            auto compiler = std::make_unique<VM>();
            ecs.setupVm(*compiler);

            std::vector<char> bytes;
            ASSERT_TRUE(compiler->compileToBytecode(tokensOf("var c = 40 + 2\n"), bytes));
            EXPECT_FALSE(bytes.empty());

            auto runner = std::make_unique<VM>();
            ecs.setupVm(*runner);

            auto function = runner->prepareCachedFunction(bytes, "mem");
            ASSERT_NE(function, nullptr);
            ASSERT_EQ(runner->runPreparedFunction(function, 0, "mem"), InterpretResult::OK);

            ASSERT_TRUE(IS_INT(runner->findGlobal("c")));
            EXPECT_EQ(AS_INT(runner->findGlobal("c")), 42);
        }
    }
}
