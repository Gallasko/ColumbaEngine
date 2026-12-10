#include "stdafx.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <queue>
#include <string>
#include <vector>

#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "Compiler/script_errors.h"
#include "Systems/coresystems.h"
#include "ECS/entitysystem.h"
#include "ECS/functionhook.h"
#include "ECS/scriptregistry.h"
#include "Interpreter/lexer.h"
#include "Interpreter/statement.h"

#include "mocklogger.h"

namespace pg
{
    namespace test
    {
        namespace
        {
            // Where a function starts, read while the script runs: the functions a run compiled go away with it
            struct Where
            {
                int line = -1;
                int column = -1;
            };

            void defineWhere(VM& vm, Where& where)
            {
                vm.defineGlobal("where", vm.createNativeFunction([&where](VM* vm, int argCount, Value* args) -> Value {
                    if (argCount == 1 and IS_CLOSURE(args[0]))
                    {
                        where.line = vm->asClosure(args[0])->function->sourceLine;
                        where.column = vm->asClosure(args[0])->function->sourceColumn;
                    }

                    return makeNoneValue();
                }));
            }

            std::queue<Token> tokensOf(const std::string& source)
            {
                Lexer lexer;
                lexer.readFromText(source);

                return lexer.getTokens();
            }
        }

        TEST(function_source_test, an_anonymous_function_knows_its_fun_token)
        {
            MockLogger logger;

            EntitySystem ecs;
            auto vm = std::make_unique<VM>();
            ecs.setupVm(*vm);

            Where where;
            defineWhere(*vm, where);

            ASSERT_EQ(vm->interpretFromText("var f = 0\nf = fun() {\n    return 1\n}\nwhere(f)\n"), InterpretResult::OK);

            EXPECT_EQ(where.line, 2);
            EXPECT_EQ(where.column, 5);
        }

        TEST(function_source_test, a_declared_function_knows_its_name_token)
        {
            MockLogger logger;

            EntitySystem ecs;
            auto vm = std::make_unique<VM>();
            ecs.setupVm(*vm);

            Where where;
            defineWhere(*vm, where);

            ASSERT_EQ(vm->interpretFromText("fun move() {\n}\nvar g = move\nwhere(g)\n"), InterpretResult::OK);

            EXPECT_EQ(where.line, 1);
            EXPECT_EQ(where.column, 5);
        }

        TEST(function_source_test, the_transform_sees_and_changes_the_program)
        {
            MockLogger logger;

            EntitySystem ecs;
            auto vm = std::make_unique<VM>();
            ecs.setupVm(*vm);

            // Keep only the last top-level statement
            vm->astTransform = [](std::queue<StatementPtr>& statements, std::string&) {
                while (statements.size() > 1)
                    statements.pop();

                return true;
            };

            ASSERT_EQ(vm->interpretFromText("var a = 1\nvar b = 2\n"), InterpretResult::OK);

            EXPECT_TRUE(IS_UNDEFINED(vm->findGlobal("a")));
            ASSERT_TRUE(IS_INT(vm->findGlobal("b")));
            EXPECT_EQ(AS_INT(vm->findGlobal("b")), 2);
        }

        TEST(function_source_test, bytecode_in_memory_runs)
        {
            MockLogger logger;

            EntitySystem ecs;
            auto compiler = std::make_unique<VM>();
            ecs.setupVm(*compiler);

            std::vector<char> bytes;
            ASSERT_TRUE(compiler->compileToBytecode(tokensOf("var c = 40 + 2\n"), bytes));
            EXPECT_FALSE(bytes.empty());

            auto runner = std::make_unique<VM>();
            ecs.setupVm(*runner);

            auto function = runner->prepareCachedFunction(bytes, "mem");
            ASSERT_NE(function, nullptr);
            ASSERT_EQ(runner->runPreparedFunction(function, 0, "mem"), InterpretResult::OK);

            ASSERT_TRUE(IS_INT(runner->findGlobal("c")));
            EXPECT_EQ(AS_INT(runner->findGlobal("c")), 42);
        }

        namespace
        {
            namespace fs = std::filesystem;

