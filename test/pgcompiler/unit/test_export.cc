#include "gtest/gtest.h"

#include "export.h"
#include "Helpers/process.h"

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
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
            // An export's file as the tests name it: on Windows an executable is found by its .exe
#ifdef _WIN32
            const char* const progName = "prog.exe";
            const char* const myProgName = "my prog.exe";
            const char* const linkedName = "program.exe";   // the executable a --temp directory keeps
#else
            const char* const progName = "prog";
            const char* const myProgName = "my prog";
            const char* const linkedName = "program";
#endif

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

            // A child writes its text output with CRLF on Windows: read as LF, as the tests compare it
            process::Result lf(process::Result result)
            {
#ifdef _WIN32
                for (auto* text : {&result.out, &result.err})
                    text->erase(std::remove(text->begin(), text->end(), '\r'), text->end());
#endif
                return result;
            }

            void write(const std::filesystem::path& path, const std::string& text)
            {
                std::filesystem::create_directories(path.parent_path());
                std::ofstream out(path, std::ios::trunc);
                out << text;
            }

            process::Result exportScript(const std::filesystem::path& script, const std::filesystem::path& out, const std::vector<std::string>& extra,
                                         const std::vector<std::pair<std::string, std::string>>& env = {})
            {
                std::vector<std::string> argv = {bootstrap().string()};
                argv.insert(argv.end(), extra.begin(), extra.end());
                argv.insert(argv.end(), {"--export", out.string(), script.string()});

                process::Options options;
                options.env = env;

                return lf(process::run(argv, options));
            }

            process::Result runExe(const std::filesystem::path& exe, const std::vector<std::string>& args, const std::filesystem::path& cwd,
                                   const std::vector<std::pair<std::string, std::string>>& env)
            {
                std::vector<std::string> argv = {exe.string()};
                argv.insert(argv.end(), args.begin(), args.end());

                process::Options options;
                options.cwd = cwd.string();
                options.env = env;

                return lf(process::run(argv, options));
            }

            process::Result runCli(const std::filesystem::path& script, const std::vector<std::string>& args)
            {
                std::vector<std::string> argv = {bootstrap().string(), script.string()};
                argv.insert(argv.end(), args.begin(), args.end());

                return lf(process::run(argv, {}));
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
                {NativeOutcome::compiledAs("fast", "0123456789abcdef", 1, "s.pg"),
                 NativeOutcome::interpreted("slow", "has no typed AST form", 2, "s.pg")});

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
            const auto exported = exportScript(src / "main.pg", scratch.dir / progName, {});
            ASSERT_EQ(exported.code, 0) << exported.out << exported.err;
            ASSERT_TRUE(std::filesystem::exists(scratch.dir / progName)) << exported.out << exported.err;

            // No script, no .pgc left behind: the executable carries the program
            std::filesystem::remove_all(src);

            const auto cli = runCli(copy / "main.pg", {"hello"});
            const auto run = runExe(scratch.dir / progName, {"hello"}, elsewhere, {});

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

            const auto exported = exportScript(scratch.dir / "s.pg", scratch.dir / progName, {});
            ASSERT_EQ(exported.code, 0) << exported.out << exported.err;

            const auto cli = runCli(scratch.dir / "copy" / "s.pg", {});
            const auto run = runExe(scratch.dir / progName, {}, scratch.dir, {});

            EXPECT_EQ(run.code, 1) << run.out << run.err;
            EXPECT_EQ(withoutLogs(cli.out), withoutLogs(run.out));
            EXPECT_NE(run.out.find("Undefined global variable 'notDefinedAnywhere'"), std::string::npos) << run.out;
            EXPECT_EQ(run.out.find("4"), std::string::npos) << run.out;
        }

#ifdef _WIN32
        // --export prog writes prog.exe, as the linker would name it
        TEST(Export, WindowsAddsTheExeExtension)
        {
            Scratch scratch;
            write(scratch.dir / "s.pg", "print(5)\n");

            const auto exported = exportScript(scratch.dir / "s.pg", scratch.dir / "prog", {});
            ASSERT_EQ(exported.code, 0) << exported.out << exported.err;
            EXPECT_TRUE(std::filesystem::exists(scratch.dir / "prog.exe")) << exported.out;
            EXPECT_FALSE(std::filesystem::exists(scratch.dir / "prog"));

            // As a shell finds it: by its name without the extension
            const auto run = runExe(scratch.dir / "prog", {}, scratch.dir, {});
            EXPECT_EQ(run.code, 0) << run.out << run.err;
            EXPECT_NE(run.out.find("5"), std::string::npos) << run.out;
        }
