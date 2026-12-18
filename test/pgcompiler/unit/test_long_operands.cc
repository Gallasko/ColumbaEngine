#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"

#include "../../mocklogger.h"

#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>

// A chunk holds more than 256 constants, names and literal entries: past 255 the compiler writes the
// long form of an opcode (a 3-byte operand), and the decoder makes it the same instruction as the short one

namespace pg
{
    namespace test
    {
        namespace
        {
            // Every error logged while it is registered, in order
            std::string loggedErrors;

            struct ErrorCollector : public Logger::LogSink
            {
                virtual void processLog(const Logger::Info& info) override
                {
                    if (info.level == Logger::InfoLevel::error)
                        loggedErrors += info.message + "\n";
                }
            };

            // `pattern` once per i in [from, to], with every '#' replaced by i
            std::string numbered(const std::string& pattern, int from, int to)
            {
                std::string out;

                for (int i = from; i <= to; ++i)
                {
                    for (char c : pattern)
                    {
                        if (c == '#')
                            out += std::to_string(i);
                        else
                            out += c;
                    }
                }

                return out;
            }

            const char* frontEndName(ScriptFrontEnd frontEnd)
            {
                return frontEnd == ScriptFrontEnd::Ast ? "ast" : "pratt";
            }

            const char* levelName(VmOptimizationLevel level)
            {
                return level == VmOptimizationLevel::O0 ? "O0" : "O3";
            }

            // What the script printed through __dprint at one level and front-end
            std::string runAt(const std::string& source, ScriptFrontEnd frontEnd, VmOptimizationLevel level, InterpretResult& result)
            {
                MockLogger<ErrorCollector> logger;
                loggedErrors.clear();

                EntitySystem ecs;
                ecs.setVMOptimizationLevel(level);
                ecs.setVMFrontEnd(frontEnd);

                VM vm;
                ecs.setupVm(vm);

                result = vm.interpretFromText(source);

                return vm.testOutput;
            }

            // OK and `expected` printed, at O0 and O3, through each front-end given
            void expectPrints(const std::string& source, const std::string& expected,
                              std::initializer_list<ScriptFrontEnd> frontEnds = {ScriptFrontEnd::Ast, ScriptFrontEnd::Pratt})
            {
                for (auto frontEnd : frontEnds)
                {
                    for (auto level : {VmOptimizationLevel::O0, VmOptimizationLevel::O3})
                    {
                        InterpretResult result = InterpretResult::RUNTIME_ERROR;

                        const std::string output = runAt(source, frontEnd, level, result);

                        EXPECT_EQ(result, InterpretResult::OK) << frontEndName(frontEnd) << " " << levelName(level) << "\n" << loggedErrors;
                        EXPECT_EQ(output, expected) << frontEndName(frontEnd) << " " << levelName(level);
                    }
                }
            }

            // COMPILE_ERROR with `message` logged, at O0 and O3, through each front-end given
            void expectCompileError(const std::string& source, const std::string& message,
                                    std::initializer_list<ScriptFrontEnd> frontEnds = {ScriptFrontEnd::Ast, ScriptFrontEnd::Pratt})
            {
                for (auto frontEnd : frontEnds)
                {
                    for (auto level : {VmOptimizationLevel::O0, VmOptimizationLevel::O3})
                    {
                        InterpretResult result = InterpretResult::OK;

                        runAt(source, frontEnd, level, result);

                        EXPECT_EQ(result, InterpretResult::COMPILE_ERROR) << frontEndName(frontEnd) << " " << levelName(level);
                        EXPECT_NE(loggedErrors.find(message), std::string::npos) << frontEndName(frontEnd) << " " << levelName(level) << "\n" << loggedErrors;
                    }
                }
            }

            // The disassembly of every function, as the disassembler prints it
            std::string bytecodeOf(const std::string& source)
            {
                MockLogger<TerminalSink> logger;

                VM vm;
                vm.printFinalBytecode = true;

                testing::internal::CaptureStdout();
                vm.interpretFromText(source);

                return testing::internal::GetCapturedStdout();
            }

