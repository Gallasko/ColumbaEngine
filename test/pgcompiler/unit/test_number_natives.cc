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

        // sort(list, before): before(a, b) true when a goes first; equal ones keep their order
        TEST_F(NumberNatives, SortByAFunction)
        {
            ASSERT_EQ(run("var a = [3, 1, 4, 1, 5, 9, 2, 6]\nsort(a, fun(x, y) { return x > y })\n__dprint(join(a, \",\"))\n"
                          "var w = [\"ccc\", \"a\", \"bb\", \"d\", \"ee\"]\n"
                          "var b = sort(w, fun(x, y) { return strlen(x) < strlen(y) })\n__dprint(join(b, \",\"))\n"
                          "var pts = [{x: 2}, {x: 1}, {x: 3}]\nsort(pts, fun(p, q) { return p.x < q.x })\n"
                          "__dprint(toString(pts[0].x) + toString(pts[1].x) + toString(pts[2].x))\n"), InterpretResult::OK);
            EXPECT_EQ(output, "9,6,5,4,3,2,1,1\na,d,bb,ee,ccc\n123\n");
        }

        // sort(table[, before]): a new list of the keys, the table not changed; the function may read
        // the locals around it
        TEST_F(NumberNatives, SortATablesKeys)
        {
            ASSERT_EQ(run("fun f() {\n"
                          "    var counts = {}\n    counts[\"b\"] = 5\n    counts[\"a\"] = 2\n    counts[\"c\"] = 1\n"
                          "    var keys = sort(counts, fun(a, b) { return counts[a] > counts[b] })\n"
                          "    __dprint(join(keys, \",\"))\n    __dprint(len(counts))\n"
                          "    __dprint(join(sort(counts), \",\"))\n"
                          "}\nf()\n"
                          "var t = {}\nt[\"z\"] = 1\nt[3] = 1\nt[1] = 1\n"
                          "var k = sort(t)\n__dprint(toString(k[0]) + toString(k[1]) + k[2])\n"), InterpretResult::OK);
            EXPECT_EQ(output, "b,a,c\n3\na,b,c\n13z\n");
        }

        // The function may sort too, and may answer anything without the sort going wrong
        TEST_F(NumberNatives, SortByAFunctionThatSortsOrLies)
        {
            ASSERT_EQ(run("var n = 0\n"
                          "var a = [5, 3, 8, 1, 9, 2, 7]\n"
                          "sort(a, fun(x, y) { n += 1\n var inner = sort([y, x])\n return inner[0] == x and x != y })\n"
                          "__dprint(join(a, \",\"))\n__dprint(n > 0)\n"
                          "var b = [5, 3, 8, 1, 9, 2, 7]\n"
                          "sort(b, fun(x, y) { return true })\n__dprint(len(b))\n"), InterpretResult::OK);
            EXPECT_EQ(output, "1,2,3,5,7,8,9\ntrue\n7\n");
        }

        TEST_F(NumberNatives, SortStopsOnTheFunctionsError)
        {
            EXPECT_NE(run("sort([2, 1], fun(x, y) { return x.nope < y })\n"), InterpretResult::OK);
            EXPECT_NE(run("sort([2, 1], fun(x) { return true })\n"), InterpretResult::OK);
            EXPECT_NE(run("sort([2, 1], 3)\n"), InterpretResult::OK);
            EXPECT_NE(run("var a = [2, 1]\nsort(a, fun(x, y) { push(a, 0)\n return x < y })\n"), InterpretResult::OK);
        }
    }
}
