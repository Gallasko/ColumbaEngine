#include "stdafx.h"

#include "webexport.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <system_error>
#include <tuple>

#include "logger.h"

#include "Compiler/aot/typed_sz.h"
#include "ECS/entitysystem.h"
#include "ECS/functionhook.h"
#include "ECS/sysmodule.h"
#include "Init/scriptmodules.h"
#include "Interpreter/lexer.h"
#include "Interpreter/statement.h"
#include "Systems/windowrequests.h"
#include "UI/themesystem.h"

namespace pg
{
    namespace webexport
    {
        namespace fs = std::filesystem;

        namespace
        {
            // under is folder itself or a folder inside it
            bool isWithin(const fs::path& under, const fs::path& folder)
            {
                if (folder.empty())
                    return false;

                std::error_code error;
                const auto a = fs::weakly_canonical(under, error);
                const auto b = fs::weakly_canonical(folder, error);

                auto it = a.begin();

                for (const auto& part : b)
                {
                    if (it == a.end() or *it != part)
                        return false;

                    ++it;
                }

                return true;
            }

            std::string readText(const fs::path& path)
            {
                std::ifstream in(path, std::ios::binary);
                return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            }

            // The current folder for a scope: the stage while the compile resolves its imports
            struct InFolder
            {
                fs::path before;

                explicit InFolder(const fs::path& folder)
                {
                    std::error_code error;
                    before = fs::current_path(error);
                    fs::current_path(folder, error);
                }

                ~InFolder()
                {
                    std::error_code error;
                    fs::current_path(before, error);
                }
            };

            // The imports a page could not follow: `os` (no page has it) and a file outside the program's folder.
            // "" when there is none
            std::string importRefusal(const VM& vm, const std::queue<std::shared_ptr<Statement>>& statements, const std::string& file)
            {
                auto queue = statements;

                for (; not queue.empty(); queue.pop())
                {
                    const auto& statement = queue.front();

                    if (not statement or statement->kind() != AstKind::ImportStatement)
                        continue;

                    auto modules = std::static_pointer_cast<ImportStatement>(statement)->imports;

                    for (; not modules.empty(); modules.pop())
                    {
                        std::string name = modules.front()->getName();

                        if (name.size() >= 2 and name.front() == '"' and name.back() == '"')
                            name = name.substr(1, name.size() - 2);

                        if (vm.hasNativeModule(name))
                            continue;

                        // As the compiler finds it: from the importing file's folder, .pg added
                        auto path = fs::path(file).parent_path() / name;

                        if (path.extension() != ".pg" and path.extension() != ".pgc")
                            path += ".pg";

                        const auto normal = path.lexically_normal();

                        if (not normal.empty() and *normal.begin() == "..")
                            return file + ": imports " + name + ", outside the program's folder: a web page has only the folder";

                        std::error_code error;

                        if (name == "os" and not fs::exists(normal, error))
                            return file + ": imports os, which a web page does not have";
                    }
                }

                return "";
            }

            // A compile's natives into the program's, once each
            void gather(CompiledProgram& program, std::vector<std::string>& typedNatives, std::set<std::tuple<std::string, std::string, std::string>>& seen,
                        const VM& vm, const std::string& file)
            {
                typedNatives.insert(typedNatives.end(), vm.typedNatives.begin(), vm.typedNatives.end());

                for (auto outcome : vm.nativeOutcomes)
                {
                    if (outcome.file.empty())
                        outcome.file = file;

                    if (seen.insert({outcome.name, outcome.hash, outcome.file}).second)
                        program.outcomes.push_back(outcome);
                }
            }
        }