            // A temp folder holding one program
            struct HookFixture
            {
                EntitySystem ecs;
                std::unique_ptr<VM> vm = std::make_unique<VM>();
                fs::path folder;

                // What capture(f) saw, in call order: read while the script runs, as a builder reads its handlers
                std::vector<std::optional<FunctionHookRef>> refs;
                std::vector<std::string> errors;

                explicit HookFixture(const std::string& name)
                {
                    folder = fs::temp_directory_path() / ("pg_functionhook_" + name);
                    fs::remove_all(folder);
                    fs::create_directories(folder);

                    ecs.setupVm(*vm);

                    vm->defineGlobal("capture", vm->createNativeFunction([this](VM* vm, int argCount, Value* args) -> Value {
                        std::string error;
                        refs.push_back(argCount == 1 ? functionHookRef(vm, args[0], error) : std::nullopt);
                        errors.push_back(error);
                        return makeNoneValue();
                    }));
                }

                ~HookFixture() { fs::remove_all(folder); }

                std::string write(const std::string& name, const std::string& text)
                {
                    auto path = folder / name;
                    fs::create_directories(path.parent_path());
                    std::ofstream(path) << text;
                    return path.string();
                }

                // Run main.pg, which captures its handler, then make the hook of the `index`th captured function
                std::shared_ptr<ScriptHandle> hookOf(const std::string& mainText, std::string& error, size_t index = 0)
                {
                    if (refs.empty())
                    {
                        auto main = write("main.pg", mainText);
                        EXPECT_EQ(vm->interpretFromFile(main), InterpretResult::OK);
                    }

                    if (index >= refs.size())
                    {
                        error = "nothing captured";
                        return nullptr;
                    }

                    if (not refs[index])
                    {
                        error = errors[index];
                        return nullptr;
                    }

                    return ecs.scripts().loadFunction(*refs[index], nullptr, error);
                }

                // Run a hook on a fresh VM that defines `result`, and give that VM back
                std::unique_ptr<VM> run(const std::shared_ptr<ScriptHandle>& hook)
                {
                    auto hookVm = std::make_unique<VM>();
                    ecs.setupVm(*hookVm);
                    hookVm->defineGlobal("result", makeIntValue(0));

                    auto code = hook->bytecode();
                    EXPECT_TRUE(code);

                    auto function = hookVm->prepareCachedFunction(*code, "hook");
                    EXPECT_NE(function, nullptr);
                    EXPECT_EQ(hookVm->runPreparedFunction(function, 0, "hook"), InterpretResult::OK);

                    return hookVm;
                }
            };

            int resultOf(VM& vm)
            {
                auto value = vm.findGlobal("result");
                EXPECT_TRUE(IS_INT(value));
                return IS_INT(value) ? static_cast<int>(AS_INT(value)) : -1;
            }
        }

        TEST(hook_program_test, sees_functions_consts_and_imports)
        {
            MockLogger logger;

            HookFixture fixture("sees");
            std::string error;

            auto hook = fixture.hookOf(
                "import \"math\"\n"
                "const K = 3\n"
                "fun twice(x) { return x * 2 }\n"
                "var h = fun() { result = twice(K) + floor(1.5) }\n"
                "capture(h)\n", error);

            ASSERT_NE(hook, nullptr) << error;

            auto hookVm = fixture.run(hook);
            EXPECT_EQ(resultOf(*hookVm), 7);
        }

        TEST(hook_program_test, top_level_statements_do_not_run)
        {
            MockLogger logger;

            HookFixture fixture("statements");
            std::string error;

            auto hook = fixture.hookOf(
                "var marker = 1\n"
                "print(\"main ran\")\n"
                "var h = fun() { result = 4 }\n"
                "capture(h)\n", error);

            ASSERT_NE(hook, nullptr) << error;

            auto hookVm = fixture.run(hook);
            EXPECT_EQ(resultOf(*hookVm), 4);
            EXPECT_TRUE(IS_UNDEFINED(hookVm->findGlobal("marker")));
        }