#endif

        TEST(Export, PathsWithSpaces)
        {
            Scratch scratch;
            const auto dir = scratch.dir / "with space";
            const auto script = dir / "my script.pg";

            write(script, "print(getArg(1))\n");

            const auto exported = exportScript(script, dir / myProgName, {});
            ASSERT_EQ(exported.code, 0) << exported.out << exported.err;

            const auto run = runExe(dir / myProgName, {}, scratch.dir, {});

            EXPECT_EQ(run.code, 0) << run.out << run.err;
            EXPECT_EQ(run.out.rfind(script.string() + "\n", 0), 0u) << run.out;
        }

        TEST(Export, ReexportReplaces)
        {
            Scratch scratch;
            const auto script = scratch.dir / "s.pg";
            const auto out = scratch.dir / progName;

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

            const auto exported = exportScript(src / "main.pg", scratch.dir / progName, {});
            ASSERT_EQ(exported.code, 0) << exported.out << exported.err;
            EXPECT_EQ(exported.out.find("stays interpreted"), std::string::npos) << exported.out;

            const auto run = runExe(scratch.dir / progName, {}, scratch.dir, {{"PG_EXPORT_INFO", "1"}});

            EXPECT_EQ(run.code, 0) << run.out << run.err;
            EXPECT_NE((run.out + run.err).find("native fun 'getDist': C++"), std::string::npos) << run.out << run.err;
            EXPECT_NE(run.out.find("2\n4\n"), std::string::npos) << run.out;
        }

        // substring and charAt may raise: their C++ keeps PgScript's left-to-right order, so the error is
        // the interpreter's (substring's), not the one C++ would reach first
        TEST(Export, NativesThatMayRaiseKeepTheirOrder)
        {
            Scratch scratch;
            const std::string source = "import \"string\"\n"
                                       "native fun both(s: string): string\n"
                                       "{\n"
                                       "    return substring(s, 99) + charAt(s, 99)\n"
                                       "}\n"
                                       "print(both(\"abc\"))\n";

            write(scratch.dir / "s.pg", source);
            write(scratch.dir / "copy" / "s.pg", source);

            const auto exported = exportScript(scratch.dir / "s.pg", scratch.dir / progName, {});
            ASSERT_EQ(exported.code, 0) << exported.out << exported.err;
            EXPECT_EQ(exported.out.find("stays interpreted"), std::string::npos) << exported.out;

            const auto cli = runCli(scratch.dir / "copy" / "s.pg", {});
            const auto run = runExe(scratch.dir / progName, {}, scratch.dir, {});

            EXPECT_EQ(run.code, 1) << run.out << run.err;
            EXPECT_NE((cli.out + cli.err).find("substring"), std::string::npos) << cli.out << cli.err;
            EXPECT_NE((run.out + run.err).find("substring"), std::string::npos) << run.out << run.err;
            EXPECT_EQ((run.out + run.err).find("charAt"), std::string::npos) << run.out << run.err;
        }

        TEST(Export, InterpretedNativeIsExportedWithAWarning)
        {
            Scratch scratch;

            write(scratch.dir / "main.pg",
                "native fun g(x: int): int\n{\n    import \"math\"\n    return x + 1\n}\nprint(g(1))\n");

            const auto exported = exportScript(scratch.dir / "main.pg", scratch.dir / progName, {});
            ASSERT_EQ(exported.code, 0) << exported.out << exported.err;

            const std::string out = exported.out + exported.err;
            const auto warning = out.find("native fun 'g' stays interpreted");

            ASSERT_NE(warning, std::string::npos) << out;
            EXPECT_GT(warning, out.find("Exported")); // after the executable's path
            EXPECT_NE(out.find("has no typed AST form"), std::string::npos) << out;

            const auto run = runExe(scratch.dir / progName, {}, scratch.dir, {});

            EXPECT_EQ(run.code, 0) << run.out << run.err;
            EXPECT_NE(withoutLogs(run.out).find("2\n"), std::string::npos) << run.out;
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

            const std::vector<NativeOutcome> ghost = {NativeOutcome::compiledAs("ghost", "0123456789abcdef", 1, "s.pg")};
            write(scratch.dir / "payload.cpp", exporter::payloadSource(bytes, "s.pg", VmOptimizationLevel::O3, ghost));

            const auto object = process::run(exporter::compileCommand(scratch.dir / "payload.cpp", scratch.dir / "payload.o", scratch.dir / "payload.d"), {});
            ASSERT_EQ(object.code, 0) << object.out << object.err;

            const auto built = process::run(exporter::linkCommand({scratch.dir / "payload.o"}, (scratch.dir / progName).string()), {});
            ASSERT_EQ(built.code, 0) << built.out << built.err;

            const auto run = runExe(scratch.dir / progName, {}, scratch.dir, {});

            EXPECT_EQ(run.code, 1) << run.out << run.err;
            EXPECT_NE((run.out + run.err).find("ghost"), std::string::npos) << run.out << run.err;
            EXPECT_EQ(withoutLogs(run.out), "") << run.out;
        }

        TEST(Export, CompileErrorWritesNothing)
        {
            Scratch scratch;

            write(scratch.dir / "s.pg", "print(1\nvar = = 2\n");

            const auto before = exportDirs();
            const auto exported = exportScript(scratch.dir / "s.pg", scratch.dir / progName, {});

            EXPECT_EQ(exported.code, 1) << exported.out << exported.err;
            EXPECT_FALSE(std::filesystem::exists(scratch.dir / progName));
            EXPECT_EQ(exportDirs(), before);
        }

        TEST(Export, RefusedNativeWritesNothing)
        {
            Scratch scratch;

            write(scratch.dir / "s.pg", "native fun f(x)\n{\n    return x\n}\nprint(f(1))\n");

            const auto before = exportDirs();
            const auto exported = exportScript(scratch.dir / "s.pg", scratch.dir / progName, {});

            EXPECT_EQ(exported.code, 1) << exported.out << exported.err;
            EXPECT_FALSE(std::filesystem::exists(scratch.dir / progName));
            EXPECT_NE((exported.out + exported.err).find("native"), std::string::npos) << exported.out << exported.err;
            EXPECT_EQ(exportDirs(), before);
        }

        TEST(Export, FailingCompilerKeepsTheTempDir)
        {
            Scratch scratch;

            write(scratch.dir / "s.pg", "print(1)\n");

            const auto before = exportDirs();
            const auto exported = exportScript(scratch.dir / "s.pg", scratch.dir / progName, {}, {{"PG_EXPORT_CXX", "/bin/false"}});
            const auto after = exportDirs();

            EXPECT_EQ(exported.code, 1) << exported.out << exported.err;
            EXPECT_FALSE(std::filesystem::exists(scratch.dir / progName));
            ASSERT_EQ(after.size(), before.size() + 1);

            for (const auto& dir : after)
                if (not before.count(dir))
                {
                    EXPECT_NE((exported.out + exported.err).find(dir), std::string::npos) << exported.out << exported.err;
                    std::filesystem::remove_all(dir);
                }
        }

        TEST(Export, RefusesOtherOutputs)
        {
            Scratch scratch;

            write(scratch.dir / "s.pg", "print(1)\n");

            const std::vector<std::vector<std::string>> flags = {{"-c"}, {"-o", (scratch.dir / "x.pgc").string()}, {"--typed-natives", (scratch.dir / "x.sz").string()}};
            const std::vector<std::string> names = {"-c", "-o", "--typed-natives"};

            for (size_t i = 0; i < flags.size(); ++i)
            {
                const auto before = exportDirs();
                const auto exported = exportScript(scratch.dir / "s.pg", scratch.dir / progName, flags[i]);
                const auto text = withoutBanner(exported.out + exported.err);

                EXPECT_EQ(exported.code, 1) << names[i] << ": " << text;
                EXPECT_NE(text.find(names[i]), std::string::npos) << text;
                EXPECT_EQ(std::count(text.begin(), text.end(), '\n'), 1) << text;
                EXPECT_FALSE(std::filesystem::exists(scratch.dir / progName));
                EXPECT_FALSE(std::filesystem::exists(scratch.dir / "x.pgc"));
                EXPECT_FALSE(std::filesystem::exists(scratch.dir / "x.sz"));
                EXPECT_EQ(exportDirs(), before);
            }
        }

        TEST(Export, MissingOutputDirFails)
        {
            Scratch scratch;

            write(scratch.dir / "s.pg", "print(1)\n");

            const auto before = exportDirs();
            const auto out = scratch.dir / "nope" / progName;
            const auto exported = exportScript(scratch.dir / "s.pg", out, {});

            EXPECT_EQ(exported.code, 1) << exported.out << exported.err;
            EXPECT_NE((exported.out + exported.err).find("does not exist"), std::string::npos) << exported.out << exported.err;
            EXPECT_FALSE(std::filesystem::exists(out));
            EXPECT_EQ(exportDirs(), before);
        }

        TEST(Export, CompilerRefuses)
        {
            // test_compiler does not build PgCompiler, which links the whole engine
            if (not std::filesystem::exists(std::filesystem::current_path() / "PgCompiler"))
                GTEST_SKIP() << "no PgCompiler beside the tests: make PgCompiler";

            Scratch scratch;

            write(scratch.dir / "s.pg", "print(1)\n");

            const auto run = process::run({(std::filesystem::current_path() / "PgCompiler").string(), "--export", (scratch.dir / progName).string(), (scratch.dir / "s.pg").string()}, {});

            EXPECT_EQ(run.code, 1) << run.out << run.err;
            EXPECT_NE((run.out + run.err).find("PgCompilerBootstrap"), std::string::npos) << run.out << run.err;
            EXPECT_FALSE(std::filesystem::exists(scratch.dir / progName));
        }

        TEST(Export, RefusesACompiledInput)
        {
            Scratch scratch;

            write(scratch.dir / "s.pg", "print(1)\n");

            const auto compiled = process::run({bootstrap().string(), "-c", "-o", (scratch.dir / "s.pgc").string(), (scratch.dir / "s.pg").string()}, {});
            ASSERT_EQ(compiled.code, 0) << compiled.out << compiled.err;

            const auto exported = exportScript(scratch.dir / "s.pgc", scratch.dir / progName, {});
            const auto text = withoutBanner(exported.out + exported.err);

            EXPECT_EQ(exported.code, 1) << text;
            EXPECT_NE(text.find(".pg"), std::string::npos) << text;
            EXPECT_EQ(std::count(text.begin(), text.end(), '\n'), 1) << text;
            EXPECT_EQ(withoutLogs(text).find("1\n"), std::string::npos) << text; // it did not run
            EXPECT_FALSE(std::filesystem::exists(scratch.dir / progName));
        }

        TEST(Export, RefusesNoScript)
        {
            if (not std::filesystem::exists(std::filesystem::current_path() / "PgCompiler"))
                GTEST_SKIP() << "no PgCompiler beside the tests: make PgCompiler";

            Scratch scratch;

            for (const char* cli : {"PgCompilerBootstrap", "PgCompiler"})
            {
                // An empty stdin: a REPL would end with "Goodbye!"
                const auto run = process::run({(std::filesystem::current_path() / cli).string(), "--export", (scratch.dir / progName).string()}, {});
                const auto text = run.out + run.err;

                EXPECT_EQ(run.code, 1) << cli << ": " << text;
                EXPECT_EQ(text.find("REPL"), std::string::npos) << cli << ": " << text;
                EXPECT_FALSE(std::filesystem::exists(scratch.dir / progName));
            }
        }

        TEST(Export, NoTempDirIsReported)
        {
            Scratch scratch;

            write(scratch.dir / "s.pg", "print(1)\n");

            // Windows finds its temp folder in TMP, then TEMP
            const auto noTmp = (scratch.dir / "no_tmp").string();
            const auto exported = exportScript(scratch.dir / "s.pg", scratch.dir / progName, {}, {{"TMPDIR", noTmp}, {"TMP", noTmp}, {"TEMP", noTmp}});

            EXPECT_EQ(exported.code, 1) << exported.out << exported.err;
            EXPECT_NE((exported.out + exported.err).find("temporary"), std::string::npos) << exported.out << exported.err;
            EXPECT_FALSE(std::filesystem::exists(scratch.dir / progName));
        }

        TEST(Export, FailedCopyKeepsTheEarlierOutput)
        {
#ifdef _WIN32
            GTEST_SKIP() << "a folder's write permission cannot be taken away through std::filesystem on Windows";
#else
            if (geteuid() == 0)
                GTEST_SKIP() << "root writes anywhere";
#endif

            Scratch scratch;
            const auto script = scratch.dir / "s.pg";
            const auto outDir = scratch.dir / "out";
            const auto out = outDir / progName;

            write(script, "print(1)\n");
            std::filesystem::create_directories(outDir);

            const auto first = exportScript(script, out, {});
            ASSERT_EQ(first.code, 0) << first.out << first.err;

            // The directory can't take a new file: the copy fails, the earlier program stays
            std::filesystem::permissions(outDir, std::filesystem::perms::owner_write, std::filesystem::perm_options::remove);

            write(script, "print(2)\n");
            const auto before = exportDirs();
            const auto second = exportScript(script, out, {});

            std::filesystem::permissions(outDir, std::filesystem::perms::owner_write, std::filesystem::perm_options::add);

            EXPECT_EQ(second.code, 1) << second.out << second.err;

            size_t entries = 0;

            for (const auto& entry : std::filesystem::directory_iterator(outDir))
            {
                ++entries;
                EXPECT_EQ(entry.path().filename(), progName);
            }

            EXPECT_EQ(entries, 1u);

            const auto run = runExe(out, {}, scratch.dir, {});

            EXPECT_EQ(run.out.rfind("1\n", 0), 0u) << run.out;

            for (const auto& dir : exportDirs())
                if (not before.count(dir))
                    std::filesystem::remove_all(dir);
        }

        TEST(Export, MissingScriptIsRefused)
        {
            Scratch scratch;

            const auto before = exportDirs();
            const auto exported = exportScript(scratch.dir / "missing.pg", scratch.dir / progName, {});
            const auto text = withoutBanner(exported.out + exported.err);

            EXPECT_EQ(exported.code, 1) << text;
            EXPECT_NE(text.find("cannot read " + (scratch.dir / "missing.pg").string()), std::string::npos) << text;
            EXPECT_EQ(std::count(text.begin(), text.end(), '\n'), 1) << text;
            EXPECT_FALSE(std::filesystem::exists(scratch.dir / progName));
            EXPECT_EQ(exportDirs(), before);
        }

        TEST(Export, EmptyScriptExports)
        {
            Scratch scratch;

            write(scratch.dir / "s.pg", "");

            const auto before = exportDirs();
            const auto exported = exportScript(scratch.dir / "s.pg", scratch.dir / progName, {});
            ASSERT_EQ(exported.code, 0) << exported.out << exported.err;
            EXPECT_EQ(exportDirs(), before);

            const auto run = runExe(scratch.dir / progName, {}, scratch.dir, {});

            EXPECT_EQ(run.code, 0) << run.out << run.err;
            EXPECT_EQ(withoutLogs(run.out).find_first_not_of("\n"), std::string::npos) << run.out;
        }

        TEST(Export, ModuleFromBytecodeIsNamed)
        {
            Scratch scratch;
            const auto sub = scratch.dir / "sub";

            write(sub / "lib.pg", "native fun inc(x: int): int\n{\n    return x + 1\n}\n");
            write(sub / "main.pg", "import \"lib\"\nprint(inc(41))\n");

            const auto compiled = process::run({bootstrap().string(), "-c", "-o", (sub / "lib.pgc").string(), (sub / "lib.pg").string()}, {});
            ASSERT_EQ(compiled.code, 0) << compiled.out << compiled.err;
            ASSERT_TRUE(std::filesystem::exists(sub / "lib.pgc"));

            const auto exported = exportScript(sub / "main.pg", scratch.dir / progName, {});
            ASSERT_EQ(exported.code, 0) << exported.out << exported.err;

            const std::string out = exported.out + exported.err;
            const auto warning = out.find("module 'lib' was loaded from " + (sub / "lib.pgc").string() + ": its native funs stay interpreted (delete the .pgc to compile them)");

            ASSERT_NE(warning, std::string::npos) << out;
            EXPECT_GT(warning, out.find("Exported"));

            const auto run = runExe(scratch.dir / progName, {}, scratch.dir, {});

            EXPECT_EQ(run.code, 0) << run.out << run.err;
            EXPECT_EQ(withoutLogs(run.out).rfind("42\n", 0), 0u) << run.out;
        }

        TEST(Export, InterpretedNativeInAModuleNamesItsFile)
        {
            Scratch scratch;

            write(scratch.dir / "lib.pg", "native fun g(x: int): int\n{\n    import \"math\"\n    return x + 1\n}\n");
            write(scratch.dir / "main.pg", "import \"lib\"\nprint(g(1))\n");

            const auto exported = exportScript(scratch.dir / "main.pg", scratch.dir / progName, {});
            ASSERT_EQ(exported.code, 0) << exported.out << exported.err;

            const std::string out = exported.out + exported.err;
            const auto warning = out.find("native fun 'g' stays interpreted (");
            ASSERT_NE(warning, std::string::npos) << out;

            const std::string line = out.substr(warning, out.find('\n', warning) - warning);

            EXPECT_NE(line.find((scratch.dir / "lib.pg").string() + ":"), std::string::npos) << line;
            EXPECT_EQ(line.find("main.pg"), std::string::npos) << line;
        }

        TEST(Export, NeedsAnOutputFile)
        {
            Scratch scratch;

            write(scratch.dir / "s.pg", "print(12345)\n");

            const std::vector<std::vector<std::string>> argvs = {
                {bootstrap().string(), (scratch.dir / "s.pg").string(), "--export"},
                {bootstrap().string(), "--export"}};

            for (const auto& argv : argvs)
            {
                // An empty stdin: a REPL would end with "Goodbye!"
                const auto run = process::run(argv, {});
                const auto text = withoutBanner(run.out + run.err);

                EXPECT_EQ(run.code, 1) << text;
                EXPECT_NE(text.find("--export needs an output file"), std::string::npos) << text;
                EXPECT_EQ(std::count(text.begin(), text.end(), '\n'), 1) << text;
                EXPECT_EQ(text.find("12345"), std::string::npos) << text;
                EXPECT_EQ(text.find("REPL"), std::string::npos) << text;
            }
        }

        TEST(Export, OutputIsTheScript)
        {
            Scratch scratch;
            const std::string source = "print(1)\n";

            write(scratch.dir / "s.pg", source);

            const auto before = exportDirs();
            const auto exported = exportScript(scratch.dir / "s.pg", scratch.dir / "." / "s.pg", {});
            const auto text = withoutBanner(exported.out + exported.err);

            EXPECT_EQ(exported.code, 1) << text;
            EXPECT_EQ(std::count(text.begin(), text.end(), '\n'), 1) << text;
            EXPECT_EQ(exportDirs(), before);

            std::ifstream in(scratch.dir / "s.pg");
            const std::string kept((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

            EXPECT_EQ(kept, source);
        }

        TEST(Export, TempKeepsTheIntermediates)
        {
            Scratch scratch;
            const auto temp = scratch.dir / "build" / "steps";

            write(scratch.dir / "s.pg", "native fun twice(x: int): int\n{\n    return x * 2\n}\nprint(twice(21))\n");

            const auto before = exportDirs();
            const auto exported = exportScript(scratch.dir / "s.pg", scratch.dir / progName, {"--temp", temp.string()});
            const auto text = exported.out + exported.err;

            ASSERT_EQ(exported.code, 0) << text;
            EXPECT_EQ(exportDirs(), before);
            EXPECT_NE(text.find("The intermediate files are in " + temp.string()), std::string::npos) << text;

            for (const char* name : {"program.pgc", "natives.sz", "natives.cpp", "payload.cpp", "payload.o", "natives.o", linkedName})
                EXPECT_TRUE(std::filesystem::exists(temp / name)) << name;

            std::ifstream in(temp / "natives.cpp");
            const std::string natives((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

            EXPECT_NE(natives.find("twice"), std::string::npos) << natives;

            // The kept .pgc is the program: the CLI runs it
            const auto run = runCli(temp / "program.pgc", {});

            EXPECT_NE(withoutLogs(run.out).find("42\n"), std::string::npos) << run.out << run.err;
        }

        TEST(Export, TempIsReusedWithoutItsOldFiles)
        {
            Scratch scratch;
            const auto temp = scratch.dir / "steps";

            write(scratch.dir / "a.pg", "native fun twice(x: int): int\n{\n    return x * 2\n}\nprint(twice(21))\n");
            write(scratch.dir / "b.pg", "print(7)\n");

            const auto first = exportScript(scratch.dir / "a.pg", scratch.dir / progName, {"--temp", temp.string()});
            ASSERT_EQ(first.code, 0) << first.out << first.err;
            ASSERT_TRUE(std::filesystem::exists(temp / "natives.cpp"));

            const auto second = exportScript(scratch.dir / "b.pg", scratch.dir / progName, {"--temp", temp.string()});
            ASSERT_EQ(second.code, 0) << second.out << second.err;

            // b has no native: the natives a left are gone, not built into b
            EXPECT_FALSE(std::filesystem::exists(temp / "natives.cpp"));
            EXPECT_FALSE(std::filesystem::exists(temp / "natives.o"));

            const auto run = runExe(scratch.dir / progName, {}, scratch.dir, {});

            EXPECT_EQ(run.out.rfind("7\n", 0), 0u) << run.out << run.err;
            EXPECT_EQ(run.out.find("42"), std::string::npos) << run.out << run.err;
        }

        TEST(Export, TempRefusesADirectoryWithOtherFiles)
        {
            Scratch scratch;
            const auto temp = scratch.dir / "mine";

            write(scratch.dir / "s.pg", "print(1)\n");
            write(temp / "program", "not an export's\n");

            const auto exported = exportScript(scratch.dir / "s.pg", scratch.dir / progName, {"--temp", temp.string()});
            const auto text = withoutBanner(exported.out + exported.err);

            EXPECT_EQ(exported.code, 1) << text;
            EXPECT_NE(text.find("has other files in it"), std::string::npos) << text;
            EXPECT_EQ(std::count(text.begin(), text.end(), '\n'), 1) << text;
            EXPECT_FALSE(std::filesystem::exists(scratch.dir / progName));

            std::ifstream in(temp / "program");
            const std::string kept((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

            EXPECT_EQ(kept, "not an export's\n");
        }

        TEST(Export, TempKeptOnAFailedCompile)
        {
            Scratch scratch;
            const auto temp = scratch.dir / "steps";

            write(scratch.dir / "s.pg", "print(1)\n");

            const auto before = exportDirs();
            const auto exported = exportScript(scratch.dir / "s.pg", scratch.dir / progName, {"--temp", temp.string()}, {{"PG_EXPORT_CXX", "/bin/false"}});

            EXPECT_EQ(exported.code, 1) << exported.out << exported.err;
            EXPECT_NE((exported.out + exported.err).find(temp.string()), std::string::npos) << exported.out << exported.err;
            EXPECT_TRUE(std::filesystem::exists(temp / "payload.cpp"));
            EXPECT_EQ(exportDirs(), before);
        }

        TEST(Export, TempAndVerboseNeedAnExport)
        {
            Scratch scratch;

            write(scratch.dir / "s.pg", "print(12345)\n");

            const std::vector<std::vector<std::string>> argvs = {
                {bootstrap().string(), "--temp", (scratch.dir / "t").string(), (scratch.dir / "s.pg").string()},
                {bootstrap().string(), "--verbose", (scratch.dir / "s.pg").string()},
                {bootstrap().string(), "--verbose"},
                {bootstrap().string(), "--export", (scratch.dir / progName).string(), (scratch.dir / "s.pg").string(), "--temp"}};

            for (const auto& argv : argvs)
            {
                const auto run = process::run(argv, {});
                const auto text = withoutBanner(run.out + run.err);

                EXPECT_EQ(run.code, 1) << text;
                EXPECT_NE(text.find("--temp"), std::string::npos) << text;
                EXPECT_EQ(std::count(text.begin(), text.end(), '\n'), 1) << text;
                EXPECT_EQ(text.find("12345"), std::string::npos) << text;
                EXPECT_FALSE(std::filesystem::exists(scratch.dir / "t"));
                EXPECT_FALSE(std::filesystem::exists(scratch.dir / progName));
            }
        }

        TEST(Export, VerboseListsTheSteps)
        {
            Scratch scratch;

            write(scratch.dir / "s.pg", "native fun twice(x: int): int\n{\n    return x * 2\n}\nprint(twice(21))\n");

            const auto exported = exportScript(scratch.dir / "s.pg", scratch.dir / progName, {"--verbose"});
            const auto text = exported.out + exported.err;

            ASSERT_EQ(exported.code, 0) << text;

            // In the order they ran, each before the next
            const std::vector<std::string> steps = {
                "export: read ", "export: compiled at O3 into ", "program.pgc, ", "export: wrote the typed natives into ", "C++ for twice",
                "export: wrote ", "payload.cpp, embedding the ", "export: generated the natives' C++ into ", "gen_natives.pg",
                "export: compiled payload.cpp into ", "export: compiled natives.cpp into ", "export: the engine libraries are newer than the ",
                "export: linked ", "export: copied it to " + (scratch.dir / progName).string(), "Exported "};

            size_t at = 0;

            for (const auto& step : steps)
            {
                const auto found = text.find(step, at);

                ASSERT_NE(found, std::string::npos) << "'" << step << "' after " << at << " in:\n" << text;
                at = found + step.size();
            }

            // Without --verbose, none of it
            const auto quiet = exportScript(scratch.dir / "s.pg", scratch.dir / progName, {});

            EXPECT_EQ((quiet.out + quiet.err).find("export: "), std::string::npos) << quiet.out;
        }

        TEST(ExportCommandText, QuotesWhatAShellWouldSplit)
        {
            EXPECT_EQ(exporter::commandText({"c++", "-O3", "a b.cpp", "it's", ""}), "c++ -O3 'a b.cpp' 'it'\\''s' ''");
        }

        // The stale check on a tree of its own: exe, libs and headers with the times set
        TEST(ExportStale, ComparesTheTimes)
        {
#ifdef _WIN32
            GTEST_SKIP() << "it sets a file's time, which std::filesystem cannot do on Windows (MinGW)";
#endif

            Scratch scratch;
            const auto exe = scratch.dir / "PgCompilerBootstrap";
            const auto libA = scratch.dir / "libA.a";
            const auto libB = scratch.dir / "libB.a";
            const auto header = scratch.dir / "Engine" / "Compiler" / "vm.h";
            const auto inc = scratch.dir / "Engine" / "Compiler" / "generated" / "ops.inc";
            const auto hpp = scratch.dir / "Engine" / "Helpers" / "x.hpp";
            const std::vector<std::filesystem::path> headers = {header, inc, hpp};

            for (const auto& path : {exe, libA, libB, header, inc, hpp})
                write(path, "x");

            const auto base = std::filesystem::file_time_type::clock::now() - std::chrono::hours(10);
            const auto at = [&base](int hours) { return base + std::chrono::hours(hours); };

            // Headers, then libraries, then the executable: current
            auto reset = [&]() {
                for (const auto& path : headers)
                    std::filesystem::last_write_time(path, at(0));

                std::filesystem::last_write_time(libA, at(1));
                std::filesystem::last_write_time(libB, at(2));
                std::filesystem::last_write_time(exe, at(3));
            };

            const std::string stale = "the engine changed since PgCompilerBootstrap was built: run make PgCompilerBootstrap";

            reset();
            EXPECT_EQ(exporter::staleReason(exe, {libA, libB}, headers), "");
            EXPECT_EQ(exporter::staleReason(exe, {libA, libB}, {}), "");

            // A library rebuilt, the executable not relinked
            std::filesystem::last_write_time(libA, at(4));
            EXPECT_EQ(exporter::staleReason(exe, {libA, libB}, {}), stale);

            // A header newer than the newest library, each one listed
            for (const auto& path : headers)
            {
                reset();
                std::filesystem::last_write_time(path, at(2) + std::chrono::minutes(1));
                EXPECT_EQ(exporter::staleReason(exe, {libA, libB}, headers), stale) << path;
            }

            // Between the two libraries: older than the newest, current
            reset();
            std::filesystem::last_write_time(header, at(1) + std::chrono::minutes(1));
            EXPECT_EQ(exporter::staleReason(exe, {libA, libB}, headers), "");

            // A library missing: nothing to link against
            reset();
            EXPECT_EQ(exporter::staleReason(exe, {libA, scratch.dir / "gone.a"}, headers), stale);
        }

        // Only the headers the export's compile read count: an unrelated one, newer, does not
        TEST(ExportStale, OnlyTheListedHeaders)
        {
#ifdef _WIN32
            GTEST_SKIP() << "it sets a file's time, which std::filesystem cannot do on Windows (MinGW)";
#endif

            Scratch scratch;
            const auto exe = scratch.dir / "PgCompilerBootstrap";
            const auto lib = scratch.dir / "lib.a";
            const auto read = scratch.dir / "Engine" / "ECS" / "entitysystem.h";
            const auto unrelated = scratch.dir / "Engine" / "UI" / "button.h";

            for (const auto& path : {exe, lib, read, unrelated})
                write(path, "x");

            const auto base = std::filesystem::file_time_type::clock::now() - std::chrono::hours(10);

            std::filesystem::last_write_time(read, base);
            std::filesystem::last_write_time(lib, base + std::chrono::hours(1));
            std::filesystem::last_write_time(exe, base + std::chrono::hours(2));
            std::filesystem::last_write_time(unrelated, base + std::chrono::hours(3));

            EXPECT_EQ(exporter::staleReason(exe, {lib}, {read}), "");

            std::filesystem::last_write_time(read, base + std::chrono::hours(3));

            EXPECT_EQ(exporter::staleReason(exe, {lib}, {read}), "the engine changed since PgCompilerBootstrap was built: run make PgCompilerBootstrap");
        }

        // A make rule as gcc -MMD writes it: the object, the source, then the headers; continued lines,
        // escaped spaces
        TEST(ExportStale, ReadsADepfile)
        {
            const auto headers = exporter::depfileHeaders(
                "/tmp/pg_export_1_0/payload.o: /tmp/pg_export_1_0/payload.cpp \\\n"
                " /src/Engine/Helpers/scripthost.h /src/Engine/Compiler/vm.h \\\n"
                " /src/Engine/with\\ space.h\n"
                "\n"
                "/src/Engine/Helpers/scripthost.h:\n");

            const std::vector<std::filesystem::path> expected = {"/src/Engine/Helpers/scripthost.h", "/src/Engine/Compiler/vm.h", "/src/Engine/with space.h"};

            EXPECT_EQ(headers, expected);
        }

        // As MinGW's g++ writes it: CRLF lines, a drive's colon in every path
        TEST(ExportStale, ReadsACrlfDepfile)
        {
            const auto headers = exporter::depfileHeaders(
                "C:\\Temp\\x\\program.o: \\\r\n"
                " C:\\Temp\\x\\program.cpp \\\r\n"
                " X:/src/Engine/ECS/entitysystem.h \\\r\n"
                " X:/src/Engine/Compiler/vm.h\r\n"
                "\r\n"
                "X:/src/Engine/ECS/entitysystem.h:\r\n");

            const std::vector<std::filesystem::path> expected = {"X:/src/Engine/ECS/entitysystem.h", "X:/src/Engine/Compiler/vm.h"};

            EXPECT_EQ(headers, expected);
        }

        // A header the compile read, newer than the libraries: refused before the link, nothing written
        TEST(Export, StaleHeaderInTheCompileRefuses)
        {
#ifdef _WIN32
            GTEST_SKIP() << "the fake compiler is a shell script";
#endif

            Scratch scratch;
            const auto fresh = scratch.dir / "fresh.h";
            const auto compiler = scratch.dir / "fakecxx";

            write(scratch.dir / "s.pg", "print(1)\n");
            write(fresh, "// newer than every library\n");

            // Compiles nothing: writes the object and a depfile naming fresh.h
            write(compiler,
                "#!/bin/sh\n"
                "dep=\"\"; obj=\"\"\n"
                "while [ $# -gt 0 ]; do case \"$1\" in -MF) dep=\"$2\"; shift;; -o) obj=\"$2\"; shift;; esac; shift; done\n"
                "if [ -n \"$dep\" ]; then printf '%s: x.cpp %s\\n' \"$obj\" \"" + fresh.string() + "\" > \"$dep\"; fi\n"
                ": > \"$obj\"\n");
            std::filesystem::permissions(compiler, std::filesystem::perms::owner_exec, std::filesystem::perm_options::add);

            const auto before = exportDirs();
            const auto exported = exportScript(scratch.dir / "s.pg", scratch.dir / progName, {}, {{"PG_EXPORT_CXX", compiler.string()}});
            const auto text = exported.out + exported.err;

            EXPECT_EQ(exported.code, 1) << text;
            EXPECT_NE(text.find("the engine changed since PgCompilerBootstrap was built: run make PgCompilerBootstrap"), std::string::npos) << text;
            EXPECT_FALSE(std::filesystem::exists(scratch.dir / progName));
            EXPECT_EQ(exportDirs(), before);
        }

        // PgExportCore, the parts both exporters share

        TEST(ExportCore, InstallFolderReplacesAnEarlierExport)
        {
            Scratch scratch;
            const auto built = scratch.dir / "built";
            const auto out = scratch.dir / "out";

            write(out / "a.txt", "old");
            write(built / "b.txt", "new");

            EXPECT_EQ(exporter::installFolder(built, out), "");

            EXPECT_FALSE(std::filesystem::exists(out / "a.txt"));
            EXPECT_TRUE(std::filesystem::exists(out / "b.txt"));
            EXPECT_FALSE(std::filesystem::exists(scratch.dir / "out.pg_export_tmp"));
            EXPECT_FALSE(std::filesystem::exists(scratch.dir / "out.pg_export_old"));
        }

        TEST(ExportCore, InstallFolderIntoANewPath)
        {
            Scratch scratch;
            const auto built = scratch.dir / "built";
            const auto out = scratch.dir / "out";

            write(built / "b.txt", "new");
            write(built / "sub" / "c.txt", "deep");

            EXPECT_EQ(exporter::installFolder(built, out), "");

            EXPECT_TRUE(std::filesystem::exists(out / "b.txt"));
            EXPECT_TRUE(std::filesystem::exists(out / "sub" / "c.txt"));
        }

        TEST(ExportCore, ReusableDirRefusalNamesItsFlag)
        {
            Scratch scratch;
            const auto dir = scratch.dir / "page";

            write(dir / "x.txt", "someone's");

            const auto refusal = exporter::reusableDirRefusal(dir, ".columba_web", "--export-web");

            EXPECT_EQ(refusal.rfind("--export-web " + dir.string() + " has other files in it", 0), 0u) << refusal;

            // Its marker makes it an earlier export's: taken
            write(dir / ".columba_web", "");
            EXPECT_EQ(exporter::reusableDirRefusal(dir, ".columba_web", "--export-web"), "");
        }

        TEST(ExportCore, StaleReasonGivesItsMessage)
        {
#ifdef _WIN32
            GTEST_SKIP() << "it sets a file's time, which std::filesystem cannot do on Windows (MinGW)";
#endif

            Scratch scratch;
            const auto exe = scratch.dir / "libRunner.a";
            const auto lib = scratch.dir / "libEngine.a";

            write(exe, "x");
            write(lib, "x");

            const auto base = std::filesystem::file_time_type::clock::now() - std::chrono::hours(10);
            std::filesystem::last_write_time(exe, base);
            std::filesystem::last_write_time(lib, base + std::chrono::hours(1));

            EXPECT_EQ(exporter::staleReason(exe, {lib}, {}, "rebuild the web runner"), "rebuild the web runner");
        }
    }
}
