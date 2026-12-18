#include "stdafx.h"

#include "gtest/gtest.h"

#include "programexport.h"

#include "Compiler/chunk_serializer.h"
#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "ECS/functionhook.h"

#include "mocklogger.h"

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace pg
{
    namespace test
    {
        namespace
        {
            namespace fs = std::filesystem;

            // A folder of the test's own, removed when it ends: the program in program/, the export's files in out/
            struct Scratch
            {
                fs::path dir;

                Scratch()
                {
                    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
                    dir = fs::temp_directory_path() / ("pg_programexport_" + std::string(info->name()) + "_" + std::to_string(getpid()));
                    fs::remove_all(dir);
                    fs::create_directories(dir / "program");
                    fs::create_directories(dir / "out");
                }

                ~Scratch() { fs::remove_all(dir); }

                fs::path program() const { return dir / "program"; }
                fs::path out() const { return dir / "out"; }

                void write(const std::string& name, const std::string& text) const
                {
                    const auto path = program() / name;
                    fs::create_directories(path.parent_path());
                    std::ofstream(path, std::ios::binary) << text;
                }

                // The program listed, staged and compiled as an export does
                programexport::CompiledProgram compile() const
                {
                    const auto scripts = programexport::programScripts(program(), {}, {});
                    const auto stage = out() / "stage";

                    EXPECT_EQ(programexport::stageSources(program(), scripts, stage), "");

                    return programexport::compileScripts(stage, scripts, VmOptimizationLevel::O3, out());
                }
            };

            std::string readText(const fs::path& path)
            {
                std::ifstream in(path, std::ios::binary);
                return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            }

            size_t count(const std::string& text, const std::string& what)
            {
                size_t n = 0;

                for (auto at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size()))
                    ++n;

                return n;
            }

            // Every file under a folder, relative, sorted
            std::vector<std::string> filesUnder(const fs::path& folder)
            {
                std::vector<std::string> files;

                for (const auto& entry : fs::recursive_directory_iterator(folder))
                    if (entry.is_regular_file())
                        files.push_back(fs::relative(entry.path(), folder).generic_string());

                std::sort(files.begin(), files.end());
                return files;
            }

            const std::vector<char>* fileNamed(const programexport::CompiledProgram& compiled, const std::string& name)
            {
                for (const auto& [path, bytes] : compiled.files)
                    if (path == name)
                        return &bytes;

                return nullptr;
            }

            std::vector<std::string> pathsOf(const std::vector<std::pair<std::string, std::vector<char>>>& list)
            {
                std::vector<std::string> paths;

                for (const auto& entry : list)
                    paths.push_back(entry.first);

                std::sort(paths.begin(), paths.end());
                return paths;
            }

            const char* const nativeTwice = "native fun twice(x: int): int\n{\n    return x * 2\n}\n";
        }

        TEST(ProgramScripts, ProgramScriptsSkipsSaveOutAndTemp)
        {
            Scratch scratch;

            for (const char* name : {"main.pg", "hooks/a.pg", "save/x.pg", "web/y.pg", "build/z.pg", "lib.pgc", ".hidden/h.pg", "old/w.pg"})
                scratch.write(name, "var x = 1\n");

            // An export of another run, marked as one
            scratch.write("old/.columba_web", "");

            const auto scripts = programexport::programScripts(scratch.program(), scratch.program() / "web", scratch.program() / "build");

            EXPECT_EQ(scripts, (std::vector<fs::path>{"hooks/a.pg", "main.pg"}));
        }

        // A folder given with its trailing slash, or as ".", is that folder
        TEST(FolderPath, FolderPathDropsATrailingSlash)
        {
            const auto cwd = fs::current_path();

            EXPECT_EQ(programexport::folderPath("page/"), cwd / "page");
            EXPECT_EQ(programexport::folderPath("page/").filename(), "page");
            EXPECT_EQ(programexport::folderPath("."), cwd);
            EXPECT_EQ(programexport::folderPath("/a/b/../c/"), fs::absolute("/a/c").lexically_normal());   // X:\a\c on Windows
        }

        TEST(StageSources, StageSourcesCopiesTheSourcesOnly)
        {
            Scratch scratch;

            for (const char* name : {"main.pg", "hooks/a.pg", "lib.pgc", "img.png"})
                scratch.write(name, "x");

            const auto scripts = programexport::programScripts(scratch.program(), {}, {});

            ASSERT_EQ(programexport::stageSources(scratch.program(), scripts, scratch.out() / "stage"), "");

            EXPECT_EQ(filesUnder(scratch.out() / "stage"), (std::vector<std::string>{"hooks/a.pg", "main.pg"}));
        }

        TEST(CompileScripts, CompileScriptsCollectsNativesOfEveryFile)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("lib.pg", "native fun inLib(x: int): int\n{\n    return x + 1\n}\n");
            scratch.write("main.pg", std::string("import \"lib\"\n") + nativeTwice + "print(twice(inLib(1)))\n");
            scratch.write("hooks/h.pg", "import \"../lib\"\nnative fun inHook(x: int): int\n{\n    return x - 1\n}\nvar y = inHook(inLib(2))\n");

            const auto compiled = scratch.compile();

            ASSERT_EQ(compiled.error, "");

            std::set<std::string> names;

            for (const auto& outcome : compiled.outcomes)
            {
                EXPECT_TRUE(outcome.compiled()) << outcome.name << ": " << outcome.reason;
                names.insert(outcome.name);
            }

            EXPECT_EQ(names, (std::set<std::string>{"inLib", "twice", "inHook"}));

            const auto natives = readText(scratch.out() / "natives.sz");

            EXPECT_EQ(count(natives, "Native {"), 3u) << natives;
        }

        TEST(CompileScripts, CompileScriptsKnowsTheRunnersModules)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("main.pg", "import \"ecs\"\nimport \"renderer\"\nimport \"input\"\nimport \"window\"\nimport \"theme\"\n"
                                     "import \"ui\"\nimport \"texture\"\nimport \"log\"\nimport \"math\"\nimport \"file\"\nimport \"json\"\n"
                                     "var x = 1\n");

            EXPECT_EQ(scratch.compile().error, "");
        }

        TEST(CompileScripts, CompileScriptsRefusesOs)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("main.pg", "import \"os\"\nvar x = 1\n");

            EXPECT_EQ(scratch.compile().error, "main.pg: imports os, which a web page does not have");
        }

        TEST(CompileScripts, CompileScriptsStopsOnACompileError)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("main.pg", "var x = 1\n");
            scratch.write("hooks/bad.pg", "var x = \n");

            const auto error = scratch.compile().error;

            EXPECT_EQ(error.rfind("hooks/bad.pg: ", 0), 0u) << error;
        }

        TEST(CompileScripts, CompileScriptsIgnoresTheFoldersPgc)
        {
            MockLogger logger;
            Scratch scratch;

            // A lib.pgc of another lib, left by a desktop run: never read, never shipped
            scratch.write("lib.pg", "var stale = 1\n");
            {
                EntitySystem ecs;
                auto vm = std::make_unique<VM>();
                ecs.setupVm(*vm);
                ASSERT_EQ(vm->interpretFromFile((scratch.program() / "lib.pg").string(), true, (scratch.program() / "lib.pgc").string()), InterpretResult::OK);
            }
            const auto stale = readText(scratch.program() / "lib.pgc");

            scratch.write("lib.pg", "native fun inLib(x: int): int\n{\n    return x + 1\n}\n");
            scratch.write("main.pg", "import \"lib\"\nprint(inLib(1))\n");

            const auto compiled = scratch.compile();

            ASSERT_EQ(compiled.error, "");

            bool found = false;

            for (const auto& outcome : compiled.outcomes)
                found = found or (outcome.name == "inLib" and outcome.compiled());

            EXPECT_TRUE(found);

            const auto* lib = fileNamed(compiled, "lib.pgc");
            ASSERT_NE(lib, nullptr);
            EXPECT_NE(std::string(lib->begin(), lib->end()), stale);
        }

        TEST(CompileScripts, CompileScriptsMakesEveryPgc)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("lib.pg", "fun inLib(x) { return x + 1 }\n");
            scratch.write("main.pg", "import \"lib\"\nfun first(a) { return inLib(a) }\nvar r = first(1)\n");
            scratch.write("hooks/a.pg", "var y = 40 + 2\n");

            const auto compiled = scratch.compile();

            ASSERT_EQ(compiled.error, "");
            EXPECT_EQ(pathsOf(compiled.files), (std::vector<std::string>{"hooks/a.pgc", "lib.pgc", "main.pgc"}));

            // A hook's bytecode runs
            const auto* hook = fileNamed(compiled, "hooks/a.pgc");
            ASSERT_NE(hook, nullptr);

            EntitySystem ecs;
            auto vm = std::make_unique<VM>();
            ecs.setupVm(*vm);

            ASSERT_EQ(vm->interpretFromCachedBytecode(*hook, 0, "hooks/a.pg"), InterpretResult::OK);
            EXPECT_EQ(AS_INT(vm->findGlobal("y")), 42);

            // main.pgc keeps where its function is written: the path the page uses
            const auto* main = fileNamed(compiled, "main.pgc");
            ASSERT_NE(main, nullptr);

            std::istringstream in(std::string(main->begin(), main->end()), std::ios::binary);
            Chunk chunk;
            ASSERT_TRUE(ChunkSerializer::deserialize(chunk, in, vm.get()));

            bool sawFirst = false;

            for (const Value& value : chunk.constants)
                if (IS_FUNC(value) and vm->asFunction(value)->name == "first")
                {
                    sawFirst = true;
                    EXPECT_EQ(vm->asFunction(value)->sourceFile, "main.pg");
                }

            EXPECT_TRUE(sawFirst);
        }

        TEST(CompileScripts, CompileScriptsMakesHandlerPrograms)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("main.pg",
                "fun helper() { return 1 }\n"
                "fun hit() { var h = helper() }\n"
                "var handlers = []\n"
                "handlers.push(fun() { var z = helper() })\n"
                "handlers.push(hit)\n");

            const auto compiled = scratch.compile();

            ASSERT_EQ(compiled.error, "");

            FunctionHookRef hitRef, anonymousRef;
            hitRef.file = "main.pg";
            hitRef.line = 2;
            hitRef.column = 5;
            anonymousRef.file = "main.pg";
            anonymousRef.line = 4;
            anonymousRef.column = 15;

            EXPECT_EQ(pathsOf(compiled.handlers), (std::vector<std::string>{precompiledHandlerPath(hitRef), precompiledHandlerPath(anonymousRef)}));
        }

        TEST(CompileScripts, CompileScriptsSkipsARefusedHandler)
        {
            MockLogger logger;
            Scratch scratch;

            // The function uses a variable of the file: it cannot be a handler, and is no error of the export
            scratch.write("main.pg", "var count = 0\nvar handlers = []\nhandlers.push(fun() { count = count + 1 })\n");

            const auto compiled = scratch.compile();

            EXPECT_EQ(compiled.error, "");
            EXPECT_TRUE(compiled.handlers.empty());

            // Named for --verbose, with the reason
            ASSERT_EQ(compiled.skipped.size(), 1u);
            EXPECT_NE(compiled.skipped[0].find("uses 'count'"), std::string::npos) << compiled.skipped[0];
        }

        // A hook file giving a handler, its imports found from its own folder: the handler's program compiles as the file does
        TEST(CompileScripts, CompileScriptsMakesHandlersOfAHookFileWithASiblingImport)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("main.pg", "var x = 1\n");
            scratch.write("scripts/util.pg", "fun twice(a) { return a * 2 }\n");
            scratch.write("scripts/init.pg", "import \"util\"\nvar handlers = [fun() { var t = twice(2) }]\n");

            const auto compiled = scratch.compile();

            ASSERT_EQ(compiled.error, "");

            const auto paths = pathsOf(compiled.handlers);

            EXPECT_EQ(paths, (std::vector<std::string>{"scripts/init.pg.handlers/2_17.pgc"}));
        }

        TEST(CompileScripts, CompileScriptsKeepsTheNativesOfHandlerPrograms)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("main.pg",
                "native fun pulse(t: float): float\n{\n    return t * 2.0\n}\n"
                "var handlers = []\n"
                "handlers.push(fun() { var p = pulse(1.0) })\n"
                "var direct = pulse(0.5)\n");

            const auto compiled = scratch.compile();

            ASSERT_EQ(compiled.error, "");
            ASSERT_EQ(compiled.handlers.size(), 1u);

            const auto natives = readText(scratch.out() / "natives.sz");
            size_t pulses = 0;

            for (const auto& outcome : compiled.outcomes)
            {
                if (outcome.name != "pulse")
                    continue;

                ++pulses;
                ASSERT_TRUE(outcome.compiled()) << outcome.reason;
                EXPECT_NE(natives.find(outcome.hash), std::string::npos) << outcome.hash;
            }

            EXPECT_GE(pulses, 1u);
        }

        TEST(CompileScripts, CompileScriptsRefusesAnImportOutsideTheFolder)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("main.pg", "import \"../shared/lib\"\nvar x = 1\n");

            EXPECT_EQ(scratch.compile().error, "main.pg: imports ../shared/lib, outside the program's folder: a web page has only the folder");
        }

        TEST(CompileScripts, CompileScriptsNormalizesAModulesHandlerPath)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("lib.pg", "fun tick() { var t = 1 }\nvar handlers = [tick]\n");
            scratch.write("hooks/a.pg", "import \"../lib\"\nvar x = 1\n");
            scratch.write("main.pg", "var y = 2\n");

            const auto compiled = scratch.compile();

            ASSERT_EQ(compiled.error, "");

            const auto paths = pathsOf(compiled.handlers);

            ASSERT_FALSE(paths.empty());

            for (const auto& path : paths)
                EXPECT_EQ(path.rfind("lib.pg.handlers/", 0), 0u) << path;
        }

        TEST(CompileScripts, CompileScriptsWritesNothingInTheStageOrTheFolder)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("main.pg", std::string(nativeTwice) + "var handlers = [fun() { var a = twice(2) }]\n");
            scratch.write("hooks/a.pg", "var y = 1\n");

            const auto cwd = fs::current_path();
            const auto before = filesUnder(scratch.program());

            const auto scripts = programexport::programScripts(scratch.program(), {}, {});
            ASSERT_EQ(programexport::stageSources(scratch.program(), scripts, scratch.out() / "stage"), "");

            const auto staged = filesUnder(scratch.out() / "stage");
            const auto compiled = programexport::compileScripts(scratch.out() / "stage", scripts, VmOptimizationLevel::O3, scratch.out());

            EXPECT_EQ(compiled.error, "");
            EXPECT_EQ(filesUnder(scratch.program()), before);
            EXPECT_EQ(filesUnder(scratch.out() / "stage"), staged);
            EXPECT_EQ(fs::current_path(), cwd);
        }

        // One export: the program shipped, the commands, the page

        namespace
        {
            WebToolchain toolchainFor(const fs::path& tree, bool threads)
            {
                WebToolchain toolchain;
                toolchain.tree = tree.string();
                toolchain.compiler = "/emsdk/em++";
                toolchain.compileFlags = {"-O3", "-I/repo/src/Engine"};
                toolchain.linkInputs = {(tree / "libColumbaWebRunner.a").generic_string(), (tree / "libColumbaEngine.a").generic_string()};
                toolchain.linkFlags = {"-sFORCE_FILESYSTEM=1"};
                toolchain.engineFiles = {"/repo/shader@/engine/shader", "/repo/res/None.png@/engine/res/None.png"};
                toolchain.threads = threads;
                return toolchain;
            }

            // The argument after each "--preload-file"
            std::vector<std::string> preloads(const std::vector<std::string>& command)
            {
                std::vector<std::string> found;

                for (size_t i = 0; i + 1 < command.size(); ++i)
                    if (command[i] == "--preload-file")
                        found.push_back(command[i + 1]);

                return found;
            }

            // A record as CMake writes it, in a tree of the test's own
            void writeRecord(const fs::path& tree, bool threads)
            {
                fs::create_directories(tree / "export");
                std::ofstream(tree / "export" / "columba_web_toolchain.sz")
                    << "1.0.0\ntoolchain: WebToolchain {\n\ttree: __PGSA string {" << tree.string() << "},\n"
                    << "\tcompiler: __PGSA string {/emsdk/em++},\n\tcompileFlags: Vector {\n\t},\n"
                    << "\tlinkInputs: Vector {\n\t\t__PGSA string {" << (tree / "libColumbaWebRunner.a").string() << "}\n\t},\n"
                    << "\tlinkFlags: Vector {\n\t},\n\tengineFiles: Vector {\n\t},\n"
                    << "\tthreads: __PGSA bool {" << (threads ? "true" : "false") << "}\n}\n";
            }
        }

        TEST(ProgramSource, ProgramSourceDefinesTheProgram)
        {
            const WebProgram program = {"/program/main.pg", "", 3, 800, 600, "my \"game\""};

            const auto source = programexport::programSource(program);

            EXPECT_NE(source.find("#include \"webprogram.h\""), std::string::npos) << source;
            EXPECT_NE(source.find("pg::columbaWebProgram"), std::string::npos) << source;
            EXPECT_NE(source.find("\"/program/main.pg\""), std::string::npos) << source;
            EXPECT_NE(source.find("\"my \\\"game\\\"\""), std::string::npos) << source;
            EXPECT_NE(source.find("3, 800, 600"), std::string::npos) << source;
        }

        TEST(ShippedProgram, ShippedProgramHasNoSource)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("main.pg", "fun hit() { var h = 1 }\nvar handlers = [hit]\n");
            scratch.write("hooks/a.pg", "var y = 1\n");
            scratch.write("lib.pg", "var z = 1\n");
            scratch.write("lib.pgc", "an old one");
            scratch.write("img.png", "png");
            scratch.write("save/s.sz", "save");
            scratch.write("web/index.html", "an earlier export, inside the folder");

            // Never a page's: a hidden folder (a git repository), another export and its leftovers
            scratch.write(".git/config", "[core]");
            scratch.write(".env", "SECRET=1");
            scratch.write("web-nt/.columba_web", "");
            scratch.write("web-nt/index.html", "the other export");
            scratch.write("build/.columba_web_temp", "");
            scratch.write("build/natives.cpp", "a temp folder");
            scratch.write("web.pg_export_tmp/index.html", "an install that stopped");

            const auto out = scratch.program() / "web";
            const auto scripts = programexport::programScripts(scratch.program(), out, scratch.out());
            ASSERT_EQ(programexport::stageSources(scratch.program(), scripts, scratch.out() / "stage"), "");

            const auto compiled = programexport::compileScripts(scratch.out() / "stage", scripts, VmOptimizationLevel::O3, scratch.out());
            ASSERT_EQ(compiled.error, "");

            ASSERT_EQ(programexport::writeShippedProgram(scratch.program(), out, scratch.out(), compiled, scratch.out()), "");

            const auto shipped = filesUnder(scratch.out() / "program");

            EXPECT_EQ(shipped, (std::vector<std::string>{"hooks/a.pgc", "img.png", "lib.pgc", "main.pg.handlers/1_5.pgc", "main.pgc"}));

            // lib.pgc is the export's, not the folder's
            EXPECT_NE(readText(scratch.out() / "program" / "lib.pgc"), "an old one");
        }

        TEST(LinkCommand, LinkCommandPacksTheShippedFolder)
        {
            const auto toolchain = toolchainFor("/x/em", true);
            const auto command = programexport::linkCommand(toolchain, {"/t/program.o", "/t/natives.o"}, "/t/program", "/t/columba.js");

            EXPECT_EQ(command.front(), "/emsdk/em++");
            EXPECT_EQ(preloads(command), (std::vector<std::string>{"/repo/shader@/engine/shader", "/repo/res/None.png@/engine/res/None.png", "/t/program@/program"}));
            EXPECT_EQ(std::count(command.begin(), command.end(), "--exclude-file"), 0);

            for (const char* expected : {"/t/program.o", "/t/natives.o", "/x/em/libColumbaWebRunner.a", "/x/em/libColumbaEngine.a", "-sFORCE_FILESYSTEM=1"})
                EXPECT_NE(std::find(command.begin(), command.end(), expected), command.end()) << expected;

            ASSERT_GE(command.size(), 2u);
            EXPECT_EQ(command[command.size() - 2], "-o");
            EXPECT_EQ(command.back(), "/t/columba.js");
        }

        TEST(LinkCommand, LinkCommandEscapesAt)
        {
            const auto command = programexport::linkCommand(toolchainFor("/x/em", true), {"/t/program.o"}, "/tmp/a@b c/program", "/t/columba.js");

            EXPECT_EQ(preloads(command).back(), "/tmp/a@@b c/program@/program");
        }

        TEST(PageSource, PageSourceFillsThePlaceholders)
        {
            const std::string page = "<title>@TITLE@</title><script src=\"columba.js?v=@STAMP@\"></script><script>var needsThreads = @NEEDS_THREADS@;</script>";

            const auto threaded = programexport::pageSource(page, "Boids", "0123456789ab", true);
            const auto plain = programexport::pageSource(page, "Boids", "0123456789ab", false);

            EXPECT_EQ(threaded, "<title>Boids</title><script src=\"columba.js?v=0123456789ab\"></script><script>var needsThreads = true;</script>");
            EXPECT_NE(plain.find("needsThreads = false;"), std::string::npos);
            EXPECT_EQ(plain.find('@'), std::string::npos);

            // A title is text in the page, not markup
            EXPECT_NE(programexport::pageSource(page, "<b>&", "s", true).find("&lt;b&gt;&amp;"), std::string::npos);
        }

        // A web tree's build against the headers an export's compile read, and the columba that compiled the bytecode
        namespace
        {
            struct StaleTree
            {
                Scratch scratch;
                fs::path runner, engine, stamp, header, columba;
                fs::file_time_type base = fs::file_time_type::clock::now() - std::chrono::hours(10);

                StaleTree()
                {
                    runner = scratch.out() / "libColumbaWebRunner.a";
                    engine = scratch.out() / "libColumbaEngine.a";
                    stamp = scratch.out() / "export" / "columba_web_built.stamp";
                    header = scratch.out() / "entitysystem.h";
                    columba = scratch.out() / "columba";

                    fs::create_directories(stamp.parent_path());

                    for (const auto& path : {runner, engine, stamp, header, columba})
                        std::ofstream(path) << "x";
                }

                void at(const fs::path& path, int hours) { fs::last_write_time(path, base + std::chrono::hours(hours)); }

                std::string reason() const
                {
                    return programexport::staleEngineReason({runner.string(), engine.string()}, stamp, {header}, "/x/em", columba);
                }
            };
        }

        TEST(StaleEngine, StaleEngineTakesAHeaderOlderThanTheTreesLastBuild)
        {
#ifdef _WIN32
            GTEST_SKIP() << "it sets a file's time, which std::filesystem cannot do on Windows (MinGW)";
#endif

            StaleTree tree;

            // The runner's archive older than its engine's (not remade when its objects did not change): current
            tree.at(tree.header, 0);
            tree.at(tree.runner, 1);
            tree.at(tree.engine, 2);
            tree.at(tree.stamp, 3);
            tree.at(tree.columba, 4);

            EXPECT_EQ(tree.reason(), "");
        }

        TEST(StaleEngine, StaleEngineSeesAHeaderNewerThanTheTreesLastBuild)
        {
#ifdef _WIN32
            GTEST_SKIP() << "it sets a file's time, which std::filesystem cannot do on Windows (MinGW)";
#endif

            StaleTree tree;
            const std::string stale = "the engine changed since ColumbaWebRunner was built: run make ColumbaWebRunner in /x/em";

            // Edited after the tree's last build, its libraries untouched (a header only natives.cpp reads)
            tree.at(tree.runner, 0);
            tree.at(tree.engine, 0);
            tree.at(tree.stamp, 1);
            tree.at(tree.header, 2);
            tree.at(tree.columba, 3);

            EXPECT_EQ(tree.reason(), stale);

            // No stamp, or a library gone: built by nothing this export knows
            tree.at(tree.header, 0);
            fs::remove(tree.stamp);
            EXPECT_EQ(tree.reason(), stale);

            std::ofstream(tree.stamp) << "x";
            tree.at(tree.stamp, 1);
            fs::remove(tree.engine);
            EXPECT_EQ(tree.reason(), stale);
        }

        TEST(StaleEngine, StaleEngineSeesAHeaderNewerThanColumba)
        {
#ifdef _WIN32
            GTEST_SKIP() << "it sets a file's time, which std::filesystem cannot do on Windows (MinGW)";
#endif

            StaleTree tree;

            // The web tree built again after an edit, columba not: its bytecode is the old engine's
            tree.at(tree.columba, 0);
            tree.at(tree.header, 1);
            tree.at(tree.runner, 2);
            tree.at(tree.engine, 2);
            tree.at(tree.stamp, 3);

            EXPECT_EQ(tree.reason(), "the engine changed since columba was built: run make Columba");
        }

        TEST(PageStamp, PageStampChangesWithAFile)
        {
            Scratch scratch;
            const auto js = scratch.out() / "columba.js", wasm = scratch.out() / "columba.wasm", data = scratch.out() / "columba.data";

            std::ofstream(js) << "js";
            std::ofstream(wasm) << "wasm";
            std::ofstream(data) << "data";

            const auto first = programexport::pageStamp(js, wasm, data);

            EXPECT_EQ(first.size(), 12u);
            EXPECT_EQ(programexport::pageStamp(js, wasm, data), first);

            std::ofstream(data) << "other data";
            EXPECT_NE(programexport::pageStamp(js, wasm, data), first);
        }

        TEST(Run, RunRefusesAThreadsMismatch)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("main.pg", "var x = 1\n");

            // The tree meant for threads, configured without them
            const auto tree = scratch.dir / "em";
            writeRecord(tree, false);

            RunnerOptions options;
            options.script = (scratch.program() / "main.pg").string();
            options.exportWeb = (scratch.dir / "page").string();

            testing::internal::CaptureStdout();
            const int code = programexport::run(options, tree.string(), (scratch.dir / "em-nothreads").string());
            const auto text = testing::internal::GetCapturedStdout();

            EXPECT_EQ(code, 1);
            EXPECT_NE(text.find(tree.string()), std::string::npos) << text;
            EXPECT_NE(text.find("-DWEB_THREADS=ON"), std::string::npos) << text;
            EXPECT_FALSE(fs::exists(scratch.dir / "page"));
        }

        TEST(Run, RunRefusesAForeignOutFolder)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("main.pg", "var x = 1\n");

            const auto page = scratch.dir / "page";
            fs::create_directories(page);
            std::ofstream(page / "x.txt") << "someone's";

            RunnerOptions options;
            options.script = (scratch.program() / "main.pg").string();
            options.exportWeb = page.string();

            testing::internal::CaptureStdout();
            const int code = programexport::run(options, (scratch.dir / "em").string(), (scratch.dir / "em-nothreads").string());
            const auto text = testing::internal::GetCapturedStdout();

            EXPECT_EQ(code, 1);
            EXPECT_NE(text.find("--export-web " + page.string() + " has other files in it"), std::string::npos) << text;
            EXPECT_EQ(filesUnder(page), (std::vector<std::string>{"x.txt"}));
        }

        TEST(PageTemplate, PageTemplateHasThePlaceholders)
        {
            const auto page = readText(fs::path(PG_SOURCE_DIR) / "examples" / "Columba" / "web" / "index.html.in");

            ASSERT_FALSE(page.empty());

            for (const char* expected : {"@TITLE@", "@STAMP@", "@NEEDS_THREADS@", "@PROGRAM_PACK@", "crossOriginIsolated", "Cross-Origin-Embedder-Policy: require-corp",
                                         "--info", "failed to run"})
                EXPECT_NE(page.find(expected), std::string::npos) << expected;

            std::string lower = page;
            std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

            EXPECT_EQ(lower.find("chronicle"), std::string::npos);
        }

        // Two targets: what differs between a web page and a desktop folder

        TEST(Targets, TargetFactsOfEachTarget)
        {
            const auto web = programexport::factsOf(programexport::Target::Web);
            const auto desktop = programexport::factsOf(programexport::Target::Desktop);

            EXPECT_STREQ(web.record, "columba_web_toolchain.sz");
            EXPECT_STREQ(web.stamp, "columba_web_built.stamp");
            EXPECT_STREQ(web.runner, "ColumbaWebRunner");
            EXPECT_STREQ(web.marker, ".columba_web");
            EXPECT_STREQ(web.tempMarker, ".columba_web_temp");
            EXPECT_FALSE(web.allowsOs);

            EXPECT_STREQ(desktop.record, "columba_desktop_toolchain.sz");
            EXPECT_STREQ(desktop.stamp, "columba_desktop_built.stamp");
            EXPECT_STREQ(desktop.runner, "ColumbaDesktopRunner");
            EXPECT_STREQ(desktop.marker, ".columba_export");
            EXPECT_STREQ(desktop.tempMarker, ".columba_export_temp");
            EXPECT_TRUE(desktop.allowsOs);
        }

        TEST(CompileScripts, CompileScriptsAllowsOsForTheDesktop)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("main.pg", "import \"os\"\nvar x = 1\n");

            const auto scripts = programexport::programScripts(scratch.program(), {}, {});
            ASSERT_EQ(programexport::stageSources(scratch.program(), scripts, scratch.out() / "stage"), "");

            EXPECT_EQ(programexport::compileScripts(scratch.out() / "stage", scripts, VmOptimizationLevel::O3, scratch.out(), false).error,
                      "main.pg: imports os, which a web page does not have");
            EXPECT_EQ(programexport::compileScripts(scratch.out() / "stage", scripts, VmOptimizationLevel::O3, scratch.out(), true).error, "");
        }

        TEST(ProgramScripts, ProgramScriptsSkipsADesktopExport)
        {
            Scratch scratch;

            for (const char* name : {"main.pg", "build/.columba_export", "build/x.pg", "old/.columba_export_temp", "old/y.pg"})
                scratch.write(name, "var x = 1\n");

            EXPECT_EQ(programexport::programScripts(scratch.program(), {}, {}), (std::vector<fs::path>{"main.pg"}));
        }

        TEST(StaleEngine, StaleEngineNamesItsRunner)
        {
#ifdef _WIN32
            GTEST_SKIP() << "it sets a file's time, which std::filesystem cannot do on Windows (MinGW)";
#endif

            StaleTree tree;

            tree.at(tree.runner, 0);
            tree.at(tree.engine, 0);
            tree.at(tree.stamp, 1);
            tree.at(tree.header, 2);
            tree.at(tree.columba, 3);

            EXPECT_EQ(programexport::staleEngineReason({tree.runner.string(), tree.engine.string()}, tree.stamp, {tree.header}, "/release",
                                                       tree.columba, "ColumbaDesktopRunner"),
                      "the engine changed since ColumbaDesktopRunner was built: run make ColumbaDesktopRunner in /release");
        }

        TEST(Run, RunRefusesTheOtherTargetsFolder)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("main.pg", "var x = 1\n");

            // A web export given to --export
            const auto page = scratch.dir / "page";
            fs::create_directories(page);
            std::ofstream(page / ".columba_web") << "";
            std::ofstream(page / "index.html") << "a page";

            RunnerOptions desktop;
            desktop.script = (scratch.program() / "main.pg").string();
            desktop.exportDesktop = page.string();

            testing::internal::CaptureStdout();
            EXPECT_EQ(programexport::runDesktop(desktop, (scratch.dir / "release").string()), 1);
            auto text = testing::internal::GetCapturedStdout();

            EXPECT_NE(text.find("--export " + page.string() + " has other files in it"), std::string::npos) << text;
            EXPECT_EQ(filesUnder(page), (std::vector<std::string>{".columba_web", "index.html"}));

            // A desktop export given to --export-web
            const auto folder = scratch.dir / "game";
            fs::create_directories(folder);
            std::ofstream(folder / ".columba_export") << "";
            std::ofstream(folder / "x") << "a program";

            RunnerOptions web;
            web.script = (scratch.program() / "main.pg").string();
            web.exportWeb = folder.string();

            testing::internal::CaptureStdout();
            EXPECT_EQ(programexport::run(web, (scratch.dir / "em").string(), (scratch.dir / "em-nothreads").string()), 1);
            text = testing::internal::GetCapturedStdout();

            EXPECT_NE(text.find("--export-web " + folder.string() + " has other files in it"), std::string::npos) << text;
            EXPECT_EQ(filesUnder(folder), (std::vector<std::string>{".columba_export", "x"}));
        }

        // The desktop target's own pieces

        TEST(DesktopExport, ExecutableNameOfAnOddFolder)
        {
            // For a Windows target each name ends with .exe, whatever system columba runs on
            for (const bool windows : {false, true})
            {
                auto exe = [windows](const std::string& name) { return windows ? name + ".exe" : name; };

                EXPECT_EQ(programexport::executableName("boids-native", windows), exe("boids-native"));
                EXPECT_EQ(programexport::executableName("my game!", windows), exe("my-game-"));
                EXPECT_EQ(programexport::executableName(".hidden", windows), exe("hidden"));
                EXPECT_EQ(programexport::executableName("***", windows), exe("game"));
                EXPECT_EQ(programexport::executableName("", windows), exe("game"));

                // Never one of the folder's own entries
                EXPECT_EQ(programexport::executableName("program", windows), exe("program-game"));
                EXPECT_EQ(programexport::executableName("res", windows), exe("res-game"));
                EXPECT_EQ(programexport::executableName("shader", windows), exe("shader-game"));

                // A name in any script stays as it is written (UTF-8 is a file name on Linux)
                EXPECT_EQ(programexport::executableName("caf\xC3\xA9", windows), exe("caf\xC3\xA9"));
                EXPECT_EQ(programexport::executableName("\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0", windows),
                          exe("\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0"));
            }

            // Windows drops a name's trailing dots: never a name it would change. A Linux name keeps them
            EXPECT_EQ(programexport::executableName("game.", true), "game.exe");
            EXPECT_EQ(programexport::executableName("game.", false), "game.");
        }

        TEST(DesktopExport, DesktopLinkCommandLinksEverything)
        {
            WebToolchain toolchain;
            toolchain.compiler = "/usr/bin/c++";
            toolchain.linkInputs = {"/r/libColumbaDesktopRunner.a", "/r/libColumbaEngine.a", "/usr/lib/libz.a"};
            toolchain.linkFlags = {"-pthread", "-static-libstdc++"};

            const auto command = programexport::desktopLinkCommand(toolchain, {"/t/program.o", "/t/natives.o"}, "/t/game");

            EXPECT_EQ(command, (std::vector<std::string>{"/usr/bin/c++", "/t/program.o", "/t/natives.o", "/r/libColumbaDesktopRunner.a",
                                                         "/r/libColumbaEngine.a", "/usr/lib/libz.a", "-pthread", "-static-libstdc++",
                                                         "-o", "/t/game"}));
        }

        TEST(DesktopExport, GatherDesktopFolderLaysItOut)
        {
            Scratch scratch;

            // The engine's files: a folder and a file
            const auto engine = scratch.dir / "engine";
            fs::create_directories(engine / "res");
            std::ofstream(engine / "res" / "logManager.pg") << "print(1)";
            std::ofstream(engine / "None.png") << "png";

            WebToolchain toolchain;
            toolchain.engineFiles = {(engine / "res").string() + "@res", (engine / "None.png").string() + "@res/None.png"};

            const auto executable = scratch.out() / "linked";
            std::ofstream(executable) << "elf";

            const auto shipped = scratch.out() / "program";
            fs::create_directories(shipped);
            std::ofstream(shipped / "main.pgc") << "bytecode";

            // Windows sees an executable by its extension
            const std::string game = programexport::executableName("game", programexport::hostTarget() == "windows");

            ASSERT_EQ(programexport::gatherDesktopFolder(toolchain, executable, game, shipped, scratch.out()), "");

            const auto folder = scratch.out() / "folder";

            EXPECT_EQ(filesUnder(folder), (std::vector<std::string>{".columba_export", game, "program/main.pgc", "res/None.png", "res/logManager.pg"}));
            EXPECT_NE(fs::status(folder / game).permissions() & fs::perms::owner_exec, fs::perms::none);
        }

        TEST(DesktopExport, KeepSavesOfTheSameProgram)
        {
            Scratch scratch;
            const auto out = scratch.dir / "game";
            const auto folder = scratch.out() / "folder";

            fs::create_directories(out / "program" / "save");
            std::ofstream(out / "game") << "elf";
            std::ofstream(out / "program" / "save" / "systems.sz") << "progress";
            fs::create_directories(folder / "program");

            ASSERT_EQ(programexport::keepSaves(out, "game", folder), "");

            EXPECT_EQ(readText(folder / "program" / "save" / "systems.sz"), "progress");
        }

        TEST(DesktopExport, KeepSavesNotOfAnotherProgram)
        {
            Scratch scratch;
            const auto out = scratch.dir / "game";
            const auto folder = scratch.out() / "folder";

            fs::create_directories(out / "program" / "save");
            std::ofstream(out / "other") << "elf";
            std::ofstream(out / "program" / "save" / "systems.sz") << "someone else's";
            fs::create_directories(folder / "program");

            ASSERT_EQ(programexport::keepSaves(out, "game", folder), "");

            EXPECT_FALSE(fs::exists(folder / "program" / "save"));
        }

        TEST(DesktopExport, RunDesktopRefusesWithoutARecord)
        {
            MockLogger logger;
            Scratch scratch;

            scratch.write("main.pg", "var x = 1\n");

            const auto tree = scratch.dir / "release";
            fs::create_directories(tree);

            RunnerOptions options;
            options.script = (scratch.program() / "main.pg").string();
            options.exportDesktop = (scratch.dir / "game").string();

            testing::internal::CaptureStdout();
            EXPECT_EQ(programexport::runDesktop(options, tree.string()), 1);
            const auto text = testing::internal::GetCapturedStdout();

            EXPECT_NE(text.find("run make ColumbaDesktopRunner in " + tree.string()), std::string::npos) << text;
            EXPECT_FALSE(fs::exists(scratch.dir / "game"));
        }

        // This tree's record in a tree of the test's own whose last build is older than every header
        TEST(DesktopExport, RunDesktopRefusesAStaleTree)
        {
#ifdef _WIN32
            GTEST_SKIP() << "it sets a file's time, which std::filesystem cannot do on Windows (MinGW)";
#endif

            const fs::path record = fs::path(COLUMBA_DESKTOP_TREE) / "export" / "columba_desktop_toolchain.sz";

            if (not fs::exists(record))
                GTEST_SKIP() << "no " << record << ": make ColumbaDesktopRunner";

            MockLogger logger;
            Scratch scratch;

            scratch.write("main.pg", "var x = 1\n");

            const auto tree = scratch.dir / "release";
            fs::create_directories(tree / "export");
            fs::copy_file(record, tree / "export" / "columba_desktop_toolchain.sz");
            std::ofstream(tree / "export" / "columba_desktop_built.stamp") << "";
            fs::last_write_time(tree / "export" / "columba_desktop_built.stamp", fs::file_time_type::clock::now() - std::chrono::hours(24 * 365 * 20));

            RunnerOptions options;
            options.script = (scratch.program() / "main.pg").string();
            options.exportDesktop = (scratch.dir / "game").string();

            testing::internal::CaptureStdout();
            EXPECT_EQ(programexport::runDesktop(options, tree.string()), 1);
            const auto text = testing::internal::GetCapturedStdout();

            EXPECT_NE(text.find("the engine changed since ColumbaDesktopRunner was built: run make ColumbaDesktopRunner in " + tree.string()),
                      std::string::npos) << text;
            EXPECT_FALSE(fs::exists(scratch.dir / "game"));
        }
    }
}
