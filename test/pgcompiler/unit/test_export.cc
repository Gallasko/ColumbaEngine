#include "gtest/gtest.h"

#include "export.h"
#include "Helpers/process.h"

#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace pg
{
    namespace test
    {
        namespace
        {
            // A directory of the test's own, removed when the test ends, failed or not. Not named
            // pg_export_*: those are the exporter's
            struct Scratch
            {
                std::filesystem::path dir;

                Scratch()
                {
                    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
                    dir = std::filesystem::temp_directory_path() / ("pgx_test_" + std::string(info->name()) + "_" + std::to_string(getpid()));
                    std::filesystem::remove_all(dir);
                    std::filesystem::create_directories(dir);
                }

                ~Scratch() { std::filesystem::remove_all(dir); }
            };

            std::filesystem::path bootstrap()
            {
                return std::filesystem::current_path() / "PgCompilerBootstrap";
            }

            void write(const std::filesystem::path& path, const std::string& text)
            {
                std::filesystem::create_directories(path.parent_path());
                std::ofstream out(path, std::ios::trunc);
                out << text;
            }

            process::Result exportScript(const std::filesystem::path& script, const std::filesystem::path& out, const std::vector<std::string>& extra)
            {
                std::vector<std::string> argv = {bootstrap().string()};
                argv.insert(argv.end(), extra.begin(), extra.end());
                argv.insert(argv.end(), {"--export", out.string(), script.string()});

                return process::run(argv, {});
            }

            process::Result runExe(const std::filesystem::path& exe, const std::vector<std::string>& args, const std::filesystem::path& cwd,
                                   const std::vector<std::pair<std::string, std::string>>& env)
            {
                std::vector<std::string> argv = {exe.string()};
                argv.insert(argv.end(), args.begin(), args.end());

                process::Options options;
                options.cwd = cwd.string();
                options.env = env;

                return process::run(argv, options);
            }

            process::Result runCli(const std::filesystem::path& script, const std::vector<std::string>& args)
            {
                std::vector<std::string> argv = {bootstrap().string(), script.string()};
                argv.insert(argv.end(), args.begin(), args.end());

                return process::run(argv, {});
            }

            // out without the lines drop(line) is true for
            template <typename Drop>
            std::string without(const std::string& out, Drop drop)
            {
                std::istringstream in(out);
                std::string line, kept;

                while (std::getline(in, line))
                    if (not drop(line))
                        kept += line + "\n";

                if (not out.empty() and out.back() != '\n' and not kept.empty())
                    kept.pop_back();

                return kept;
            }

            // The CLI's output without its "8 bytes per Value on this platform." line
            std::string withoutBanner(const std::string& out)
            {
                return without(out, [](const std::string& line) { return line.find("bytes per Value") != std::string::npos; });
            }

            // ... and without the log lines (coloured, "\x1B[31m[Error]: ..."): a runtime error's trace names the
            // top-level function "<script #0>" when compiled from source and "script" when loaded from a .pgc
            std::string withoutLogs(const std::string& out)
            {
                return without(withoutBanner(out), [](const std::string& line) { return line.rfind("\x1B[", 0) == 0; });
            }

            std::set<std::string> exportDirs()
            {
                std::set<std::string> dirs;

                for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::temp_directory_path()))
                    if (entry.path().filename().string().rfind("pg_export_", 0) == 0)
                        dirs.insert(entry.path().string());

                return dirs;
            }
        }

        TEST(ExportPayload, EscapesTheScriptName)
        {
            const std::string text = exporter::payloadSource({'P', 'G'}, "a\"b\\c.pg", VmOptimizationLevel::O3, {});

            EXPECT_NE(text.find("\"a\\\"b\\\\c.pg\""), std::string::npos) << text;
            EXPECT_NE(text.find("runExported"), std::string::npos) << text;
        }

        TEST(ExportPayload, ListsOnlyTheCompiledNatives)
        {
            const std::string text = exporter::payloadSource({'P'}, "s.pg", VmOptimizationLevel::O3,
                {{"fast", "0123456789abcdef", "", 1}, {"slow", "", "has no typed AST form", 2}});

            EXPECT_NE(text.find("\"fast\", \"0123456789abcdef\""), std::string::npos) << text;
            EXPECT_EQ(text.find("\"slow\""), std::string::npos) << text;
        }

        TEST(Export, PlainScriptRunsStandalone)
        {
            Scratch scratch;
            const auto src = scratch.dir / "src";
            const auto copy = scratch.dir / "copy";
            const auto elsewhere = scratch.dir / "elsewhere";

            const std::string main = "import \"lib\"\nimport \"string\"\nprint(twice(21))\nprint(getArg(2))\n__dprint(toString(7))\n";
            const std::string lib = "fun twice(x) { return x * 2 }\n";

            write(src / "main.pg", main);
            write(src / "lib.pg", lib);
            write(copy / "main.pg", main);
            write(copy / "lib.pg", lib);
            std::filesystem::create_directories(elsewhere);

            const auto before = exportDirs();
            const auto exported = exportScript(src / "main.pg", scratch.dir / "prog", {});
            ASSERT_EQ(exported.code, 0) << exported.out << exported.err;
            ASSERT_TRUE(std::filesystem::exists(scratch.dir / "prog")) << exported.out << exported.err;

            // No script, no .pgc left behind: the executable carries the program
            std::filesystem::remove_all(src);

            const auto cli = runCli(copy / "main.pg", {"hello"});
            const auto run = runExe(scratch.dir / "prog", {"hello"}, elsewhere, {});

            EXPECT_EQ(run.code, 0) << run.out << run.err;
            EXPECT_EQ(withoutBanner(cli.out), run.out);
            EXPECT_NE(run.out.find("42"), std::string::npos) << run.out;
            EXPECT_NE(run.out.find("hello"), std::string::npos) << run.out;
            EXPECT_NE(run.out.find("7"), std::string::npos) << run.out;
            EXPECT_EQ(exportDirs(), before);
        }

        TEST(Export, RuntimeErrorExitsOne)
        {
            Scratch scratch;
            const std::string source = "print(1)\n__dprint(2)\nnotDefinedAnywhere(3)\nprint(4)\n";

            write(scratch.dir / "s.pg", source);
            write(scratch.dir / "copy" / "s.pg", source);

            const auto exported = exportScript(scratch.dir / "s.pg", scratch.dir / "prog", {});
            ASSERT_EQ(exported.code, 0) << exported.out << exported.err;

            const auto cli = runCli(scratch.dir / "copy" / "s.pg", {});
            const auto run = runExe(scratch.dir / "prog", {}, scratch.dir, {});

            EXPECT_EQ(run.code, 1) << run.out << run.err;
            EXPECT_EQ(withoutLogs(cli.out), withoutLogs(run.out));
            EXPECT_NE(run.out.find("Undefined global variable 'notDefinedAnywhere'"), std::string::npos) << run.out;
            EXPECT_EQ(run.out.find("4"), std::string::npos) << run.out;
        }

        TEST(Export, PathsWithSpaces)
        {
            Scratch scratch;
            const auto dir = scratch.dir / "with space";
            const auto script = dir / "my script.pg";

            write(script, "print(getArg(1))\n");

            const auto exported = exportScript(script, dir / "my prog", {});
            ASSERT_EQ(exported.code, 0) << exported.out << exported.err;

            const auto run = runExe(dir / "my prog", {}, scratch.dir, {});

            EXPECT_EQ(run.code, 0) << run.out << run.err;
            EXPECT_EQ(run.out.rfind(script.string() + "\n", 0), 0u) << run.out;
        }

        TEST(Export, ReexportReplaces)
        {
            Scratch scratch;
            const auto script = scratch.dir / "s.pg";
            const auto out = scratch.dir / "prog";

            write(script, "print(1)\n");
            const auto first = exportScript(script, out, {});
            ASSERT_EQ(first.code, 0) << first.out << first.err;

            write(script, "print(2)\n");
            const auto second = exportScript(script, out, {});
            ASSERT_EQ(second.code, 0) << second.out << second.err;

            const auto run = runExe(out, {}, scratch.dir, {});

            EXPECT_EQ(run.code, 0) << run.out << run.err;
            EXPECT_EQ(run.out.rfind("2\n", 0), 0u) << run.out;
        }

        TEST(Export, NativesRunAsCxx)
        {
            Scratch scratch;
            const auto src = scratch.dir / "src";

            write(src / "main.pg",
                "import \"string\"\n"
                "const order = \"roygbv\"\n"
                "native fun getDist(prev: string, current: string)\n"
                "{\n"
                "    var prevIndex = indexOf(order, prev)\n"
                "    var currentIndex = indexOf(order, current)\n"
                "    if (currentIndex < prevIndex)\n"
                "        return currentIndex + 6 - prevIndex\n"
                "    else if (currentIndex > prevIndex)\n"
                "        return currentIndex - prevIndex\n"
                "    else\n"
                "        return 6\n"
                "}\n"
                "print(getDist(\"r\", \"y\"))\n"
                "print(getDist(\"y\", \"r\"))\n");

            const auto exported = exportScript(src / "main.pg", scratch.dir / "prog", {});
            ASSERT_EQ(exported.code, 0) << exported.out << exported.err;
            EXPECT_EQ(exported.out.find("stays interpreted"), std::string::npos) << exported.out;

            const auto run = runExe(scratch.dir / "prog", {}, scratch.dir, {{"PG_EXPORT_INFO", "1"}});

            EXPECT_EQ(run.code, 0) << run.out << run.err;
            EXPECT_NE((run.out + run.err).find("native fun 'getDist': C++"), std::string::npos) << run.out << run.err;
            EXPECT_NE(run.out.find("2\n4\n"), std::string::npos) << run.out;
        }

        TEST(Export, InterpretedNativeIsExportedWithAWarning)
        {
            Scratch scratch;

            write(scratch.dir / "main.pg",
                "native fun g(x: int): int\n{\n    import \"math\"\n    return x + 1\n}\nprint(g(1))\n");

            const auto exported = exportScript(scratch.dir / "main.pg", scratch.dir / "prog", {});
            ASSERT_EQ(exported.code, 0) << exported.out << exported.err;

            const std::string out = exported.out + exported.err;
            const auto warning = out.find("native fun 'g' stays interpreted");

            ASSERT_NE(warning, std::string::npos) << out;
            EXPECT_GT(warning, out.find("Exported")); // after the executable's path
            EXPECT_NE(out.find("has no typed AST form"), std::string::npos) << out;

            const auto run = runExe(scratch.dir / "prog", {}, scratch.dir, {});

            EXPECT_EQ(run.code, 0) << run.out << run.err;
            EXPECT_NE(run.out.find("2"), std::string::npos) << run.out;
        }

        TEST(Export, MissingNativeStopsTheExecutable)
        {
            Scratch scratch;

            write(scratch.dir / "s.pg", "print(1)\n");

            const auto compiled = process::run({bootstrap().string(), "-c", "-o", (scratch.dir / "s.pgc").string(), (scratch.dir / "s.pg").string()}, {});
            ASSERT_EQ(compiled.code, 0) << compiled.out << compiled.err;

            std::ifstream in(scratch.dir / "s.pgc", std::ios::binary);
            const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            ASSERT_FALSE(bytes.empty());

            write(scratch.dir / "payload.cpp", exporter::payloadSource(bytes, "s.pg", VmOptimizationLevel::O3, {{"ghost", "0123456789abcdef", "", 1}}));

            const auto built = process::run(exporter::compileCommand({scratch.dir / "payload.cpp"}, (scratch.dir / "prog").string()), {});
            ASSERT_EQ(built.code, 0) << built.out << built.err;

            const auto run = runExe(scratch.dir / "prog", {}, scratch.dir, {});

            EXPECT_EQ(run.code, 1) << run.out << run.err;
            EXPECT_NE((run.out + run.err).find("ghost"), std::string::npos) << run.out << run.err;
            EXPECT_EQ(run.out.find("1"), std::string::npos) << run.out;
        }
    }
}