            // The script of the plan's worked example: `vars` string globals (two constants each), then a
            // function and a class with two methods
            std::string classExample(int vars)
            {
                return numbered("var s# = \"text#\"\n", 1, vars) +
                       "fun late() { return 7 }\n"
                       "class Box {\n"
                       "  init() { this.n = 1 }\n"
                       "  get() { return this.n }\n"
                       "}\n"
                       "__dprint(late() + Box().get())\n";
            }

            // A fresh folder of the system's temporary directory
            std::filesystem::path freshFolder(const std::string& name)
            {
                const auto dir = std::filesystem::temp_directory_path() / name;

                std::filesystem::remove_all(dir);
                std::filesystem::create_directories(dir);

                return dir;
            }

            void writeText(const std::filesystem::path& path, const std::string& text)
            {
                std::ofstream out(path);
                out << text;
            }
        }

        TEST(LongOperands, FunctionsPastTheConstantLimit)
        {
            expectPrints(numbered("fun f#() { return # }\n", 1, 300) + "__dprint(f1() + f300())\n", "301\n");
        }

        TEST(LongOperands, ClassAndMethodsPastTheConstantLimit)
        {
            const std::string source = classExample(126);

            expectPrints(source, "8\n");

            const std::string bytecode = bytecodeOf(source);

            EXPECT_NE(bytecode.find("OP_Long_Closure"), std::string::npos) << bytecode;
            EXPECT_NE(bytecode.find("OP_Long_Method"), std::string::npos) << bytecode;
        }

        TEST(LongOperands, ClosureWithUpvaluesPastTheLimit)
        {
            expectPrints("fun outer() {\n"
                         "  var a = 5\n"
                         "  var t = {}\n" +
                         numbered("  t.k = \"t#\"\n", 1, 260) +
                         "  fun inner() { return a + 1 }\n"
                         "  return inner\n"
                         "}\n"
                         "__dprint(outer()())\n",
                         "6\n");
        }

        TEST(LongOperands, ShortFormsUnchanged)
        {
            const std::string bytecode = bytecodeOf(classExample(120));

            EXPECT_NE(bytecode.find("OP_Method"), std::string::npos) << bytecode;
            EXPECT_EQ(bytecode.find("OP_Long_"), std::string::npos) << bytecode;
        }

        TEST(LongOperands, PgcRoundTrip)
        {
            const auto dir = freshFolder("pg_long_operands_pgc");
            const std::string pgc = (dir / "example.pgc").string();

            {
                MockLogger<ErrorCollector> logger;
                loggedErrors.clear();

                VM compiler;
                ASSERT_EQ(compiler.interpretFromText(classExample(126), true, pgc), InterpretResult::OK) << loggedErrors;
            }

            ASSERT_TRUE(std::filesystem::exists(pgc));

            VM vm;
            EXPECT_EQ(vm.interpretFromBytecodeFile(pgc), InterpretResult::OK);
            EXPECT_EQ(vm.testOutput, "8\n");
        }

        TEST(LongOperands, FieldNamesPastTheLimit)
        {
            expectPrints("fun g() {\n"
                         "  var t = {}\n" +
                         numbered("  t.k# = #\n", 1, 300) +
                         "  return t.k1 + t.k300\n"
                         "}\n"
                         "__dprint(g())\n",
                         "301\n");
        }

        TEST(LongOperands, LongInvokeKeepsItsArguments)
        {
            expectPrints("class Calc {\n" +
                         numbered("  m#() { return # }\n", 1, 260) +
                         "  add(a, b) { return a + b }\n"
                         "}\n"
                         "fun g() {\n"
                         "  var t = {}\n" +
                         numbered("  t.f# = #\n", 1, 260) +
                         "  var c = Calc()\n"
                         "  return c.add(2, 3) + c.m260()\n"
                         "}\n"
                         "__dprint(g())\n",
                         "265\n");
        }

