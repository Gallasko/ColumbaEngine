// Each script of test/pgcompiler/aot/scripts runs twice on a VM set up as the engine's, at O3: its
// native funs interpreted (AotRegistry off), then as the C++ tools/gen_natives.pg wrote for them (on).
// Output and errors must be the same, and the C++ must have run.

#include "gtest/gtest.h"

#include "Compiler/aot/registry.h"
#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "logger.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace pg
{
    namespace test
    {
        namespace
        {
            // The log's errors and infos, as they come
            struct Capture : public Logger::LogSink
            {
                std::mutex lock;
                std::vector<std::string> errors;
                std::vector<std::string> infos;

                void processLog(const Logger::Info& log) override
                {
                    std::lock_guard<std::mutex> guard(lock);

                    if (log.level == Logger::InfoLevel::error)
                        errors.push_back(log.message);
                    else if (log.level == Logger::InfoLevel::info)
                        infos.push_back(log.message);
                }
            };

            struct ScriptRun
            {
                InterpretResult result;
                std::string output;
                std::string error;              // the first error's text
                std::vector<std::string> infos;
                size_t tracked = 0;             // vm.getTotalTrackedObjects() after the run
                size_t nativeFunctions = 0;     // of them, the native functions
            };

            std::string script(const std::string& stem)
            {
                return std::string(AOT_SCRIPTS_DIR) + "/" + stem + ".pg";
            }

            // `runs` runs of the script on one VM (the later runs see what the earlier left)
            std::vector<ScriptRun> run(const std::string& stem, bool natives, int runs = 1)
            {
                auto sink = Logger::registerSink<Capture>();
                auto* capture = static_cast<Capture*>(sink.get());

                aot::AotRegistry::instance().setEnabled(natives);

                std::vector<ScriptRun> out;

                {
                    EntitySystem ecs;
                    ecs.setVMOptimizationLevel(VmOptimizationLevel::O3);
                    ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

                    VM vm;
                    ecs.setupVm(vm);

                    for (int i = 0; i < runs; ++i)
                    {
                        {
                            std::lock_guard<std::mutex> guard(capture->lock);
                            capture->errors.clear();
                            capture->infos.clear();
                        }

                        vm.testOutput.clear();

                        ScriptRun r;
                        r.result = vm.interpretFromFile(script(stem));
                        r.output = vm.testOutput;
                        r.tracked = vm.getTotalTrackedObjects();
                        r.nativeFunctions = vm.pools.nativeFuncPool.getNbElements();

                        std::lock_guard<std::mutex> guard(capture->lock);
                        r.error = capture->errors.empty() ? "" : capture->errors.front();
                        r.infos = capture->infos;
                        out.push_back(r);
                    }
                }

                aot::AotRegistry::instance().setEnabled(true);
                Logger::removeSink(sink);
                return out;
            }

            std::string firstLine(const std::string& text)
            {
                return text.substr(0, text.find('\n'));
            }

            // The names of the script's native funs
            std::vector<std::string> nativeFuns(const std::string& stem)
            {
                std::ifstream in(script(stem));
                std::stringstream text;
                text << in.rdbuf();

                const std::string source = text.str();
                const std::regex declaration("native fun ([A-Za-z_][A-Za-z0-9_]*)");

                std::vector<std::string> names;

                for (auto it = std::sregex_iterator(source.begin(), source.end(), declaration); it != std::sregex_iterator(); ++it)
                    names.push_back((*it)[1]);

                return names;
            }

            bool sawInfo(const ScriptRun& r, const std::string& text)
            {
                for (const auto& info : r.infos)
                    if (info == text)
                        return true;

                return false;
            }
        }

        class AotNatives : public ::testing::TestWithParam<std::string> {};

        // Same output, same error, and the C++ of every native fun ran
        TEST_P(AotNatives, SameWithTheirCxx)
        {
            const std::string stem = GetParam();

            const ScriptRun interpreted = run(stem, false).front();
            const ScriptRun native = run(stem, true).front();

            EXPECT_EQ(native.result, interpreted.result);
            EXPECT_EQ(native.output, interpreted.output);
            EXPECT_EQ(firstLine(native.error), firstLine(interpreted.error)) << native.error;

            for (const std::string& name : nativeFuns(stem))
            {
                EXPECT_TRUE(sawInfo(native, "native fun '" + name + "': C++")) << name;
                EXPECT_TRUE(sawInfo(interpreted, "native fun '" + name + "': interpreted (no C++ for it)")) << name;
            }
        }

        INSTANTIATE_TEST_SUITE_P(Scripts, AotNatives, ::testing::Values(
            "pi", "ints", "calls", "floats", "strings", "lines",
            "sum_squares", "mean", "matmul", "lists", "walks", "failing_loop", "same_list_twice",
            "tables", "boids",
            "alias", "order", "deep", "linecall", "nested_none",
            "float_by_int", "float_by_int_zero", "float_divisors", "float_remainder_zero",
            "string_index"
        ), [](const ::testing::TestParamInfo<std::string>& info) { return info.param; });

        // Review Focus 1: a native failing mid-loop, run three times on one VM, keeps nothing the
        // interpreter would not. (The interpreter itself keeps a few objects per failed run, 2026-12-03:
        // the C++ must add none to that.) Apart from the C++ native itself: each run is a script of its
        // own, which defines `fails` again (a kept definition ends with its interpreted script, as at
        // O0, 2026-12-04), and the native the run before made stands in the global as the next run
        // starts, which makes it a constant: replaced, it is not freed. One a definition, not a failure
        TEST(AotNativeErrors, FailingLoopLeavesNothing)
        {
            std::vector<ScriptRun> both[2];

            for (bool natives : {false, true})
            {
                both[natives] = run("failing_loop", natives, 3);
                ASSERT_EQ(both[natives].size(), 3u);

                for (const ScriptRun& r : both[natives])
                {
                    EXPECT_EQ(r.result, InterpretResult::RUNTIME_ERROR) << natives;
                    EXPECT_EQ(firstLine(r.error), "Cannot convert a none value to ElementType") << natives << ": " << r.error;
                }
            }

            const auto grown = [](const std::vector<ScriptRun>& runs) { return static_cast<long>(runs[2].tracked) - static_cast<long>(runs[1].tracked); };
            const auto grownNatives = [](const std::vector<ScriptRun>& runs) { return static_cast<long>(runs[2].nativeFunctions) - static_cast<long>(runs[1].nativeFunctions); };

            EXPECT_EQ(grownNatives(both[true]), 1);
            EXPECT_EQ(grownNatives(both[false]), 0);
            EXPECT_EQ(grown(both[true]) - grownNatives(both[true]), grown(both[false]));
        }

        // Final review, Important 5: a list entering both as [int] and nested in a {[float]} is converted
        // to floats by the second (phase 1 checks distinctness at the top level only). The interpreter
        // goes on with floats; the C++ cannot hold one in an int local: it says so, and never reads the
        // double's bits as an int
        TEST(AotNativeErrors, NestedTypesRaiseNotGarbage)
        {
            const ScriptRun interpreted = run("nested_types", false).front();
            const ScriptRun native = run("nested_types", true).front();

            EXPECT_EQ(interpreted.output, "3\n");
            EXPECT_EQ(native.result, InterpretResult::RUNTIME_ERROR);
            EXPECT_NE(native.error.find("a float where an int is needed"), std::string::npos) << native.error;
        }

        // After a compiled-along call returns, an error names the caller's line, not the callee's
        TEST(AotNativeErrors, NameTheirLineAfterACall)
        {
            const ScriptRun native = run("linecall", true).front();

            EXPECT_EQ(native.result, InterpretResult::RUNTIME_ERROR);
            EXPECT_NE(native.error.find("Division by zero\n[line 13] in native fun 'lc'"), std::string::npos) << native.error;
        }

        // The error of a native names the line of the statement that failed
        TEST(AotNativeErrors, NameTheirLine)
        {
            const ScriptRun native = run("lines", true).front();

            EXPECT_EQ(native.result, InterpretResult::RUNTIME_ERROR);
            EXPECT_NE(native.error.find("Division by zero\n[line 6] in native fun 'f'"), std::string::npos) << native.error;
        }
    }
}
