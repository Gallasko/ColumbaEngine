#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"

#include <string>

namespace pg
{
    namespace test
    {
        // formatNumber (string), log10 (math), sort (algorithm): what the writing tool's charts need
        class NumberNatives : public ::testing::Test
        {
        protected:
            std::string output;

            InterpretResult run(const std::string& body)
            {
                EntitySystem ecs;
                ecs.setVMOptimizationLevel(VmOptimizationLevel::O3);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);
                VM vm;
                ecs.setupVm(vm);
                const InterpretResult result = vm.interpretFromText("import \"string\"\nimport \"math\"\nimport \"algorithm\"\n" + body);
                output = vm.testOutput;
                return result;
            }
        };

        TEST_F(NumberNatives, FormatNumberTrimsZeros)
        {
            ASSERT_EQ(run("__dprint(formatNumber(2.5, 2))\n__dprint(formatNumber(117.0, 2))\n__dprint(formatNumber(0.333333, 2))\n"
                          "__dprint(formatNumber(1594, 0))\n__dprint(formatNumber(-0.001, 2))\n__dprint(formatNumber(1.04, 1))\n"
                          "__dprint(formatNumber(-12.5, 1))\n"), InterpretResult::OK);
            EXPECT_EQ(output, "2.5\n117\n0.33\n1594\n0\n1\n-12.5\n");
        }

        TEST_F(NumberNatives, Log10)
        {
            ASSERT_EQ(run("__dprint(formatNumber(log10(1000), 3))\n__dprint(formatNumber(log10(0.01), 3))\n"), InterpretResult::OK);
            EXPECT_EQ(output, "3\n-2\n");
        }

        TEST_F(NumberNatives, SortNumbersAndStrings)
        {
            ASSERT_EQ(run("var a = [3, 1.5, 2]\nsort(a)\n__dprint(join(a, \",\"))\nvar b = sort([\"b\", \"a\", \"c\"])\n__dprint(join(b, \",\"))\n"), InterpretResult::OK);
            EXPECT_EQ(output, "1.500000,2,3\na,b,c\n");
        }

        // The lexer read "1.json" in a string as the start of a number and refused it
        TEST_F(NumberNatives, AStringMayStartWithADigitThenAPoint)
        {
            ASSERT_EQ(run("var s = \"1.json\"\n__dprint(s)\n__dprint(\"2.5 ms\")\n"), InterpretResult::OK);
            EXPECT_EQ(output, "1.json\n2.5 ms\n");
        }

        TEST_F(NumberNatives, SortRefusesMixedLists)
        {
            EXPECT_NE(run("sort([1, \"a\"])\n"), InterpretResult::OK);
        }
    }
}