        TEST(LongOperands, LongPropertyInsideALoop)
        {
            expectPrints("fun g() {\n"
                         "  var t = {}\n" +
                         numbered("  t.k# = #\n", 1, 260) +
                         "  var s = 0\n"
                         "  var i = 0\n"
                         "  while (i < 10) {\n"
                         "    s = s + t.k260\n"
                         "    i = i + 1\n"
                         "  }\n"
                         "  return s\n"
                         "}\n"
                         "__dprint(g())\n",
                         "2600\n");
        }

        TEST(LongOperands, TypedConversionPastTheNameLimit)
        {
            // What a float of 3 prints, from a script under the limit
            InterpretResult result = InterpretResult::RUNTIME_ERROR;
            const std::string three = runAt("var x: float = 3\n__dprint(x)\n", ScriptFrontEnd::Ast, VmOptimizationLevel::O0, result);
            ASSERT_EQ(result, InterpretResult::OK);

            const std::string source = "fun g() {\n"
                                       "  var t = {}\n" +
                                       numbered("  t.k# = #\n", 1, 300) +
                                       "  var x: float = 3\n"
                                       "  __dprint(x)\n"
                                       "}\n"
                                       "g()\n";

            expectPrints(source, three, {ScriptFrontEnd::Ast});

            const std::string bytecode = bytecodeOf(source);
            EXPECT_NE(bytecode.find("OP_Long_Convert"), std::string::npos) << bytecode;
        }

        TEST(LongOperands, DistinctCheckPastTheNameLimit)
        {
            const std::string source = "fun h(a: [int], ys) {\n"
                                       "  var t = {}\n" +
                                       numbered("  t.k# = #\n", 1, 300) +
                                       "  var b: [float] = ys\n"
                                       "  return 1\n"
                                       "}\n"
                                       "var v = [1]\n"
                                       "__dprint(h(v, v))\n";

            for (auto level : {VmOptimizationLevel::O0, VmOptimizationLevel::O3})
            {
                InterpretResult result = InterpretResult::OK;
                runAt(source, ScriptFrontEnd::Ast, level, result);

                EXPECT_EQ(result, InterpretResult::RUNTIME_ERROR) << levelName(level) << "\n" << loggedErrors;
                EXPECT_NE(loggedErrors.find("the same list is 'a: [int]' and 'b: [float]'"), std::string::npos) << levelName(level) << "\n" << loggedErrors;
            }
        }

        TEST(LongOperands, ListLiteralPastTheLimit)
        {
            // len comes from the algorithm module, which the Pratt front-end only knows through the import
            expectPrints("import \"algorithm\"\n"
                         "var v = [" + numbered("#, ", 1, 300) + "301]\n"
                         "__dprint(len(v))\n"
                         "__dprint(v[0] + v[299])\n",
                         "301\n301\n");
        }

        TEST(LongOperands, TableLiteralPastTheLimit)
        {
            expectPrints("var t = {" + numbered("k#: #, ", 1, 300) + "z: 0}\n"
                         "__dprint(t.k1 + t.k300)\n",
                         "301\n");
        }

        TEST(LongOperands, TableLiteralPastTheLimitTwice)
        {
            // The second build of the literal goes through what the first one learned (its LiteralCache)
            expectPrints("fun make() { return {" + numbered("k#: #, ", 1, 300) + "z: 0} }\n"
                         "var a = make()\n"
                         "var b = make()\n"
                         "__dprint(a.k300 + b.k300)\n",
                         "600\n");
        }

        // More entries than the VM's value stack holds at once (262144 values, two per entry): the literal
        // is built 255 entries at a time
        TEST(LongOperands, ListLiteralLargerThanTheStack)
        {
            expectPrints("import \"algorithm\"\n"
                         "var v = [" + numbered("#, ", 1, 139999) + "140000]\n"
                         "__dprint(len(v))\n"
                         "__dprint(v[0] + v[139999])\n",
                         "140000\n140001\n",
                         {ScriptFrontEnd::Ast});
        }

