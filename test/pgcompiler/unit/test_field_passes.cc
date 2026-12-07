#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "Compiler/ast/pass/field_hoisting.h"
#include "Compiler/ast/pass/field_reuse.h"
#include "Compiler/ast/pass/length_hoisting.h"
#include "Compiler/ast/pass/list_methods.h"
#include "Compiler/ast/pass/loop_invariant_hoisting.h"
#include "Compiler/ast/pass/program_consts.h"
#include "Compiler/ast/pass/row_hoisting.h"

#include "ECS/entitysystem.h"

#include "Interpreter/lexer.h"
#include "Interpreter/parser.h"

#include "logger.h"

#include <mutex>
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

            // What the field passes did to the source, run after the passes before them in their own order, on a
            // parse (no VM: no module is read, nothing is inlined). `analysis`: as at O3, with the marks of the
            // whole-program analysis; else as at O2, without
            struct FieldCounts
            {
                long hoisted = 0;
                long reused = 0;
                long dropped = 0;
            };

            FieldCounts fieldPasses(const std::string& source, bool analysis = true)
            {
                Lexer lexer;
                lexer.readFromText(source);

                Parser parser(lexer.getTokens());
                auto statements = parser.parse();

                EXPECT_FALSE(parser.hasError()) << "test source failed to parse";

                ListMethodsPass methods;
                methods.runPass(nullptr, statements);

                ProgramConstsPass consts(analysis);
                consts.runPass(nullptr, statements);

                LengthHoistingPass lengths;
                lengths.runPass(nullptr, statements);

                LoopInvariantHoistingPass invariants;
                invariants.runPass(nullptr, statements);

                RowHoistingPass rows;
                rows.runPass(nullptr, statements);

                FieldHoistingPass fields;
                fields.runPass(nullptr, statements);

                FieldReusePass reuse;
                reuse.runPass(nullptr, statements);

                return {fields.hoistedReads(), reuse.reusedReads(), fields.droppedDeclarations()};
            }

            // How many field reads FieldHoisting hoists out of the source
            long fieldsHoisted(const std::string& source)
            {
                return fieldPasses(source).hoisted;
            }

            // How many field reads FieldReuse reads once
            long fieldsReused(const std::string& source, bool analysis = true)
            {
                return fieldPasses(source, analysis).reused;
            }

            // A loop over the points of a round, `p2` the point of the turn, and the lines the turn runs after
            std::string readsWith(const std::string& lines, const std::string& top = "", const std::string& made = "make(4)")
            {
                return
                    "class Point\n{\n    init(x, y)\n    {\n        this.x = x\n        this.y = y\n    }\n}\n\n"
                    "fun make(n)\n{\n    var points = []\n    for (var i = 0; i < n; i++)\n        points.push(Point(i, i * 2))\n    return points\n}\n\n"
                    + top +
                    "var res = 0\n"
                    "for (var round : [1, 2])\n{\n    var points = " + made + "\n"
                    "    for (var j = 0; j < len(points); j++)\n    {\n"
                    "        const p2 = points[j]\n"
                    + lines +
                    "    }\n}\n"
                    "__dprint(res)\n";
            }

            // Every message logged while it lives, for an error told over several
            struct AllMessages : public Logger::LogSink
            {
                void processLog(const Logger::Info& log) override
                {
                    std::lock_guard<std::mutex> guard(lock);
                    text += log.message + "\n";
                }

                std::string text;
                std::mutex lock;
            };

            // What the passes of a compile at O3 told (the info log, as the CLI's -i shows it), the script run in
            // the pipeline of an EntitySystem with a VM: its passes, in its order
            std::string toldAtO3(const std::string& source)
            {
                auto sink = Logger::registerSink<AllMessages>();

                {
                    EntitySystem ecs;
                    ecs.setVMOptimizationLevel(VmOptimizationLevel::O3);
                    ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

                    VM vm;
                    ecs.setupVm(vm);

                    EXPECT_EQ(vm.interpretFromText(source), InterpretResult::OK);
                }

                const std::string text = std::static_pointer_cast<AllMessages>(sink)->text;
                Logger::removeSink(sink);

                return text;
            }

            // Where a script that stops stops, at O0 and at O3: the line its error names
            void expectSameStop(const std::string& source)
            {
                const std::string script = "import \"algorithm\"\nimport \"string\"\n" + source;
                std::string lines[2];
                const VmOptimizationLevel levels[2] = {VmOptimizationLevel::O0, VmOptimizationLevel::O3};

                for (int level = 0; level < 2; ++level)
                {
                    auto sink = Logger::registerSink<AllMessages>();

                    {
                        EntitySystem ecs;
                        ecs.setVMOptimizationLevel(levels[level]);
                        ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

                        VM vm;
                        ecs.setupVm(vm);

                        EXPECT_EQ(vm.interpretFromText(script), InterpretResult::RUNTIME_ERROR) << script;
                    }

                    const std::string text = std::static_pointer_cast<AllMessages>(sink)->text;
                    Logger::removeSink(sink);

                    const size_t at = text.find("[line ");
                    lines[level] = at == std::string::npos ? "" : text.substr(at, text.find(']', at) - at + 1);
                }

                EXPECT_FALSE(lines[0].empty()) << script;
                EXPECT_EQ(lines[0], lines[1]) << script;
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

        TEST(FieldHoisting, HoistsTheWorkedExampleInTheVmPipeline)
        {
            // Not only on a parse: the passes before them run with a VM (modules read, functions inlined)
            const std::string text = toldAtO3("import \"algorithm\"\n" + kPairs);

            EXPECT_NE(text.find("Hoisted 2 field reads\n"), std::string::npos) << text;
            EXPECT_NE(text.find("Dropped 1 declarations no longer read\n"), std::string::npos) << text;
            EXPECT_NE(text.find("Reused 1 field reads\n"), std::string::npos) << text;
        }

        TEST(FieldHoisting, DropsADeclarationNoReadIsLeftOf)
        {
            // p1's reads went before the j loop: `const p1 = @row0` would read a local for nothing
            EXPECT_EQ(fieldPasses(kPairs).dropped, 1);

            // Read after it still: it stays
            const std::string read = pairsWith("", "            var q = p1\n            res += q.x\n");
            const FieldCounts counts = fieldPasses(read);

            EXPECT_EQ(counts.hoisted, 2);
            EXPECT_EQ(counts.dropped, 0);
            expectSameEnd(read);

            // Assigned after it: it stays
            const std::string assigned = pairsWith("", "            res += p1.x\n            p1 = p2\n");
            EXPECT_EQ(fieldPasses(assigned).dropped, 0);
            expectSameEnd(assigned);
        }

        TEST(FieldHoisting, AStringsCharacterIsNoInstance)
        {
            // points is "a" in the second round: its one character is never read as a Point (the j loop only
            // continues), a read of p1.x before it would stop the script
            const std::string pick = "fun pick(r)\n{\n    if (r == 1)\n        return make(4)\n    return \"a\"\n}\n";
            const std::string oneChar = pairsWith("", "", pick, "pick(round)");

            EXPECT_EQ(fieldsHoisted(oneChar), 0);
            expectSameEnd(oneChar);

            // "abcd": the script stops at the first field read of a character, on the same line
            const std::string four = "fun pick(r)\n{\n    if (r == 1)\n        return make(4)\n    return \"abcd\"\n}\n";
            const std::string stops = pairsWith("", "            const a = p2.x\n            const b = p1.x + p1.y\n            res += a + b\n", four, "pick(round)");

            EXPECT_EQ(fieldsHoisted(stops), 0);
            expectSameStop(stops);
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

        TEST(FieldReuse, ReadsTheWorkedExampleOnce)
        {
            // p2.x, read twice by the last line; p1's fields FieldHoisting took
            EXPECT_EQ(fieldsReused(kPairs), 1);
            expectSameEnd(kPairs);

            // As day 3 reads them: each field first in a line, again in a later one
            const std::string lines = readsWith("        const dx = p2.x - j\n        const dy = p2.y - j\n        res += p2.x - dy + p2.y + dx\n");
            EXPECT_EQ(fieldsReused(lines), 2);
            // Without the marks nothing is proved an instance: a component's proxy could make a new table each read
            EXPECT_EQ(fieldsReused(lines, false), 0);
            expectSameEnd(lines);
        }

        TEST(FieldReuse, ASingleReadStays)
        {
            const std::string source = readsWith("        res += p2.y\n");

            EXPECT_EQ(fieldsReused(source), 0);
            expectSameEnd(source);
        }

        TEST(FieldReuse, AFieldWriteBetweenCloses)
        {
            const std::string source = readsWith("        const a = p2.x\n        p2.x = 5\n        res += a + p2.x\n");

            EXPECT_EQ(fieldsReused(source), 0);
            EXPECT_EQ(fieldsReused(source, false), 0);
            expectSameEnd(source);

            // A write of another field leaves it
            const std::string other = readsWith("        const a = p2.x\n        p2.y = 5\n        res += a + p2.x\n");

            EXPECT_EQ(fieldsReused(other), 1);
            EXPECT_EQ(fieldsReused(other, false), 0);
            expectSameEnd(other);
        }

        TEST(FieldReuse, ACallBetweenClosesAtO2)
        {
            // Without the marks nothing is reused; with them, foo writes no field
            const std::string source = readsWith("        const a = p2.x\n        foo()\n        res += a + p2.x\n", "fun foo() { return 1 }\n");

            EXPECT_EQ(fieldsReused(source, false), 0);
            EXPECT_EQ(fieldsReused(source), 1);
            expectSameEnd(source);

            // A native the analysis marked writing nothing
            const std::string native = readsWith("        const a = p2.x\n        const s = toString(j)\n        res += a + p2.x\n");

            EXPECT_EQ(fieldsReused(native, false), 0);
            EXPECT_EQ(fieldsReused(native), 1);
            expectSameEnd(native);

            // One that writes it
            const std::string writes = readsWith("        const a = p2.x\n        bump(p2)\n        res += a + p2.x\n", "fun bump(p) { p.x = 1 }\n");

            EXPECT_EQ(fieldsReused(writes), 0);
            expectSameEnd(writes);
        }

        TEST(FieldReuse, AReadAfterACallStays)
        {
            // foo runs before the first read: the read cannot go before the line
            const std::string source = readsWith("        const a = foo() + p2.x\n        res += a + p2.x\n", "fun foo() { return 1 }\n");

            EXPECT_EQ(fieldsReused(source), 0);
            expectSameEnd(source);
        }

        TEST(FieldReuse, AFirstReadUnderABranchOpensNothing)
        {
            // The right side of `and` may not run
            const std::string source = readsWith("        if (j > 1 and p2.x > 2)\n            res += p2.x\n");

            EXPECT_EQ(fieldsReused(source), 0);
            expectSameEnd(source);

            // A second read under a branch: the first ran before it
            const std::string second = readsWith("        const a = p2.x\n        if (a > 2)\n            res += p2.x\n");

            EXPECT_EQ(fieldsReused(second), 1);
            EXPECT_EQ(fieldsReused(second, false), 0);
            expectSameEnd(second);
        }

        TEST(FieldReuse, ALocalAssignedBetweenCloses)
        {
            const std::string assigned = readsWith("        var q = p2\n        const a = q.x\n        q = Point(9, 9)\n        res += a + q.x\n");

            EXPECT_EQ(fieldsReused(assigned), 0);
            expectSameEnd(assigned);

            // A closure that assigns it, called between
            const std::string closure = readsWith("        var q = p2\n        var swap = fun() { q = points[0] }\n        const a = q.x\n        swap()\n        res += a + q.x\n");

            EXPECT_EQ(fieldsReused(closure), 0);
            expectSameEnd(closure);
        }

        TEST(FieldReuse, AWriteIntoAnObjectNotKnownCloses)
        {
            // c may be a component's proxy: its setter may send an event whose listeners write p's field
            const std::string source = "class Point\n{\n    init(x, y)\n    {\n        this.x = x\n        this.y = y\n    }\n}\n\n"
                                       "fun run(c)\n{\n    var p = Point(1, 2)\n    const a = p.x\n    c.y = 5\n    return a + p.x\n}\n"
                                       "__dprint(run(Point(0, 0)))\n";

            EXPECT_EQ(fieldsReused(source), 0);
            expectSameEnd(source);
        }

        TEST(FieldReuse, AGlobalStays)
        {
            // A function could give it another value at any time
            const std::string source = readsWith("        res += g.x * g.x\n", "var g = Point(3, 4)\n");

            EXPECT_EQ(fieldsReused(source), 0);
            expectSameEnd(source);
        }

        TEST(FieldReuse, NothingWithAMetamethod)
        {
            const std::string source = readsWith("        res += p2.x * p2.x\n", "class M\n{\n    __get(k) { return 1 }\n}\n");

            EXPECT_EQ(fieldsReused(source), 0);
            expectSameEnd(source);
        }

        TEST(FieldReuse, NoneStopsAtTheSamePlace)
        {
            // The third point is none: its first read stops the script, where it stood (line 33, with the imports)
            const std::string source = readsWith("        const a = p2.x - j\n        res += a + p2.x\n", "fun withNone(n)\n{\n    var points = make(n)\n    points.push(none)\n    return points\n}\n", "withNone(2)");

            // A point that may be none is not surely an instance: nothing is reused, and the script stops the same
            EXPECT_EQ(fieldsReused(source, false), 0);
            EXPECT_EQ(fieldsReused(source), 0);

            const VmOptimizationLevel levels[3] = {VmOptimizationLevel::O0, VmOptimizationLevel::O2, VmOptimizationLevel::O3};

            for (const auto level : levels)
            {
                auto sink = Logger::registerSink<AllMessages>();

                {
                    EntitySystem ecs;
                    ecs.setVMOptimizationLevel(level);
                    ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

                    VM vm;
                    ecs.setupVm(vm);

                    EXPECT_EQ(vm.interpretFromText("import \"algorithm\"\nimport \"string\"\n" + source), InterpretResult::RUNTIME_ERROR);
                }

                const std::string text = std::static_pointer_cast<AllMessages>(sink)->text;
                Logger::removeSink(sink);

                EXPECT_NE(text.find("Only instances have properties.\n[line 33] in <script"), std::string::npos) << text;
            }
        }

        TEST(FieldReuse, AnObjectNotProvedAnInstanceStays)
        {
            const std::string point = "class Point\n{\n    init(x, y)\n    {\n        this.x = x\n        this.y = y\n    }\n}\n\n";
            const std::string twice = "fun twice(p)\n{\n    const a = p.x\n    return a + p.x\n}\n";

            // A local given a Point is one
            const std::string made = point + "fun run()\n{\n    var p = Point(1, 2)\n    const a = p.x\n    return a + p.x\n}\n__dprint(run())\n";
            EXPECT_EQ(fieldsReused(made), 1);
            expectSameEnd(made);

            // A parameter is never proved one: the host, say, could give a component's proxy
            const std::string called = point + twice + "__dprint(twice(Point(1, 2)))\n";
            EXPECT_EQ(fieldsReused(called), 0);
            expectSameEnd(called);

            // Called through a table's field: what p is, the analysis does not know (a proxy could be given)
            const std::string unknown = point + twice + "var fs = {f: twice}\n__dprint(fs.f(Point(1, 2)))\n";
            EXPECT_EQ(fieldsReused(unknown), 0);
            expectSameEnd(unknown);
        }

        TEST(FieldReuse, OnlyANameThatCannotFailGoesBeforeTheFirstRead)
        {
            const std::string point = "class Point\n{\n    init(x, y)\n    {\n        this.x = x\n        this.y = y\n    }\n}\n\n";

            // A global read in a function may not be defined yet
            const std::string global = point + "var total = 0\nfun g()\n{\n    var p = Point(1, 2)\n    total += p.x\n    return total + p.x\n}\n__dprint(g())\n";
            EXPECT_EQ(fieldsReused(global), 0);
            expectSameEnd(global);

            // A local cannot fail
            const std::string local = point + "fun g()\n{\n    var p = Point(1, 2)\n    var total = 0\n    total += p.x\n    return total + p.x\n}\n__dprint(g())\n";
            EXPECT_EQ(fieldsReused(local), 1);
            expectSameEnd(local);

            // Nor a global the top level defined before
            const std::string defined = readsWith("        res += p2.x\n        res += p2.x\n");
            EXPECT_EQ(fieldsReused(defined), 1);
            expectSameEnd(defined);

            // Never defined: the name stops the script first, at every level
            const std::string nope = "fun f(p)\n{\n    nope += p.x\n    return nope + p.x\n}\nf(none)\n";
            EXPECT_EQ(fieldsReused(nope), 0);

            for (const auto level : {VmOptimizationLevel::O0, VmOptimizationLevel::O2, VmOptimizationLevel::O3})
            {
                auto sink = Logger::registerSink<AllMessages>();

                {
                    EntitySystem ecs;
                    ecs.setVMOptimizationLevel(level);
                    ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

                    VM vm;
                    ecs.setupVm(vm);

                    EXPECT_EQ(vm.interpretFromText(nope), InterpretResult::RUNTIME_ERROR);
                }

                const std::string text = std::static_pointer_cast<AllMessages>(sink)->text;
                Logger::removeSink(sink);

                EXPECT_NE(text.find("Undefined global variable 'nope'."), std::string::npos) << text;
                EXPECT_EQ(text.find("Only instances have properties."), std::string::npos) << text;
            }
        }
    }
}