        // A file that ends with an if/else or a loop gets an empty last statement from the parser
        TEST(hook_program_test, a_file_ending_with_an_else_makes_a_hook)
        {
            MockLogger logger;

            HookFixture fixture("ending_else");
            std::string error;

            auto hook = fixture.hookOf(
                "var h = fun() { result = 4 }\n"
                "capture(h)\n"
                "if (1 == 1) { var b = 2 } else { var c = 3 }\n", error);

            ASSERT_NE(hook, nullptr) << error;

            auto hookVm = fixture.run(hook);
            EXPECT_EQ(resultOf(*hookVm), 4);
        }

        TEST(hook_program_test, a_module_ending_with_a_loop_is_imported)
        {
            MockLogger logger;

            HookFixture fixture("ending_loop");
            std::string error;

            fixture.write("lib.pg",
                "fun five() { return 5 }\n"
                "var s = 3.0\n"
                "while (s > 1.0) { s = s / 2.0 }\n");

            auto hook = fixture.hookOf(
                "import \"lib\"\n"
                "var h = fun() { result = five() }\n"
                "capture(h)\n", error);

            ASSERT_NE(hook, nullptr) << error;

            auto hookVm = fixture.run(hook);
            EXPECT_EQ(resultOf(*hookVm), 5);
        }

        TEST(hook_program_test, a_top_level_variable_is_refused)
        {
            MockLogger logger;

            HookFixture fixture("refused");
            std::string error;

            auto hook = fixture.hookOf(
                "var score = 0\n"
                "var h = fun() { score = score + 1 }\n"
                "capture(h)\n", error);

            EXPECT_EQ(hook, nullptr);
            EXPECT_NE(error.find("'score'"), std::string::npos) << error;
            EXPECT_NE(error.find("sysData"), std::string::npos) << error;
        }

        TEST(hook_program_test, a_local_with_a_top_level_name_is_allowed)
        {
            MockLogger logger;

            HookFixture fixture("local");
            std::string error;

            auto hook = fixture.hookOf(
                "var score = 0\n"
                "var h = fun() { var score = 5\n result = score }\n"
                "capture(h)\n", error);

            ASSERT_NE(hook, nullptr) << error;

            auto hookVm = fixture.run(hook);
            EXPECT_EQ(resultOf(*hookVm), 5);
        }

        TEST(hook_program_test, a_captured_local_is_refused)
        {
            MockLogger logger;

            HookFixture fixture("captured");
            std::string error;

            auto hook = fixture.hookOf(
                "fun make() { var n = 1\n return fun() { result = n } }\n"
                "var h = make()\n"
                "capture(h)\n", error);

            EXPECT_EQ(hook, nullptr);
            EXPECT_NE(error.find("capture"), std::string::npos) << error;
        }

        TEST(hook_program_test, two_lambdas_on_one_line_are_told_apart)
        {
            MockLogger logger;

            HookFixture fixture("oneline");
            std::string error;

            const std::string main = "var a = fun() { result = 1 }; var b = fun() { result = 2 }\ncapture(a)\ncapture(b)\n";

            for (size_t index : {0, 1})
            {
                auto hook = fixture.hookOf(main, error, index);
                ASSERT_NE(hook, nullptr) << error;

                auto hookVm = fixture.run(hook);
                EXPECT_EQ(resultOf(*hookVm), static_cast<int>(index) + 1) << index;
            }
        }

        TEST(hook_program_test, a_handler_from_an_imported_file_uses_that_file)
        {
            MockLogger logger;

            HookFixture fixture("imported");
            std::string error;

            fixture.write("lib/tools.pg",
                "const L = 9\n"
                "var hook = fun() { result = L }\n");

            auto hook = fixture.hookOf(
                "import \"lib/tools\"\n"
                "capture(hook)\n", error);

            ASSERT_NE(hook, nullptr) << error;

            auto hookVm = fixture.run(hook);
            EXPECT_EQ(resultOf(*hookVm), 9);
        }