        TEST(LongOperands, TableLiteralInBatches)
        {
            expectPrints("fun make() { return {" + numbered("k#: #, ", 1, 1000) + "z: 0} }\n"
                         "var a = make()\n"
                         "var b = make()\n"
                         "__dprint(a.k1 + a.k255 + a.k256 + a.k1000 + b.k1000 + b.z)\n",
                         "2512\n");
        }

        // A list whose first 255 entries are already built when an explicit key shows it is a table:
        // the Pratt front-end reads a literal once, front to back
        TEST(LongOperands, PrattKeyAfterTheFirstBatchIsRefused)
        {
            expectCompileError("var v = [" + numbered("#, ", 1, 300) + "k: 1]\n",
                               "the keys of a literal of more than 255 entries must start before its 256th entry",
                               {ScriptFrontEnd::Pratt});
        }

        // A frame's slots start after the callee, so a function has 256 slots for its parameters and locals
        TEST(LongOperands, TwoHundredFiftySixLocalsFit)
        {
            expectPrints("fun h() {\n" +
                         numbered("  var l# = #\n", 1, 256) +
                         "  return l1 + l256\n"
                         "}\n"
                         "__dprint(h())\n",
                         "257\n");
        }

        TEST(LongOperands, TheTwoHundredFiftySeventhLocalIsRefused)
        {
            expectCompileError("fun h() {\n" +
                               numbered("  var l# = #\n", 1, 257) +
                               "  return l1 + l257\n"
                               "}\n"
                               "__dprint(h())\n",
                               "Too many local variables in function.");
        }

        TEST(LongOperands, ParametersCountAsLocals)
        {
            expectCompileError("fun h(p) {\n" +
                               numbered("  var l# = #\n", 1, 256) +
                               "  return p + l256\n"
                               "}\n"
                               "__dprint(h(1))\n",
                               "Too many local variables in function.");
        }

        // A method's slot 0 holds `this`
        TEST(LongOperands, ThisCountsAsALocal)
        {
            expectCompileError("class C {\n"
                               "  m() {\n" +
                               numbered("    var l# = #\n", 1, 256) +
                               "    return l256\n"
                               "  }\n"
                               "}\n"
                               "__dprint(C().m())\n",
                               "Too many local variables in function.");
        }

        // The error belongs to the module's compile: a module that failed is not kept by the module cache
        // for the next VM of the process
        TEST(LongOperands, TooManyLocalsInAnImportedModuleFailsEveryTime)
        {
            const auto dir = freshFolder("pg_long_operands_module_locals");

            writeText(dir / "mod.pg", "fun h() {\n" + numbered("  var l# = #\n", 1, 257) + "  return l257\n}\n");
            writeText(dir / "main.pg", "import \"mod\"\n__dprint(h())\n");

            for (int run = 0; run < 2; ++run)
            {
                MockLogger<ErrorCollector> logger;
                loggedErrors.clear();

                VM vm;

                EXPECT_NE(vm.interpretFromFile((dir / "main.pg").string()), InterpretResult::OK) << "run " << run;
                EXPECT_NE(loggedErrors.find("Too many local variables in function."), std::string::npos) << "run " << run << "\n" << loggedErrors;
                EXPECT_EQ(vm.testOutput, "") << "run " << run;
            }
        }

        TEST(LongOperands, ImportAfterTheConstantLimit)
        {
            const auto dir = freshFolder("pg_long_operands_import");

            writeText(dir / "mod.pg", "fun modValue() { return 42 }\n");
            writeText(dir / "main.pg", numbered("var s# = \"t#\"\n", 1, 130) + "import \"mod\"\n__dprint(modValue())\n");

            for (auto frontEnd : {ScriptFrontEnd::Ast, ScriptFrontEnd::Pratt})
            {
                MockLogger<ErrorCollector> logger;
                loggedErrors.clear();

                VM vm;
                vm.setFrontEnd(frontEnd);

                EXPECT_EQ(vm.interpretFromFile((dir / "main.pg").string()), InterpretResult::OK) << frontEndName(frontEnd) << "\n" << loggedErrors;
                EXPECT_EQ(vm.testOutput, "42\n") << frontEndName(frontEnd);
            }
        }
    }
}
