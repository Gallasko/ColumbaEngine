#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "Compiler/ast/pass/field_hoisting.h"
#include "Compiler/ast/pass/length_hoisting.h"
#include "Compiler/ast/pass/list_methods.h"
#include "Compiler/ast/pass/loop_invariant_hoisting.h"
#include "Compiler/ast/pass/program_consts.h"
#include "Compiler/ast/pass/row_hoisting.h"

#include "ECS/entitysystem.h"

#include "Interpreter/lexer.h"
#include "Interpreter/parser.h"

#include <string>

namespace pg
{
    namespace test
    {
        namespace
        {
            // The worked example of the instance facts plan (as in test_effects.cc), with room for more: a line
            // before the loops (in the round's block), one in the j loop's body, one at the top, and the list made
            std::string pairsWith(const std::string& beforeLoops, const std::string& inBody, const std::string& top = "", const std::string& made = "make(4)")
            {
                return
                    "class Point\n{\n    init(x, y)\n    {\n        this.x = x\n        this.y = y\n    }\n}\n\n"
                    "fun make(n)\n{\n    var points = []\n    for (var i = 0; i < n; i++)\n        points.push(Point(i, i * 2))\n    return points\n}\n\n"
                    "class Other\n{\n    init() { var points = [1] ; sort(points, fun(a, b) { return a < b }) }\n}\n\n"
                    + top +
                    "var res = 0\n"
                    "for (var round : [1, 2])\n{\n    var points = " + made + "\n"
                    + beforeLoops +
                    "    for (var i = 0; i < len(points); i++)\n    {\n"
                    "        for (var j = 0; j < len(points); j++)\n        {\n"
                    "            if (i == j)\n                continue\n"
                    "            const p1 = points[i]\n"
                    "            const p2 = points[j]\n"
                    + inBody +
                    "            res += p2.x - p1.x + p2.x * p1.y\n"
                    "        }\n    }\n}\n"
                    "__dprint(res)\n";
            }

            const std::string kPairs = pairsWith("", "");

            // How many field reads FieldHoisting hoists out of the source, run after the passes before it in
            // their own order, on a parse (no VM: no module is read, nothing is inlined)
            long fieldsHoisted(const std::string& source)
            {
                Lexer lexer;
                lexer.readFromText(source);

                Parser parser(lexer.getTokens());
                auto statements = parser.parse();

                EXPECT_FALSE(parser.hasError()) << "test source failed to parse";

                ListMethodsPass methods;
                methods.runPass(nullptr, statements);

                ProgramConstsPass consts(true);
                consts.runPass(nullptr, statements);

                LengthHoistingPass lengths;
                lengths.runPass(nullptr, statements);

                LoopInvariantHoistingPass invariants;
                invariants.runPass(nullptr, statements);

                RowHoistingPass rows;
                rows.runPass(nullptr, statements);

                FieldHoistingPass fields;
                fields.runPass(nullptr, statements);

                return fields.hoistedReads();
            }

            // How it ends and what it prints, at every level: a script that stops must stop just the same
            void expectSameEnd(const std::string& source)
            {
                const std::string script = "import \"algorithm\"\nimport \"string\"\n" + source;

                InterpretResult results[3];
                std::string outputs[3];
                const VmOptimizationLevel levels[3] = {VmOptimizationLevel::O0, VmOptimizationLevel::O2, VmOptimizationLevel::O3};

                for (int level = 0; level < 3; ++level)
                {
                    EntitySystem ecs;
                    ecs.setVMOptimizationLevel(levels[level]);
                    ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

                    VM vm;
                    ecs.setupVm(vm);

                    results[level] = vm.interpretFromText(script);
                    outputs[level] = vm.testOutput;
                }

                EXPECT_EQ(results[0], results[1]) << script;
                EXPECT_EQ(results[0], results[2]) << script;
                EXPECT_EQ(outputs[0], outputs[1]) << script;
                EXPECT_EQ(outputs[0], outputs[2]) << script;
            }
        }

        TEST(FieldHoisting, HoistsTheWorkedExample)
        {
            // p1.x and p1.y; p2 changes with j
            EXPECT_EQ(fieldsHoisted(kPairs), 2);
            expectSameEnd(kPairs);
        }

        TEST(FieldHoisting, HoistsDespiteSameNamedLocals)
        {
            // Other.init's `var points` is in kPairs already
            const std::string source = pairsWith("", "", "fun other() { var points = 3 }\n");

            EXPECT_EQ(fieldsHoisted(source), 2);
            expectSameEnd(source);
        }

