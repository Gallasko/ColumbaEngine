#include "stdafx.h"

#include "gtest/gtest.h"

#include "webexport.h"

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
                    dir = fs::temp_directory_path() / ("pg_webexport_" + std::string(info->name()) + "_" + std::to_string(getpid()));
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
                webexport::CompiledProgram compile() const
                {
                    const auto scripts = webexport::programScripts(program(), {}, {});
                    const auto stage = out() / "stage";

                    EXPECT_EQ(webexport::stageSources(program(), scripts, stage), "");

                    return webexport::compileScripts(stage, scripts, VmOptimizationLevel::O3, out());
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

            const std::vector<char>* fileNamed(const webexport::CompiledProgram& compiled, const std::string& name)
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

            for (const char* name : {"main.pg", "hooks/a.pg", "save/x.pg", "web/y.pg", "build/z.pg", "lib.pgc"})
                scratch.write(name, "var x = 1\n");

            const auto scripts = webexport::programScripts(scratch.program(), scratch.program() / "web", scratch.program() / "build");

            EXPECT_EQ(scripts, (std::vector<fs::path>{"hooks/a.pg", "main.pg"}));
        }

        TEST(StageSources, StageSourcesCopiesTheSourcesOnly)
        {
            Scratch scratch;

            for (const char* name : {"main.pg", "hooks/a.pg", "lib.pgc", "img.png"})
                scratch.write(name, "x");

            const auto scripts = webexport::programScripts(scratch.program(), {}, {});

            ASSERT_EQ(webexport::stageSources(scratch.program(), scripts, scratch.out() / "stage"), "");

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

            const auto scripts = webexport::programScripts(scratch.program(), {}, {});
            ASSERT_EQ(webexport::stageSources(scratch.program(), scripts, scratch.out() / "stage"), "");

            const auto staged = filesUnder(scratch.out() / "stage");
            const auto compiled = webexport::compileScripts(scratch.out() / "stage", scripts, VmOptimizationLevel::O3, scratch.out());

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
                toolchain.linkInputs = {(tree / "libColumbaWebRunner.a").string(), (tree / "libColumbaEngine.a").string()};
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

            const auto source = webexport::programSource(program);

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

            const auto out = scratch.program() / "web";
            const auto scripts = webexport::programScripts(scratch.program(), out, scratch.out());
            ASSERT_EQ(webexport::stageSources(scratch.program(), scripts, scratch.out() / "stage"), "");

            const auto compiled = webexport::compileScripts(scratch.out() / "stage", scripts, VmOptimizationLevel::O3, scratch.out());
            ASSERT_EQ(compiled.error, "");

            ASSERT_EQ(webexport::writeShippedProgram(scratch.program(), out, scratch.out(), compiled, scratch.out()), "");

            const auto shipped = filesUnder(scratch.out() / "program");

            EXPECT_EQ(shipped, (std::vector<std::string>{"hooks/a.pgc", "img.png", "lib.pgc", "main.pg.handlers/1_5.pgc", "main.pgc"}));

            // lib.pgc is the export's, not the folder's
            EXPECT_NE(readText(scratch.out() / "program" / "lib.pgc"), "an old one");
        }

        TEST(LinkCommand, LinkCommandPacksTheShippedFolder)
        {
            const auto toolchain = toolchainFor("/x/em", true);
            const auto command = webexport::linkCommand(toolchain, {"/t/program.o", "/t/natives.o"}, "/t/program", "/t/columba.js");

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
            const auto command = webexport::linkCommand(toolchainFor("/x/em", true), {"/t/program.o"}, "/tmp/a@b c/program", "/t/columba.js");

            EXPECT_EQ(preloads(command).back(), "/tmp/a@@b c/program@/program");
        }

        TEST(PageSource, PageSourceFillsThePlaceholders)
        {
            const std::string page = "<title>@TITLE@</title><script src=\"columba.js?v=@STAMP@\"></script><script>var needsThreads = @NEEDS_THREADS@;</script>";

            const auto threaded = webexport::pageSource(page, "Boids", "0123456789ab", true);
            const auto plain = webexport::pageSource(page, "Boids", "0123456789ab", false);

            EXPECT_EQ(threaded, "<title>Boids</title><script src=\"columba.js?v=0123456789ab\"></script><script>var needsThreads = true;</script>");
            EXPECT_NE(plain.find("needsThreads = false;"), std::string::npos);
            EXPECT_EQ(plain.find('@'), std::string::npos);

            // A title is text in the page, not markup
            EXPECT_NE(webexport::pageSource(page, "<b>&", "s", true).find("&lt;b&gt;&amp;"), std::string::npos);
        }

        // A web tree's libraries against the headers an export's compile read
        TEST(StaleEngine, StaleEngineIgnoresARunnerOlderThanItsEngine)
        {
            Scratch scratch;
            const auto runner = scratch.out() / "libColumbaWebRunner.a", engine = scratch.out() / "libColumbaEngine.a";
            const auto header = scratch.out() / "entitysystem.h";

            for (const auto& path : {runner, engine, header})
                std::ofstream(path) << "x";

            // The engine re-archived after the runner, whose objects did not change: current
            const auto base = fs::file_time_type::clock::now() - std::chrono::hours(10);
            fs::last_write_time(header, base);
            fs::last_write_time(runner, base + std::chrono::hours(1));
            fs::last_write_time(engine, base + std::chrono::hours(2));

            EXPECT_EQ(webexport::staleEngineReason({runner.string(), engine.string()}, {header}, "/x/em"), "");
        }

        TEST(StaleEngine, StaleEngineSeesANewerHeader)
        {
            Scratch scratch;
            const auto runner = scratch.out() / "libColumbaWebRunner.a", engine = scratch.out() / "libColumbaEngine.a";
            const auto header = scratch.out() / "entitysystem.h";

            for (const auto& path : {runner, engine, header})
                std::ofstream(path) << "x";

            // Edited after the runner was built, even if the engine was built since
            const auto base = fs::file_time_type::clock::now() - std::chrono::hours(10);
            fs::last_write_time(runner, base);
            fs::last_write_time(header, base + std::chrono::hours(1));
            fs::last_write_time(engine, base + std::chrono::hours(2));

            const std::string stale = "the engine changed since ColumbaWebRunner was built: run make ColumbaWebRunner in /x/em";

            EXPECT_EQ(webexport::staleEngineReason({runner.string(), engine.string()}, {header}, "/x/em"), stale);
            EXPECT_EQ(webexport::staleEngineReason({runner.string(), (scratch.out() / "gone.a").string()}, {}, "/x/em"), stale);
        }

        TEST(PageStamp, PageStampChangesWithAFile)
        {
            Scratch scratch;
            const auto js = scratch.out() / "columba.js", wasm = scratch.out() / "columba.wasm", data = scratch.out() / "columba.data";

            std::ofstream(js) << "js";
            std::ofstream(wasm) << "wasm";
            std::ofstream(data) << "data";

            const auto first = webexport::pageStamp(js, wasm, data);

            EXPECT_EQ(first.size(), 12u);
            EXPECT_EQ(webexport::pageStamp(js, wasm, data), first);

            std::ofstream(data) << "other data";
            EXPECT_NE(webexport::pageStamp(js, wasm, data), first);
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
            const int code = webexport::run(options, tree.string(), (scratch.dir / "em-nothreads").string());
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
            const int code = webexport::run(options, (scratch.dir / "em").string(), (scratch.dir / "em-nothreads").string());
            const auto text = testing::internal::GetCapturedStdout();

            EXPECT_EQ(code, 1);
            EXPECT_NE(text.find("--export-web " + page.string() + " has other files in it"), std::string::npos) << text;
            EXPECT_EQ(filesUnder(page), (std::vector<std::string>{"x.txt"}));
        }

        TEST(PageTemplate, PageTemplateHasThePlaceholders)
        {
            const auto page = readText(fs::path(PG_SOURCE_DIR) / "examples" / "Columba" / "web" / "index.html.in");

            ASSERT_FALSE(page.empty());

            for (const char* expected : {"@TITLE@", "@STAMP@", "@NEEDS_THREADS@", "crossOriginIsolated", "Cross-Origin-Embedder-Policy: require-corp",
                                         "--info", "failed to run"})
                EXPECT_NE(page.find(expected), std::string::npos) << expected;

            std::string lower = page;
            std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

            EXPECT_EQ(lower.find("chronicle"), std::string::npos);
        }
    }
}