        std::vector<fs::path> programScripts(const fs::path& folder, const fs::path& out, const fs::path& temp)
        {
            std::vector<fs::path> scripts;
            std::error_code error;

            for (auto it = fs::recursive_directory_iterator(folder, error); not error and it != fs::recursive_directory_iterator(); it.increment(error))
            {
                const auto& path = it->path();

                if (it->is_directory())
                {
                    if (path == folder / "save" or isWithin(path, out) or isWithin(path, temp))
                        it.disable_recursion_pending();

                    continue;
                }

                if (it->is_regular_file() and path.extension() == ".pg")
                    scripts.push_back(fs::relative(path, folder));
            }

            std::sort(scripts.begin(), scripts.end());
            return scripts;
        }

        std::string stageSources(const fs::path& folder, const std::vector<fs::path>& scripts, const fs::path& stage)
        {
            std::error_code error;

            fs::remove_all(stage, error);
            fs::create_directories(stage, error);

            if (error)
                return "cannot make " + stage.string() + ": " + error.message();

            for (const auto& script : scripts)
            {
                fs::create_directories((stage / script).parent_path(), error);

                if (not error)
                    fs::copy_file(folder / script, stage / script, fs::copy_options::overwrite_existing, error);

                if (error)
                    return "cannot copy " + (folder / script).string() + ": " + error.message();
            }

            return "";
        }

        CompiledProgram compileScripts(const fs::path& stage, const std::vector<fs::path>& scripts, VmOptimizationLevel level, const fs::path& dir)
        {
            CompiledProgram program;

            // A runner with no window: its modules are known to the compile, none of their functions is called
            EntitySystem ecs;
            ecs.getComponentRegistry()->setSystemSaveFile((dir / "compile-systems.sz").string());
            ecs.setVMOptimizationLevel(level);
            ecs.createSystem<ThemeSystem>();

            WindowRequests requests;
            auto bootVm = std::make_unique<VM>();
            registerScriptModules(&ecs, bootVm.get(), nullptr, nullptr, std::make_shared<TerminalSink>(), &requests);

            const auto absoluteDir = fs::absolute(dir);
            InFolder inStage(stage);

            std::vector<std::string> typedNatives;
            std::set<std::tuple<std::string, std::string, std::string>> seen;

            for (const auto& script : scripts)
            {
                const std::string file = script.generic_string();
                const std::string source = readText(script);

                auto vm = std::make_unique<VM>();
                ecs.setupVm(*vm);
                vm->addNativeModule("sys", SystemModule{nullptr});
                vm->currentFileName = file;

                std::vector<FunctionHookRef> candidates;
                std::string refusal;

                vm->astTransform = [&](std::queue<std::shared_ptr<Statement>>& statements, std::string& message) {
                    refusal = importRefusal(*vm, statements, file);

                    if (not refusal.empty())
                    {
                        message = refusal;
                        return false;
                    }

                    candidates = handlerCandidates(statements, file, "main.pg");
                    return true;
                };

                Lexer lexer;
                lexer.readFromText(source);

                std::vector<char> bytes;

                if (not vm->compileToBytecode(lexer.getTokens(), bytes))
                {
                    program.error = refusal.empty() ? file + ": does not compile (the compiler's message is above)" : refusal;
                    return program;
                }

                gather(program, typedNatives, seen, *vm, file);
                program.files.push_back({file + "c", std::move(bytes)});

                // Which of its functions is given as a handler is known when the program runs: each one that can be
                // gets its hook program. One that cannot (it uses a variable of the file) is no handler
                for (const auto& ref : candidates)
                {
                    // A VM holds a multi-megabyte stack: on the heap
                    auto natives = std::make_unique<VM>();
                    std::vector<char> hook;

                    if (compileHandlerProgram(&ecs, ref, source, nullptr, hook, natives.get()).empty())
                    {
                        gather(program, typedNatives, seen, *natives, file);
                        program.handlers.push_back({precompiledHandlerPath(ref), std::move(hook)});
                    }
                }
            }

            std::ofstream out(absoluteDir / "natives.sz", std::ios::binary | std::ios::trunc);
            out << aot::typedNativesFile(typedNatives);

            if (not out)
                program.error = "cannot write " + (absoluteDir / "natives.sz").string();

            return program;
        }
    }
}