        TEST(hook_program_test, a_named_handler_runs_its_own_body)
        {
            MockLogger logger;

            HookFixture fixture("named_own");
            std::string error;

            // A handler declared inside a function, then a top-level function declared twice: each runs what was given
            const std::string main =
                "fun tick() { result = 1 }\n"
                "fun setup() {\n"
                "    fun tick() { result = 2 }\n"
                "    capture(tick)\n"
                "}\n"
                "setup()\n"
                "fun twin() { result = 3 }\n"
                "capture(twin)\n"
                "fun twin() { result = 4 }\n";

            for (const auto& [index, expected] : {std::pair<size_t, int>{0, 2}, {1, 3}})
            {
                auto hook = fixture.hookOf(main, error, index);
                ASSERT_NE(hook, nullptr) << error;

                auto hookVm = fixture.run(hook);
                EXPECT_EQ(resultOf(*hookVm), expected) << index;
            }
        }

        TEST(hook_program_test, an_imported_files_imports_resolve_as_in_the_run)
        {
            MockLogger logger;

            HookFixture fixture("imported_imports");
            std::string error;

            // As in the run, the modules a module imports are found from the program's folder
            fixture.write("lib/other.pg", "fun seven() { return 7 }\n");
            fixture.write("lib/tools.pg",
                "import \"lib/other\"\n"
                "var hook = fun() { result = seven() }\n");

            auto hook = fixture.hookOf(
                "import \"lib/tools\"\n"
                "capture(hook)\n", error);

            ASSERT_NE(hook, nullptr) << error;

            auto hookVm = fixture.run(hook);
            EXPECT_EQ(resultOf(*hookVm), 7);
        }

        TEST(hook_program_test, an_imported_module_does_not_run_its_statements)
        {
            MockLogger logger;

            HookFixture fixture("module_statements");
            std::string error;

            // A module's top-level statement (building a system, printing...) is for the run, not each handler call
            fixture.write("mod.pg",
                "var made = 2\n"
                "fun two() { return made }\n"
                "result = result + 100\n");

            // The run's `result`, which the module's statement changes there
            fixture.vm->defineGlobal("result", makeIntValue(0));

            auto hook = fixture.hookOf(
                "import \"mod\"\n"
                "var h = fun() { result = result + two() }\n"
                "capture(h)\n", error);

            ASSERT_NE(hook, nullptr) << error;

            auto hookVm = fixture.run(hook);
            EXPECT_EQ(resultOf(*hookVm), 2);
        }
    
        TEST(function_hook_test, system_declarations_keep_only_the_systems)
        {
            MockLogger logger;

            namespace fs = std::filesystem;

            auto folder = fs::temp_directory_path() / "pg_functionhook_declarations";
            fs::remove_all(folder);
            fs::create_directories(folder);

            auto main = folder / "main.pg";
            std::ofstream(main) <<
                "import \"ecs\"\n"
                "var speed = 2\n"
                "var made = createEntity()\n"
                "var s = createSystem(\"Kept\")\n"
                "s.onDelta(fun() { sysData.n = 1 })\n"
                "s.build()\n"
                "createSystem(\"Chained\").build()\n"
                "var count = 0\n"
                "count = count + 5\n"
                "fun f() { return 1 }\n"
                "var s = 3.0\n"
                "while (s > 1.0) { s = s / 2.0 }\n";

            EntitySystem ecs;
            ecs.getComponentRegistry()->setSystemSaveFile((folder / "systems.sz").string());

            auto vm = std::make_unique<VM>();
            ecs.setupVm(*vm);
            vm->astTransform = keepSystemDeclarations;

            const size_t before = ecs.getNbEntities();

            ASSERT_EQ(vm->interpretFromFile(main.string()), InterpretResult::OK);

            EXPECT_EQ(AS_INT(vm->findGlobal("speed")), 2);
            EXPECT_TRUE(IS_UNDEFINED(vm->findGlobal("made")));
            EXPECT_EQ(AS_INT(vm->findGlobal("count")), 0);
            EXPECT_EQ(ecs.getNbEntities(), before);

            std::vector<std::string> names;
            for (const auto& [id, system] : ecs.getSystems())
                if (system)
                    names.push_back(system->getSystemName());

            EXPECT_NE(std::find(names.begin(), names.end(), "Kept"), names.end());
            EXPECT_NE(std::find(names.begin(), names.end(), "Chained"), names.end());
        }