        TEST(FieldHoisting, KeepsAReadAFieldWriteReaches)
        {
            const std::string source = pairsWith("", "            p1.x = 0\n");

            EXPECT_EQ(fieldsHoisted(source), 1);
            expectSameEnd(source);
        }

        TEST(FieldHoisting, AWriteOfAnotherClassDoesNotStopIt)
        {
            const std::string source = pairsWith("    var o = Other()\n", "            o.x = j\n");

            EXPECT_EQ(fieldsHoisted(source), 2);
            expectSameEnd(source);
        }

        TEST(FieldHoisting, KeepsAReadAComputedKeyWrites)
        {
            const std::string before = "    var k = \"x\"\n    var q = {x: 1}\n";

            // A table's fields are not a Point's, and a string key is no entry of the list
            const std::string table = pairsWith(before, "            q[k] = 2\n");
            EXPECT_EQ(fieldsHoisted(table), 2);
            expectSameEnd(table);

            const std::string point = pairsWith(before, "            p1[k] = 2\n");
            EXPECT_EQ(fieldsHoisted(point), 0);
            expectSameEnd(point);
        }

        TEST(FieldHoisting, KeepsAReadACallMayWrite)
        {
            const std::string source = pairsWith("", "            bump(p1)\n", "fun bump(p) { p.x = 1 }\n");

            EXPECT_EQ(fieldsHoisted(source), 1);
            expectSameEnd(source);
        }

        TEST(FieldHoisting, KeepsAReadWhenTheListMayHoldNone)
        {
            const std::string source = pairsWith("    points.push(none)\n", "");
            EXPECT_EQ(fieldsHoisted(source), 0);
            expectSameEnd(source);

            // One entry, none: the loop never reads it, a read before it would stop the script
            const std::string one = pairsWith("    points.push(none)\n", "", "", "make(0)");
            EXPECT_EQ(fieldsHoisted(one), 0);
            expectSameEnd(one);
        }

        TEST(FieldHoisting, KeepsAReadOfALocalAClosureAssigns)
        {
            auto source = [](const std::string& closure) {
                return
                    "class Point\n{\n    init(x, y)\n    {\n        this.x = x\n        this.y = y\n    }\n}\n\n"
                    "var res = 0\n"
                    "for (var round : [1, 2])\n{\n"
                    "    var p0 = Point(1, 2)\n"
                    "    var swap = fun() { " + closure + " }\n"
                    "    for (var j = 0; j < 4; j++)\n    {\n"
                    "        res += p0.x\n"
                    "        swap()\n"
                    "    }\n}\n"
                    "__dprint(res)\n";
            };

            // A closure that only reads it: the local stays what it is
            EXPECT_EQ(fieldsHoisted(source("return p0.y")), 1);
            expectSameEnd(source("return p0.y"));

            EXPECT_EQ(fieldsHoisted(source("p0 = Point(5, 6)")), 0);
            expectSameEnd(source("p0 = Point(5, 6)"));
        }

        TEST(FieldHoisting, KeepsARowTheLoopWrites)
        {
            // Another Point at an entry: p1 is not the same all through the loop
            const std::string written = pairsWith("", "            points[j] = Point(j, j)\n");
            EXPECT_EQ(fieldsHoisted(written), 0);
            expectSameEnd(written);

            const std::string sorted = pairsWith("", "            sort(points, fun(a, b) { return a.x > b.x })\n");
            EXPECT_EQ(fieldsHoisted(sorted), 0);
            expectSameEnd(sorted);
        }

        TEST(FieldHoisting, HoistsAFieldOfALocalTheLoopLeaves)
        {
            const std::string source = pairsWith("    var o = Point(7, 8)\n", "            res += o.y\n");

            EXPECT_EQ(fieldsHoisted(source), 3);
            expectSameEnd(source);
        }

        TEST(FieldHoisting, LeavesAnInlinedCopyAlone)
        {
            // Inlined into the loop, the copy carries no marks: it compiles and runs the same
            const std::string source = pairsWith("", "            res += xOf(p1)\n", "fun xOf(p) { return p.x }\n");

            fieldsHoisted(source);
            expectSameEnd(source);
        }

        TEST(FieldHoisting, NothingWhereCodeNotFollowedRuns)
        {
            // A dprint may run a method the analysis did not follow
            const std::string source = pairsWith("", "            __dprint(j)\n");

            EXPECT_EQ(fieldsHoisted(source), 0);
            expectSameEnd(source);
        }

        TEST(FieldHoisting, NothingWithAMetamethod)
        {
            const std::string source = pairsWith("", "", "class M\n{\n    __get(k) { return 1 }\n}\n");

            EXPECT_EQ(fieldsHoisted(source), 0);
            expectSameEnd(source);
        }
    }
}
