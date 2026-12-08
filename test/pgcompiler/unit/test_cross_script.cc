#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "Compiler/chunk_serializer.h"
#include "ECS/entitysystem.h"

#include "Interpreter/lexer.h"

#include <unistd.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace pg
{
    namespace test
    {
        namespace
        {
            std::atomic<int> counter{0};

            enum class From { Text, File };

            struct Way
            {
                VmOptimizationLevel level;
                ScriptFrontEnd frontEnd;
                From from;
            };

            std::string nameOf(const ::testing::TestParamInfo<Way>& info)
            {
                return std::string(info.param.level == VmOptimizationLevel::O0 ? "O0" : "O3")
                     + (info.param.frontEnd == ScriptFrontEnd::Ast ? "Ast" : "Pratt")
                     + (info.param.from == From::Text ? "Text" : "File");
            }

            // A function stored by a script stays callable from the scripts run after it on the VM
            class CrossScript : public ::testing::TestWithParam<Way>
            {
            protected:
                EntitySystem ecs;
                VM vm;

                void SetUp() override
                {
                    ecs.setVMOptimizationLevel(GetParam().level);
                    ecs.setVMFrontEnd(GetParam().frontEnd);
                    ecs.setupVm(vm);
                }

                // One script run on the VM, read from text or from a file
                InterpretResult run(const std::string& source)
                {
                    if (GetParam().from == From::Text)
                        return vm.interpretFromText(source);

                    namespace fs = std::filesystem;
                    const fs::path path = fs::temp_directory_path() / ("pg_cross_script_" + std::to_string(counter.fetch_add(1)) + ".pg");

                    {
                        std::ofstream out(path.string());
                        out << source;
                    }

                    const InterpretResult result = vm.interpretFromFile(path.string());

                    std::error_code ec;
                    fs::remove(path, ec);

                    return result;
                }

                // What the scripts printed since the last call
                std::string printed()
                {
                    std::string out = vm.testOutput;
                    vm.testOutput.clear();
                    return out;
                }
            };

            // A body of more than a return, so that nothing is inlined
            const std::string addSource = "fun add(a) {\n    var t = a\n    return t + 1\n}\n";

            // Functions that make functions, none of them called by their script: a lambda, a capturing
            // one, one in a lambda in a global, one in a method, a named one, one two levels down
            const std::string makersSource =
                "fun mk1() {\n    return fun(a) {\n        return a + 1\n    }\n}\n"
                "fun mk2() {\n    var c = 3\n    return fun(a) {\n        return a + c\n    }\n}\n"
                "var mk3 = fun() {\n    return fun(a) {\n        return a + 1\n    }\n}\n"
                "class A {\n    m() {\n        return fun(x) {\n            return x * 2\n        }\n    }\n}\nvar a = A()\n"
                "fun outer(x) {\n    fun inner(y) {\n        return y + 7\n    }\n    return inner(x)\n}\n"
                "fun deep() {\n    return fun() {\n        return fun(a) {\n            return a + 2\n        }\n    }\n}\n";

            // A later script's own functions first, where the freed ones would be made again
            const std::string callsOfTheMakers =
                "fun other(q) {\n    __dprint(\"other ran\")\n    return q * 100\n}\n"
                "fun other2(q) {\n    __dprint(\"other2 ran\")\n    return q * 1000\n}\n"
                "var o1 = other\nvar o2 = other2\n"
                "var f1 = mk1()\n__dprint(f1(5))\n"
                "var f2 = mk2()\n__dprint(f2(5))\n"
                "var f3 = mk3()\n__dprint(f3(5))\n"
                "var g = a.m()\n__dprint(g(4))\n"
                "__dprint(outer(1))\n"
                "var d = deep()\nvar dd = d()\n__dprint(dd(1))\n";

            const std::string makersPrinted = "6\n8\n6\n8\n8\n3\n";
        }

        TEST_P(CrossScript, ATopLevelFunctionOfAnEndedScript)
        {
            ASSERT_EQ(run(addSource), InterpretResult::OK);
            ASSERT_EQ(run("__dprint(add(1))\n"), InterpretResult::OK);
            EXPECT_EQ(printed(), "2\n");

            // Called in the script that made it, then again later
            ASSERT_EQ(run("__dprint(add(add(1)))\n"), InterpretResult::OK);
            EXPECT_EQ(printed(), "3\n");
        }

        // The later script's own functions are made where the ended script's were: none of them is
        // called in their place
        TEST_P(CrossScript, TheLaterScriptsOwnFunctionsAreNotCalledInstead)
        {
            ASSERT_EQ(run(addSource), InterpretResult::OK);
            ASSERT_EQ(run("fun t() {\n    var x = 1\n    return x\n}\n"
                          "fun other(q) {\n    __dprint(\"other ran\")\n    return q * 100\n}\n"
                          "var o = other\n"
                          "__dprint(t())\n"
                          "__dprint(add(1))\n"), InterpretResult::OK);
            EXPECT_EQ(printed(), "1\n2\n");

            // A third script, which calls both the first's and the second's
            ASSERT_EQ(run("fun z(a, b, c) {\n    var x = a\n    return x\n}\n__dprint(add(t()))\n__dprint(o(2))\n"), InterpretResult::OK);
            EXPECT_EQ(printed(), "2\nother ran\n200\n");
        }

        TEST_P(CrossScript, ALambdaInAGlobal)
        {
            ASSERT_EQ(run("var g = fun(a) {\n    var t = a\n    return t\n}\n"), InterpretResult::OK);
            ASSERT_EQ(run("fun other(q) {\n    __dprint(\"other ran\")\n    return q * 100\n}\nvar o = other\n__dprint(g(5))\n"), InterpretResult::OK);
            EXPECT_EQ(printed(), "5\n");
        }

        // A closure of its own, counted, not the function's one shared closure
        TEST_P(CrossScript, ACapturingLambdaInAGlobal)
        {
            ASSERT_EQ(run("fun mk() {\n    var c = 3\n    return fun(a) {\n        return a + c\n    }\n}\nvar h = mk()\n"), InterpretResult::OK);
            ASSERT_EQ(run("fun other(q) {\n    __dprint(\"other ran\")\n    return q * 100\n}\nvar o = other\n__dprint(h(5))\n"), InterpretResult::OK);
            EXPECT_EQ(printed(), "8\n");

            // Dropped, the closure takes its function with it: nothing else names it
            ASSERT_EQ(run("h = none\n"), InterpretResult::OK);
            ASSERT_EQ(run("__dprint(mk()(1))\n"), InterpretResult::OK);
            EXPECT_EQ(printed(), "4\n");
        }

        TEST_P(CrossScript, AClassItsInitAndAMethod)
        {
            ASSERT_EQ(run("class P {\n    init(x) {\n        this.x = x\n    }\n    get() {\n        var t = this.x\n        return t * 2\n    }\n}\n"
                          "var q = P(4)\n"), InterpretResult::OK);
            ASSERT_EQ(run("fun other(q) {\n    __dprint(\"other ran\")\n    return q * 100\n}\nvar o = other\n"
                          "var p = P(3)\n__dprint(p.x)\n__dprint(p.get())\n__dprint(q.get())\n"), InterpretResult::OK);
            EXPECT_EQ(printed(), "3\n6\n8\n");
        }

        // A script's `fun sort` over the native, the script failed: the global stays the script's, as at
        // O0 a plain definition does, and a later script calls it
        TEST_P(CrossScript, AFailedScriptsFunctionOverANative)
        {
            ASSERT_EQ(run("import \"algorithm\"\nfun sort(x) {\n    var t = x\n    return 0\n}\n"
                          "var rows = [1]\nvar out = sort([2, 1]) + rows[5]\n"), InterpretResult::RUNTIME_ERROR);
            ASSERT_EQ(run("__dprint(sort([2, 1]))\n"), InterpretResult::OK);
            EXPECT_EQ(printed(), "0\n");
        }

        // A function of an ended script called from a native: it runs, and leaves no frame on the VM
        // nor a count on what it was given
        TEST_P(CrossScript, CalledFromANativeAfterItsScriptEnded)
        {
            Value result = makeNoneValue();
            std::vector<uint32_t> countsBefore, countsAfter;

            // Counts read in the call: the next script's freeze makes what stands in a global a constant
            vm.registerNative("callRec", [&](VM* v, int, Value*) -> Value {
                const Value args[2] = {v->findGlobal("a1"), v->findGlobal("a2")};
                countsBefore = {VMPools::countOf(args[0]), VMPools::countOf(args[1])};

                const Value answer = v->callFromNative(v->findGlobal("rec"), 2, args);
                result = answer;
                v->releaseAndDelete(answer);

                countsAfter = {VMPools::countOf(args[0]), VMPools::countOf(args[1])};
                return makeNoneValue();
            });

            ASSERT_EQ(run("var seen = 0\n"
                          "fun rec(x, y) {\n    seen = seen + 1\n    return x[0] + y[0]\n}\n"), InterpretResult::OK);

            // The arguments made by the calling script, at run time: counted
            ASSERT_EQ(run("fun zz(q) {\n    var t = q\n    return t\n}\nvar z = zz\n"
                          "fun mk(n) {\n    return [n, 2]\n}\n"
                          "var a1 = mk(1)\nvar a2 = mk(3)\n"
                          "callRec()\n__dprint(seen)\n"), InterpretResult::OK);
            EXPECT_EQ(printed(), "1\n");
            EXPECT_TRUE(IS_INT(result) and AS_INT(result) == 4);

            EXPECT_EQ(vm.frameCount, 0);
            EXPECT_EQ(vm.stack.size(), 0u);
            ASSERT_EQ(countsBefore.size(), 2u);
            EXPECT_LT(countsBefore[0], VMPools::immortalFloor);
            EXPECT_EQ(countsAfter, countsBefore);
        }

        // A function made by another, which its script never called: the maker holds it, and it outlives
        // the script with its maker
        TEST_P(CrossScript, AFunctionMadeByOneTheScriptNeverCalled)
        {
            ASSERT_EQ(run(makersSource), InterpretResult::OK);
            ASSERT_EQ(run(callsOfTheMakers), InterpretResult::OK);
            EXPECT_EQ(printed(), makersPrinted);

            // Again, from a third script
            ASSERT_EQ(run(callsOfTheMakers), InterpretResult::OK);
            EXPECT_EQ(printed(), makersPrinted);
        }

        // What no global names goes with its script: the functions do not pile up run after run
        TEST_P(CrossScript, NoFunctionKeptThatNothingNames)
        {
            const std::vector<std::string> sources = {
                // Top-level code only
                "var x = 1\nx = x + 1\n",
                // A counted closure, dropped at the end of its block
                "{\n    var c = 1\n    var h = fun() {\n        return c + 1\n    }\n    __dprint(h())\n}\n",
            };

            for (const auto& source : sources)
            {
                ASSERT_EQ(run(source), InterpretResult::OK) << source;
                const size_t after = vm.pools.functionPool.getNbElements();

                for (int i = 0; i < 50; ++i)
                    ASSERT_EQ(run(source), InterpretResult::OK) << source;

                EXPECT_EQ(vm.pools.functionPool.getNbElements(), after) << source;
                printed();
            }

            // Neither a compile error nor a script compiled only keeps what it compiled
            const size_t before = vm.pools.functionPool.getNbElements();

            EXPECT_EQ(run("fun f(a) {\n    return a +\n}\n"), InterpretResult::COMPILE_ERROR);
            EXPECT_EQ(vm.pools.functionPool.getNbElements(), before);

            EXPECT_EQ(vm.interpretFromText(addSource + "var g = fun(a) {\n    return a\n}\n", true), InterpretResult::OK);
            EXPECT_EQ(vm.pools.functionPool.getNbElements(), before);
            EXPECT_EQ(vm.frameCount, 0);
            EXPECT_EQ(vm.stack.size(), 0u);
        }

        INSTANTIATE_TEST_SUITE_P(Ways, CrossScript, ::testing::Values(
            Way{VmOptimizationLevel::O0, ScriptFrontEnd::Ast, From::Text},
            Way{VmOptimizationLevel::O0, ScriptFrontEnd::Ast, From::File},
            Way{VmOptimizationLevel::O3, ScriptFrontEnd::Ast, From::Text},
            Way{VmOptimizationLevel::O3, ScriptFrontEnd::Ast, From::File},
            Way{VmOptimizationLevel::O0, ScriptFrontEnd::Pratt, From::Text}), nameOf);

        namespace
        {
            std::vector<char> compiled(const std::string& source, VmOptimizationLevel level)
            {
                EntitySystem ecs;
                ecs.setVMOptimizationLevel(level);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

                VM compiler;
                ecs.setupVm(compiler);

                Lexer lexer;
                lexer.readFromText(source);

                std::vector<char> bytes;
                EXPECT_TRUE(compiler.compileToBytecode(lexer.getTokens(), bytes));

                return bytes;
            }
        }

        // A .pgc keeps where each function is written: a handler taken from a script run from its bytecode
        // is found by its file, line and column (functionHookRef)
        TEST(CrossScriptBytecode, PgcKeepsWhereAFunctionIsWritten)
        {
            const std::string source = "fun first(a) {\n    return a\n}\n\nvar second = fun(b) {\n    return b\n}\n";

            EntitySystem ecs;
            ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

            VM compiler;
            ecs.setupVm(compiler);
            compiler.currentFileName = "a.pg";

            Lexer lexer;
            lexer.readFromText(source);

            std::vector<char> bytes;
            ASSERT_TRUE(compiler.compileToBytecode(lexer.getTokens(), bytes));

            VM vm;
            ecs.setupVm(vm);

            std::istringstream in(std::string(bytes.begin(), bytes.end()), std::ios::binary);
            Chunk chunk;
            ASSERT_TRUE(ChunkSerializer::deserialize(chunk, in, &vm));

            std::vector<const ObjFunction*> functions;

            for (const Value& value : chunk.constants)
                if (IS_FUNC(value))
                    functions.push_back(vm.asFunction(value));

            ASSERT_EQ(functions.size(), 2u);

            // `first` at its name, the anonymous one at its `fun`
            EXPECT_EQ(functions[0]->sourceFile, "a.pg");
            EXPECT_EQ(functions[0]->sourceLine, 1);
            EXPECT_EQ(functions[0]->sourceColumn, 5);

            EXPECT_EQ(functions[1]->sourceFile, "a.pg");
            EXPECT_EQ(functions[1]->sourceLine, 5);
            EXPECT_EQ(functions[1]->sourceColumn, 14);
        }

        // A .pgc of the version before function places is refused, not read wrong
        TEST(CrossScriptBytecode, PgcOfAnOldVersionIsRefused)
        {
            const auto dir = std::filesystem::temp_directory_path() / ("pg_old_pgc_" + std::to_string(::getpid()));
            std::filesystem::create_directories(dir);
            const auto file = dir / "old.pgc";

            {
                std::ofstream out(file, std::ios::binary);
                const uint32_t header[] = {BYTECODE_MAGIC, 1};
                out.write(reinterpret_cast<const char*>(header), sizeof(header));
                out << std::string(64, '\0');
            }

            VM vm;
            Chunk chunk;
            EXPECT_FALSE(ChunkSerializer::deserializeFromFile(chunk, file.string(), &vm));

            std::filesystem::remove_all(dir);
        }

        // Run from bytecode, the script's function goes as it ends (cleanupFunction), its nested ones stay
        // while a global names them
        TEST(CrossScriptBytecode, AFunctionOfAScriptRunFromBytecode)
        {
            for (const auto level : {VmOptimizationLevel::O0, VmOptimizationLevel::O3})
            {
                // Written twice: plain globals, not consts
                const std::string source = "var g = none\ng = fun(a) {\n    var t = a\n    return t + 1\n}\n"
                                           "var h = none\nfun mk() {\n    var c = 3\n    return fun(a) {\n        return a + c\n    }\n}\nh = mk()\n";
                const std::vector<char> bytes = compiled(source, level);

                EntitySystem ecs;
                ecs.setVMOptimizationLevel(level);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

                VM vm;
                ecs.setupVm(vm);

                ASSERT_EQ(vm.interpretFromCachedBytecode(bytes, 0, "first"), InterpretResult::OK);
                ASSERT_EQ(vm.interpretFromText("fun other(q) {\n    __dprint(\"other ran\")\n    return q * 100\n}\nvar o = other\n"
                                               "__dprint(g(1))\n__dprint(h(1))\n"), InterpretResult::OK);
                EXPECT_EQ(vm.testOutput, "2\n4\n") << "at O" << static_cast<int>(level);

                // Prepared, run, and cleaned up as a reloaded rule is
                vm.testOutput.clear();
                ObjFunction* fn = vm.prepareCachedFunction(bytes, "prepared");
                ASSERT_NE(fn, nullptr);
                ASSERT_EQ(vm.runPreparedFunction(fn, 0, "prepared"), InterpretResult::OK);
                vm.cleanupFunction(fn);

                ASSERT_EQ(vm.interpretFromText("fun other2(q) {\n    __dprint(\"other ran\")\n    return q * 100\n}\nvar o2 = other2\n"
                                               "__dprint(g(1))\n__dprint(h(1))\n"), InterpretResult::OK);
                EXPECT_EQ(vm.testOutput, "2\n4\n") << "at O" << static_cast<int>(level);
            }
        }

        // The makers' script run from bytecode, once (cleaned up as it ends) and prepared then cleaned up:
        // the functions they make were in no compiler's list, their maker holds them
        TEST(CrossScriptBytecode, AFunctionMadeByOneTheScriptNeverCalled)
        {
            for (const auto level : {VmOptimizationLevel::O0, VmOptimizationLevel::O3})
            {
                const std::vector<char> bytes = compiled(makersSource, level);

                EntitySystem ecs;
                ecs.setVMOptimizationLevel(level);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

                VM vm;
                ecs.setupVm(vm);

                ASSERT_EQ(vm.interpretFromCachedBytecode(bytes, 0, "makers"), InterpretResult::OK);
                ASSERT_EQ(vm.interpretFromText(callsOfTheMakers), InterpretResult::OK);
                EXPECT_EQ(vm.testOutput, makersPrinted) << "at O" << static_cast<int>(level);

                vm.testOutput.clear();
                ObjFunction* fn = vm.prepareCachedFunction(bytes, "makers");
                ASSERT_NE(fn, nullptr);
                ASSERT_EQ(vm.runPreparedFunction(fn, 0, "makers"), InterpretResult::OK);
                vm.cleanupFunction(fn);

                ASSERT_EQ(vm.interpretFromText(callsOfTheMakers), InterpretResult::OK);
                EXPECT_EQ(vm.testOutput, makersPrinted) << "at O" << static_cast<int>(level);
            }
        }

        // Bytecode holding the import opcode no compiler emits any more is refused, not run: it made
        // closures over the functions of a VM of its own
        TEST(CrossScriptBytecode, TheLegacyImportOpcodeIsRefused)
        {
            VM vm;

            Chunk chunk;
            chunk.addConstant(vm.createString("a_module"), 1);
            chunk.addCode(OpCode::OP_Import, 1);
            chunk.addCode(OpCode::OP_None, 1);
            chunk.addCode(OpCode::OP_Return, 1);

            std::ostringstream out(std::ios::binary);
            ASSERT_TRUE(ChunkSerializer::serialize(chunk, out, &vm));

            const std::string text = out.str();
            const std::vector<char> bytes(text.begin(), text.end());

            EXPECT_EQ(vm.interpretFromCachedBytecode(bytes, 0, "legacy"), InterpretResult::RUNTIME_ERROR);
            EXPECT_EQ(vm.frameCount, 0);
        }

        // A prepared script run many times, or prepared, run and cleaned up again and again: the functions
        // nested in it, at every depth, do not pile up
        TEST(CrossScriptBytecode, NestedFunctionsDoNotPileUp)
        {
            // Every function captures: no shared closure keeps one
            const std::string source =
                "{\n    var c = 1\n    var h = fun() {\n        var d = c\n        return fun() {\n            return d + 1\n        }\n    }\n"
                "    __dprint(h()())\n}\n";

            for (const auto level : {VmOptimizationLevel::O0, VmOptimizationLevel::O3})
            {
                const std::vector<char> bytes = compiled(source, level);

                EntitySystem ecs;
                ecs.setVMOptimizationLevel(level);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

                VM vm;
                ecs.setupVm(vm);

                ObjFunction* fn = vm.prepareCachedFunction(bytes, "nested");
                ASSERT_NE(fn, nullptr);
                ASSERT_EQ(vm.runPreparedFunction(fn, 0, "nested"), InterpretResult::OK);
                const size_t afterOne = vm.pools.functionPool.getNbElements();

                for (int i = 0; i < 50; ++i)
                    ASSERT_EQ(vm.runPreparedFunction(fn, 0, "nested"), InterpretResult::OK);

                EXPECT_EQ(vm.pools.functionPool.getNbElements(), afterOne) << "at O" << static_cast<int>(level);

                vm.cleanupFunction(fn);
                const size_t afterCleanup = vm.pools.functionPool.getNbElements();

                for (int i = 0; i < 50; ++i)
                {
                    fn = vm.prepareCachedFunction(bytes, "nested");
                    ASSERT_EQ(vm.runPreparedFunction(fn, 0, "nested"), InterpretResult::OK);
                    vm.cleanupFunction(fn);

                    ASSERT_EQ(vm.interpretFromCachedBytecode(bytes, 0, "nested"), InterpretResult::OK);
                }

                EXPECT_EQ(vm.pools.functionPool.getNbElements(), afterCleanup) << "at O" << static_cast<int>(level);
                std::string expected;

                for (int i = 0; i < 1 + 50 + 2 * 50; ++i)
                    expected += "2\n";

                EXPECT_EQ(vm.testOutput, expected) << "at O" << static_cast<int>(level);
            }
        }
    }
}