        // Handlers known before the program runs: what columba --export-web precompiles

        namespace
        {
            // The handler candidates of a source, read from its parsed statements as the export reads them
            std::vector<FunctionHookRef> candidatesOf(const std::string& source, const std::string& file)
            {
                EntitySystem ecs;
                auto vm = std::make_unique<VM>();
                ecs.setupVm(*vm);

                std::vector<FunctionHookRef> found;

                vm->astTransform = [&found, &file](std::queue<std::shared_ptr<Statement>>& statements, std::string&) {
                    found = handlerCandidates(statements, file, "main.pg");
                    return true;
                };

                vm->currentFileName = file;

                std::vector<char> bytes;
                EXPECT_TRUE(vm->compileToBytecode(tokensOf(source), bytes));

                return found;
            }

            std::string where(const FunctionHookRef& ref)
            {
                return ref.name + "@" + std::to_string(ref.line) + ":" + std::to_string(ref.column);
            }
        }

        TEST(handler_candidates_test, handler_candidates_of_a_file)
        {
            MockLogger logger;

            HookFixture fixture("candidates");
            std::string error;

            // helper is only called: never a handler. hit is passed, f is an anonymous function stored, the
            // last one is written in a call's arguments
            const std::string main =
                "fun helper() { return 1 }\n"
                "fun hit() { result = helper() }\n"
                "var f = fun() { result = 2 }\n"
                "capture(hit)\n"
                "capture(f)\n"
                "capture(fun() { result = 3 })\n";

            ASSERT_NE(fixture.hookOf(main, error), nullptr) << error;
            ASSERT_EQ(fixture.refs.size(), 3u);

            const auto file = (fixture.folder / "main.pg").string();
            const auto found = candidatesOf(main, file);

            std::vector<std::string> expected, got;

            for (const auto& ref : fixture.refs)
                expected.push_back(where(*ref));

            for (const auto& ref : found)
            {
                got.push_back(where(ref));
                EXPECT_EQ(ref.file, file);
                EXPECT_EQ(ref.program, "main.pg");
            }

            std::sort(expected.begin(), expected.end());
            std::sort(got.begin(), got.end());

            EXPECT_EQ(got, expected);
        }

