#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "Helpers/process.h"
#include "Helpers/scripthost.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace pg
{
    namespace test
    {
        namespace
        {
            std::filesystem::path scratchDir()
            {
                const auto dir = std::filesystem::temp_directory_path() / ("pg_script_host_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()));
                std::filesystem::create_directories(dir);
                return dir;
            }

            // Compiles source to a .pgc with the CLI, returns its bytes
            std::vector<char> compiled(const std::string& source)
            {
                const auto dir = scratchDir();

                {
                    std::ofstream out(dir / "s.pg");
                    out << source;
                }

                const auto pgc = dir / "s.pgc";
                const auto run = process::run({(std::filesystem::current_path() / "PgCompilerBootstrap").string(), "-c", "-o", pgc.string(), (dir / "s.pg").string()}, {});
                EXPECT_EQ(run.code, 0) << run.out << run.err;

                std::ifstream in(pgc, std::ios::binary);
                std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                in.close();   // Windows removes no open file

                std::filesystem::remove_all(dir);

                return bytes;
            }
        }

        TEST(ScriptHost, RunsBytecodeFromMemory)
        {
            const auto bytes = compiled("import \"string\"\n__dprint(toString(1 + 2 + 3))\n");

            EntitySystem ecs;
            VM vm;
            host::setupVm(ecs, vm, {});

            EXPECT_EQ(host::runBytecode(vm, bytes, "s.pg"), InterpretResult::OK);
            EXPECT_EQ(vm.testOutput, "6\n");
            EXPECT_EQ(host::report(vm, InterpretResult::OK), 0);
            EXPECT_EQ(host::report(vm, InterpretResult::RUNTIME_ERROR), 1);
        }

        TEST(ScriptHost, GetArgReadsTheGivenArgs)
        {
            const auto bytes = compiled("__dprint(getArg(2))\n__dprint(getArgCount())\n__dprint(getArg(9))\n");

            EntitySystem ecs;
            VM vm;
            host::Options options;
            options.args = {"bin", "s.pg", "hello"};
            host::setupVm(ecs, vm, options);

            ASSERT_EQ(host::runBytecode(vm, bytes, "s.pg"), InterpretResult::OK);
            EXPECT_EQ(vm.testOutput, "hello\n3\n\n");
        }

        TEST(ScriptHost, CliOutputUnchanged)
        {
            const auto dir = scratchDir();

            {
                std::ofstream out(dir / "s.pg");
                out << "print(getArg(2))\n__dprint(1)\n";
            }

            const auto run = process::run({(std::filesystem::current_path() / "PgCompilerBootstrap").string(), (dir / "s.pg").string(), "abc"}, {});

            EXPECT_EQ(run.code, 0);
            EXPECT_NE(run.out.find("abc"), std::string::npos) << run.out << run.err;
            EXPECT_TRUE(run.out.find("1\n") != std::string::npos or run.out.find("1\r\n") != std::string::npos) << run.out << run.err;   // CRLF on Windows

            std::filesystem::remove_all(dir);
        }
    }
}