        TEST(handler_candidates_test, compile_handler_program_matches_load_function)
        {
            MockLogger logger;

            HookFixture fixture("same_bytes");
            std::string error;

            auto hook = fixture.hookOf(
                "const K = 4\n"
                "fun twice(x) { return x * 2 }\n"
                "capture(fun() { result = twice(K) })\n", error);

            ASSERT_NE(hook, nullptr) << error;

            const auto& ref = *fixture.refs[0];

            std::ifstream in(ref.file);
            const std::string source((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

            std::vector<char> bytes;
            EXPECT_EQ(compileHandlerProgram(&fixture.ecs, ref, source, nullptr, bytes), "");

            EXPECT_EQ(bytes, *hook->bytecode());
        }

        TEST(handler_candidates_test, precompiled_handler_is_used)
        {
            MockLogger logger;

            HookFixture fixture("precompiled");
            std::string error;

            auto hook = fixture.hookOf(
                "const K = 5\n"
                "capture(fun() { result = K + 1 })\n", error);

            ASSERT_NE(hook, nullptr) << error;

            const auto ref = *fixture.refs[0];
            const fs::path precompiled = precompiledHandlerPath(ref);

            fs::create_directories(precompiled.parent_path());
            std::ofstream(precompiled, std::ios::binary).write(hook->bytecode()->data(), hook->bytecode()->size());

            // No source to compile from: only the precompiled program can make it
            fs::remove(ref.file);

            EntitySystem fresh;
            auto loaded = fresh.scripts().loadFunction(ref, nullptr, error);

            ASSERT_NE(loaded, nullptr) << error;

            auto hookVm = fixture.run(loaded);
            EXPECT_EQ(resultOf(*hookVm), 6);
        }

        TEST(handler_candidates_test, precompiled_handler_found_through_a_dot_dot_path)
        {
            FunctionHookRef ref;
            ref.file = "game/hooks/../lib.pg";
            ref.line = 3;
            ref.column = 5;

            EXPECT_EQ(precompiledHandlerPath(ref), "game/lib.pg.handlers/3_5.pgc");
        }

        TEST(handler_candidates_test, handler_with_neither_names_the_export)
        {
            MockLogger logger;

            const auto folder = fs::temp_directory_path() / "pg_functionhook_neither";
            fs::remove_all(folder);

            FunctionHookRef ref;
            ref.file = (folder / "main.pg").string();
            ref.line = 2;
            ref.column = 9;

            EntitySystem ecs;
            std::string error;

            EXPECT_EQ(ecs.scripts().loadFunction(ref, nullptr, error), nullptr);
            EXPECT_EQ(error, "the handler function at " + functionHookKey(ref) + " has no hook program: the export did not compile it, and "
                             + ref.file + " is not here to compile it from");
        }

        namespace
        {
            // Runs a main.pg of one system and steps the ECS `frames` frames, collecting the names the hook error handler is told
            struct PlaygroundRun
            {
                std::vector<std::string> names;
                std::vector<std::string> reported;

                PlaygroundRun(const std::string& name, const std::string& text, int frames)
                {
                    namespace fs = std::filesystem;

                    auto folder = fs::temp_directory_path() / ("pg_playground_hook_" + name);
                    fs::remove_all(folder);
                    fs::create_directories(folder);

                    auto main = folder / "main.pg";
                    std::ofstream(main) << text;

                    setScriptErrorSink([this](const std::string& line) { reported.push_back(line); });

                    EntitySystem ecs;
                    ecs.getComponentRegistry()->setSystemSaveFile((folder / "systems.sz").string());
                    ecs.setHookErrorHandler([this](const std::string& scriptName) { names.push_back(scriptName); });

                    VM vm;
                    ecs.setupVm(vm);

                    EXPECT_EQ(vm.interpretFromFile(main.string()), InterpretResult::OK);

                    for (int i = 0; i < frames; ++i)
                    {
                        ecs.sendEvent(TickEvent{16.0f});
                        ecs.executeOnce();
                        ecs.executeOnce();
                    }

                    setScriptErrorSink({});
                }

                ~PlaygroundRun() { setScriptErrorSink({}); }

                bool reportedPart(const std::string& part) const
                {
                    for (const auto& line : reported)
                        if (line.find(part) != std::string::npos)
                            return true;

                    return false;
                }
            };
        }

        TEST(playground_hook_test, a_failing_delta_handler_calls_the_handler)
        {
            MockLogger logger;

            PlaygroundRun run("failing",
                "import \"ecs\"\n"
                "var s = createSystem(\"S\")\n"
                "s.onDelta(fun() { var x = 1 + none })\n"
                "s.build()\n", 1);

            EXPECT_EQ(run.names.size(), 1u);
        }

        TEST(playground_hook_test, a_good_handler_never_calls_it)
        {
            MockLogger logger;

            PlaygroundRun run("good",
                "import \"ecs\"\n"
                "var s = createSystem(\"S\")\n"
                "s.onDelta(fun() { sysData.n = 1 })\n"
                "s.build()\n", 2);

            EXPECT_TRUE(run.names.empty());
        }

        TEST(playground_hook_test, handler_error_names_main_pg_line)
        {
            MockLogger logger;

            PlaygroundRun run("line",
                "import \"ecs\"\n"
                "var s = createSystem(\"S\")\n"
                "s.onDelta(fun() {\n"
                "    var a = 1\n"
                "    var b = 2\n"
                "    var x = a + none\n"
                "})\n"
                "s.build()\n", 1);

            ASSERT_EQ(run.names.size(), 1u);

            std::string all;
            for (const auto& line : run.reported)
                all += line + "\n";

            EXPECT_TRUE(run.reportedPart("[line 6]")) << all;
        }
    }
}
