#include "stdafx.h"

#include "programexport.h"
#include "targz.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <set>
#include <sstream>
#include <system_error>
#include <tuple>

#include "logger.h"
#include "serialization.h"

#include "columba_build_id.h"

#include "Compiler/aot/cxx_literal.h"
#include "Compiler/aot/typed_sz.h"
#include "ECS/entitysystem.h"
#include "ECS/functionhook.h"
#include "ECS/sysmodule.h"
#include "Files/enginepaths.h"
#include "Helpers/osmodule.h"
#include "Export/exportcore.h"
#include "Init/scriptmodules.h"
#include "Interpreter/lexer.h"
#include "Interpreter/statement.h"
#include "Systems/windowrequests.h"
#include "UI/themesystem.h"

namespace pg
{
    template <>
    programexport::RunnerRecord deserialize(const UnserializedObject& serialized)
    {
        programexport::RunnerRecord data;

        if (serialized.isNull())
            return data;

        defaultDeserialize(serialized, "target", data.target);
        defaultDeserialize(serialized, "buildId", data.buildId);
        defaultDeserialize(serialized, "commit", data.commit);
        defaultDeserialize(serialized, "threads", data.threads);

        return data;
    }

    namespace programexport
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

            // A folder of the program's that is never a page's: save/, the export's own out and temp, a hidden one
            // (a git repository), another export or its temp folder (their markers), an install that stopped
            bool notThePrograms(const fs::path& path, const fs::path& folder, const fs::path& out, const fs::path& temp)
            {
                const std::string name = path.filename().string();
                std::error_code error;

                auto endsWith = [&name](const std::string& suffix) {
                    return name.size() >= suffix.size() and name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
                };

                return path == folder / "save" or isWithin(path, out) or isWithin(path, temp) or (not name.empty() and name[0] == '.')
                    or fs::exists(path / ".columba_web", error) or fs::exists(path / ".columba_web_temp", error)
                    or fs::exists(path / ".columba_export", error) or fs::exists(path / ".columba_export_temp", error)
                    or endsWith(".pg_export_tmp") or endsWith(".pg_export_old");
            }

            // Whether path is <out>.tar.gz, the archive of a Linux export made on Windows
            bool isTarGzOf(const fs::path& path, const fs::path& out)
            {
                if (out.empty())
                    return false;

                fs::path archive = out;
                archive += ".tar.gz";

                std::error_code pathError, archiveError;
                const auto a = fs::weakly_canonical(path, pathError);
                const auto b = fs::weakly_canonical(archive, archiveError);

                return not pathError and not archiveError and a == b;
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
                    if (notThePrograms(path, folder, out, temp))
                        it.disable_recursion_pending();

                    continue;
                }

                if (it->is_regular_file() and path.extension() == ".pg" and path.filename().string()[0] != '.')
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

        CompiledProgram compileScripts(const fs::path& stage, const std::vector<fs::path>& scripts, VmOptimizationLevel level, const fs::path& dir,
                                       bool allowsOs)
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

                // A desktop program may run commands as the desktop runner's can; a page cannot
                if (allowsOs)
                    vm->addNativeModule("os", OsModule{});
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

                    // Its hook programs compile as the file itself does: its imports found from its own folder
                    candidates = handlerCandidates(statements, file, file);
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
                // gets its hook program. One that cannot (it uses a variable of the file) is no handler, and is named
                // for --verbose; one that does not compile stops the export, as the page would fail on it
                for (const auto& ref : candidates)
                {
                    // A VM holds a multi-megabyte stack: on the heap
                    auto natives = std::make_unique<VM>();
                    std::vector<char> hook;
                    bool refused = false;

                    const auto failure = compileHandlerProgram(&ecs, ref, source, nullptr, hook, natives.get(), &refused);

                    if (refused)
                    {
                        program.skipped.push_back(functionHookKey(ref) + ": " + failure);
                        continue;
                    }

                    if (not failure.empty())
                    {
                        program.error = file + ": " + failure;
                        return program;
                    }

                    gather(program, typedNatives, seen, *natives, file);
                    program.handlers.push_back({precompiledHandlerPath(ref), std::move(hook)});
                }
            }

            std::ofstream out(absoluteDir / "natives.sz", std::ios::binary | std::ios::trunc);
            out << aot::typedNativesFile(typedNatives);

            if (not out)
                program.error = "cannot write " + (absoluteDir / "natives.sz").string();

            return program;
        }

        std::string writeShippedProgram(const fs::path& folder, const fs::path& out, const fs::path& temp, const CompiledProgram& compiled,
                                        const fs::path& dir)
        {
            const auto shipped = dir / "program";
            std::error_code error;

            fs::remove_all(shipped, error);
            fs::create_directories(shipped, error);

            if (error)
                return "cannot make " + shipped.string() + ": " + error.message();

            // The assets as they are: no source and no .pgc of the folder (the export made its own)
            for (auto it = fs::recursive_directory_iterator(folder, error); not error and it != fs::recursive_directory_iterator(); it.increment(error))
            {
                const auto& path = it->path();

                if (it->is_directory())
                {
                    if (notThePrograms(path, folder, out, temp))
                        it.disable_recursion_pending();

                    continue;
                }

                // Nor a hidden file (.env, .gitignore): what a page holds is public
                if (not it->is_regular_file() or path.extension() == ".pg" or path.extension() == ".pgc" or path.filename().string()[0] == '.')
                    continue;

                // Nor the archive an export to <out>.tar.gz wrote earlier into the program's folder
                if (isTarGzOf(path, out))
                    continue;

                const auto target = shipped / fs::relative(path, folder);

                fs::create_directories(target.parent_path(), error);

                if (not error)
                    fs::copy_file(path, target, fs::copy_options::overwrite_existing, error);

                if (error)
                    return "cannot copy " + path.string() + ": " + error.message();
            }

            if (error)
                return "cannot read " + folder.string() + ": " + error.message();

            for (const auto* list : {&compiled.files, &compiled.handlers})
            {
                for (const auto& [name, bytes] : *list)
                {
                    const auto target = shipped / name;
                    fs::create_directories(target.parent_path(), error);

                    std::ofstream file(target, std::ios::binary | std::ios::trunc);
                    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));

                    if (error or not file)
                        return "cannot write " + target.string();
                }
            }

            return "";
        }

        std::string programSource(const WebProgram& program)
        {
            auto literal = [](const char* text) { return "\"" + aot::cxxLiteralBody(text ? text : "") + "\""; };

            std::ostringstream out;

            out << "// Written by columba --export-web: the program this page runs\n";
            out << "#include \"webprogram.h\"\n\n";
            out << "const pg::WebProgram pg::columbaWebProgram = {" << literal(program.mainPg) << ", " << literal(program.projectFile) << ", "
                << program.level << ", " << program.width << ", " << program.height << ", " << literal(program.saveName) << "};\n";

            return out.str();
        }

        std::vector<std::string> compileCommand(const WebToolchain& toolchain, const fs::path& source, const fs::path& object, const fs::path& depfile)
        {
            std::vector<std::string> command = {toolchain.compiler};

            command.insert(command.end(), toolchain.compileFlags.begin(), toolchain.compileFlags.end());
            command.insert(command.end(), {"-c", source.string(), "-MMD", "-MF", depfile.string(), "-o", object.string()});

            return command;
        }

        std::vector<std::string> linkCommand(const WebToolchain& toolchain, const std::vector<fs::path>& objects, const fs::path& shipped,
                                             const fs::path& output)
        {
            std::vector<std::string> command = {toolchain.compiler};

            for (const auto& object : objects)
                command.push_back(object.string());

            command.insert(command.end(), toolchain.linkInputs.begin(), toolchain.linkInputs.end());
            command.insert(command.end(), toolchain.linkFlags.begin(), toolchain.linkFlags.end());

            for (const auto& file : toolchain.engineFiles)
                command.insert(command.end(), {"--preload-file", file});

            // The packer splits src@dst on its last @: one in the path is written @@
            std::string source;

            for (const char c : shipped.string())
                source += c == '@' ? std::string("@@") : std::string(1, c);

            command.insert(command.end(), {"--preload-file", source + "@/program", "-o", output.string()});

            return command;
        }

        fs::path folderPath(const std::string& given)
        {
            auto path = fs::absolute(given).lexically_normal();

            // "page/" and "/x/." normalize to a path ending with a separator: its folder is the one named
            if (path.filename().empty() and path.has_parent_path() and path != path.root_path())
                path = path.parent_path();

            return path;
        }

        std::string staleEngineReason(const std::vector<std::string>& libraries, const fs::path& stamp, const std::vector<fs::path>& headers,
                                      const std::string& tree, const fs::path& columba, const std::string& runner)
        {
            const std::string stale = "the engine changed since " + runner + " was built: run make " + runner + " in " + tree;

            std::error_code error;

            for (const auto& library : libraries)
                if (not fs::exists(library, error))
                    return stale;

            // The tree's last build: its runner's archive is not remade when only its engine changed, the stamp always is
            const auto built = fs::last_write_time(stamp, error);

            if (error)
                return stale;

            const auto compiler = fs::last_write_time(columba, error);
            const bool knowsCompiler = not error;

            for (const auto& header : headers)
            {
                const auto time = fs::last_write_time(header, error);

                if (error)
                    continue;

                if (time > built)
                    return stale;

                // The bytecode was compiled by a columba built before this header
                if (knowsCompiler and time > compiler)
                    return "the engine changed since columba was built: run make Columba";
            }

            return "";
        }

        std::string filesStamp(const std::vector<fs::path>& files)
        {
            std::string bytes;

            for (const auto& file : files)
                bytes += readText(file);

            return aot::hashOf(bytes).substr(0, 12);
        }

        std::string pageStamp(const fs::path& js, const fs::path& wasm, const fs::path& data)
        {
            return filesStamp({js, wasm, data});
        }

        std::string writeProgramPack(const fs::path& shipped, const fs::path& pack)
        {
            std::error_code error;
            std::vector<std::string> names;

            for (fs::recursive_directory_iterator it(shipped, error), end; not error and it != end; it.increment(error))
            {
                if (not it->is_regular_file(error))
                    continue;

                const std::string name = it->path().lexically_relative(shipped).generic_u8string();

                if (name.find('\n') != std::string::npos)
                    return "cannot pack '" + name + "': a file name holds a line break";

                names.push_back(name);
            }

            if (error)
                return "cannot read " + shipped.string() + ": " + error.message();

            std::sort(names.begin(), names.end());

            // The sizes are those of the bytes read, which are the ones written
            std::string header = "columba-pack 1\n";
            std::string body;

            for (const auto& name : names)
            {
                const fs::path file = shipped / fs::u8path(name);
                const std::string bytes = readText(file);

                // readText gives "" for a file it cannot open, which must not pass as an empty file
                if (bytes.size() != fs::file_size(file, error) or error)
                    return "cannot read " + file.string();

                header += name + "\n" + std::to_string(bytes.size()) + "\n";
                body += bytes;
            }

            std::ofstream out(pack, std::ios::binary);
            out << header << "\n" << body;
            out.close();

            if (not out)
                return "cannot write " + pack.string();

            return "";
        }

        std::string readProgramPack(const fs::path& pack, std::vector<std::pair<std::string, std::string>>& out)
        {
            out.clear();

            std::ifstream in(pack, std::ios::binary);

            if (not in)
                return "cannot read " + pack.string();

            const std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const std::string magic = "columba-pack 1\n";

            if (all.compare(0, magic.size(), magic) != 0)
                return pack.string() + " is not a columba pack";

            const auto end = all.find("\n\n", magic.size() - 1);

            if (end == std::string::npos)
                return pack.string() + " has no end of header";

            // The header lines between the magic line and the blank line, a name then a size
            std::vector<std::string> lines;
            std::size_t at = magic.size();

            while (at <= end and at < end + 1)
            {
                const auto stop = all.find('\n', at);
                lines.push_back(all.substr(at, stop - at));
                at = stop + 1;
            }

            if (lines.size() % 2 != 0)
                return pack.string() + " has a damaged header";

            std::size_t position = end + 2;

            for (std::size_t i = 0; i < lines.size(); i += 2)
            {
                std::size_t size = 0;

                if (lines[i + 1].empty() or lines[i + 1].find_first_not_of("0123456789") != std::string::npos)
                    return pack.string() + " has a damaged size for '" + lines[i] + "'";

                size = static_cast<std::size_t>(std::stoull(lines[i + 1]));

                if (size > all.size() - position)
                    return pack.string() + " is cut short in '" + lines[i] + "'";

                out.emplace_back(lines[i], all.substr(position, size));
                position += size;
            }

            if (position != all.size())
                return pack.string() + " has bytes after its last file";

            return "";
        }

        std::string pageSource(const std::string& pageTemplate, const std::string& title, const std::string& stamp, bool threads,
                               const std::string& programPack)
        {
            std::string text;

            for (const char c : title)
            {
                switch (c)
                {
                    case '<': text += "&lt;"; break;
                    case '>': text += "&gt;"; break;
                    case '&': text += "&amp;"; break;
                    case '"': text += "&quot;"; break;
                    default: text += c; break;
                }
            }

            std::string page = pageTemplate;

            auto fill = [&page](const std::string& placeholder, const std::string& value) {
                for (auto at = page.find(placeholder); at != std::string::npos; at = page.find(placeholder, at + value.size()))
                    page.replace(at, placeholder.size(), value);
            };

            fill("@TITLE@", text);
            fill("@STAMP@", stamp);
            fill("@NEEDS_THREADS@", threads ? "true" : "false");
            fill("@PROGRAM_PACK@", "'" + programPack + "'");

            return page;
        }

        namespace
        {
            // Every file an export writes in its temp folder, either target's
            const std::vector<std::string> tempFiles = {"stage", "program", "page", "folder", "linked", "natives.sz", "natives.cpp", "natives.o",
                                                        "natives.d", "program.cpp", "program.o", "program.d", "columba.js", "columba.wasm",
                                                        "columba.data", "compile-systems.sz", "linked.exe"};

            void printOutcomes(const std::vector<NativeOutcome>& outcomes)
            {
                // Last, where they are seen: each is a native running as bytecode
                for (const auto& outcome : outcomes)
                    if (not outcome.compiled())
                        std::cout << "native fun '" << outcome.name << "' stays interpreted (" << outcome.file << ":" << outcome.line << ": "
                                  << outcome.reason << ")" << std::endl;
            }

            // The last step of a desktop folder, either runner's: `shipped` copied to <folder>/program, then the
            // marker that tells the folder is an export's. "" or what failed
            std::string addProgramAndMarker(const fs::path& shipped, const fs::path& folder)
            {
                std::error_code error;

                fs::copy(shipped, folder / "program", fs::copy_options::recursive, error);

                if (error)
                    return "cannot copy " + shipped.string() + ": " + error.message();

                std::ofstream marker(folder / factsOf(Target::Desktop).marker, std::ios::trunc);
                marker << "columba --export: this folder is rewritten by each export, but for program/save\n";

                if (not marker)
                    return "cannot write the marker in " + folder.string();

                return "";
            }
        }

        TargetFacts factsOf(Target target)
        {
            if (target == Target::Web)
                return {"columba_web_toolchain.sz", "columba_web_built.stamp", "ColumbaWebRunner", ".columba_web", ".columba_web_temp", false};

            return {"columba_desktop_toolchain.sz", "columba_desktop_built.stamp", "ColumbaDesktopRunner", ".columba_export", ".columba_export_temp", true};
        }

        int run(const RunnerOptions& options)
        {
            const bool web = not options.exportWeb.empty();
            const std::string target = web ? (options.noThreads ? "web-nothreads" : "web") : (options.target.empty() ? hostTarget() : options.target);

#ifdef COLUMBA_WEB_EXPORT
            // The tree's toolchain compiles the natives to C++, for a page or for the system columba runs on. Without
            // its record (a tree that never built the runner) the prebuilt runner is used, as a download does
            if (not options.prebuilt and (web or target == hostTarget()))
            {
                const std::string tree = web ? (options.noThreads ? COLUMBA_WEB_NOTHREADS_TREE : COLUMBA_WEB_TREE) : COLUMBA_DESKTOP_TREE;
                WebToolchain toolchain;
                std::string error;

                if (readToolchainRecord(tree, factsOf(web ? Target::Web : Target::Desktop).record, toolchain, error))
                    return web ? run(options, COLUMBA_WEB_TREE, COLUMBA_WEB_NOTHREADS_TREE) : runDesktop(options, COLUMBA_DESKTOP_TREE);

                std::cout << "no toolchain record in " << tree << ": exporting with the prebuilt runner (natives as bytecode)" << std::endl;
            }
#endif

            return runPrebuilt(options, target, fs::path(executableDir()) / "runners");
        }

        std::string executableName(const std::string& folderName, bool windows)
        {
            std::string name;

            // A byte of a UTF-8 letter stays: a name in any script is a Linux or Windows file name
            for (const char c : folderName)
            {
                const auto byte = static_cast<unsigned char>(c);
                name += std::isalnum(byte) or byte >= 0x80 or c == '.' or c == '_' or c == '-' ? c : '-';
            }

            // Not hidden, not taken for an option
            const auto start = name.find_first_not_of(".-");

            name = start == std::string::npos ? "game" : name.substr(start);

            // Never one of the folder's own entries, beside it
            if (name == "program" or name == "res" or name == "shader")
                name += "-game";

            if (windows)
            {
                // Windows runs a file by its extension, and the name stays Windows' to take (no trailing dot)
                // (never all of it: it starts with neither a dot nor a dash)
                while (name.back() == '.')
                    name.pop_back();

                name += ".exe";
            }

            return name;
        }

        std::vector<std::string> desktopLinkCommand(const WebToolchain& toolchain, const std::vector<fs::path>& objects, const fs::path& output)
        {
            std::vector<std::string> command = {toolchain.compiler};

            for (const auto& object : objects)
                command.push_back(object.string());

            command.insert(command.end(), toolchain.linkInputs.begin(), toolchain.linkInputs.end());
            command.insert(command.end(), toolchain.linkFlags.begin(), toolchain.linkFlags.end());
            command.insert(command.end(), {"-o", output.string()});

            return command;
        }

        std::string gatherDesktopFolder(const WebToolchain& toolchain, const fs::path& executable, const std::string& name, const fs::path& shipped,
                                        const fs::path& dir)
        {
            const auto folder = dir / "folder";
            std::error_code error;

            fs::remove_all(folder, error);
            fs::create_directories(folder, error);

            if (error)
                return "cannot make " + folder.string() + ": " + error.message();

            fs::copy_file(executable, folder / name, fs::copy_options::overwrite_existing, error);

#ifndef _WIN32
            if (not error)
                fs::permissions(folder / name, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add, error);
#endif

            if (error)
                return "cannot copy " + executable.string() + ": " + error.message();

            // The engine's files where the executable looks for them, beside itself
            for (const auto& pair : toolchain.engineFiles)
            {
                const auto at = pair.rfind('@');

                if (at == std::string::npos)
                    return "an engine file of the record has no destination: " + pair;

                const fs::path source = pair.substr(0, at);
                const auto target = folder / pair.substr(at + 1);

                fs::create_directories(target.parent_path(), error);

                if (not error)
                {
                    if (fs::is_directory(source, error))
                        fs::copy(source, target, fs::copy_options::recursive | fs::copy_options::overwrite_existing, error);
                    else
                        fs::copy_file(source, target, fs::copy_options::overwrite_existing, error);
                }

                if (error)
                    return "cannot copy " + source.string() + ": " + error.message();
            }

            return addProgramAndMarker(shipped, folder);
        }

        std::string keepSaves(const fs::path& out, const std::string& name, const fs::path& folder)
        {
            std::error_code error;

            // Another program's saves are not this one's: they go with the old folder
            if (not fs::exists(out / name, error) or not fs::is_directory(out / "program" / "save", error))
                return "";

            fs::create_directories(folder / "program", error);

            if (not error)
                fs::copy(out / "program" / "save", folder / "program" / "save", fs::copy_options::recursive | fs::copy_options::overwrite_existing, error);

            if (error)
                return "cannot keep the saves of " + out.string() + ": " + error.message();

            return "";
        }

        namespace
        {
            // Before anything is written: the reason alone
            int refuse(const std::string& why)
            {
                std::cout << "Export failed: " << why << std::endl;
                return 1;
            }

            // An export once its program is compiled and the folder to ship is written into <dir>/program. The
            // compiled and the prebuilt exports both start from here
            struct StagedExport
            {
                std::string mainPg, projectPath;
                fs::path folder, out, dir;
                bool keepDir = false;
                VmOptimizationLevel level = VmOptimizationLevel::O3;
                CompiledProgram compiled;

                // The project's title or name, "" without a project: a page's title and a project's executable
                std::string projectName;

                // From here the temp folder holds what went wrong: kept and named
                int failed(const std::string& what) const
                {
                    std::cout << "Export failed: " << what << std::endl;
                    std::cout << "The intermediate files are kept in " << dir.string() << std::endl;
                    return 1;
                }

                // A refusal that leaves nothing to look into: the temp folder goes (kept with --temp)
                int refuseAndClean(const std::string& why) const
                {
                    std::error_code ignored;

                    if (not keepDir)
                        fs::remove_all(dir, ignored);

                    return refuse(why);
                }

                // What the runner runs. A page finds the program at /program and saves in /save/<out's name>/; a
                // desktop program is beside its executable, its saves in program/save/. The names are UTF-8 when
                // `utf8`, as the web and Linux runners compare them; the Windows runner opens narrow (ANSI) paths
                ProgramFacts facts(bool web, bool utf8, int width, int height) const
                {
                    auto nameOf = [utf8](const fs::path& path) { return utf8 ? path.filename().u8string() : path.filename().string(); };

                    const std::string mainName = mainPg.empty() ? "" : nameOf(fs::path(mainPg));

                    ProgramFacts facts;
                    facts.mainPg = mainName.empty() ? "" : (web ? "/program/" : "") + mainName;
                    facts.projectFile = projectPath.empty() ? "" : (web ? "/program/project.sz" : "project.sz");
                    facts.level = static_cast<int>(level);
                    facts.width = width;
                    facts.height = height;
                    facts.saveName = web ? nameOf(out) : "";

                    return facts;
                }

                // The executable named after the program, or the project when it has no main.pg
                std::string executable(bool windows) const
                {
                    return executableName(mainPg.empty() and not projectName.empty() ? projectName : folder.filename().string(), windows);
                }

                // A page's title, in UTF-8: the project's, or the program folder's name
                std::string title() const { return projectName.empty() ? folder.filename().u8string() : projectName; }
            };

            // What both exports share up to the program to ship: the program found, out and --temp checked, the
            // temp folder made, the scripts staged and compiled, <dir>/program written, the project's name read.
            // `beforeWriting` is the export's own last check before the temp folder is made: "" or its refusal.
            // 0 when the program is staged, 1 when the export stopped (what failed printed)
            int stageExport(const RunnerOptions& options, Target target, exporter::Steps& steps, const std::function<std::string()>& beforeWriting,
                             StagedExport& staged)
            {
                const bool web = target == Target::Web;
                const auto facts = factsOf(target);
                const std::string flag = web ? "--export-web" : "--export";

                std::string error;

                if (not resolveProgram(options.script, staged.mainPg, staged.projectPath, error))
                    return refuse(error);

                staged.folder = fs::path(staged.mainPg.empty() ? staged.projectPath : staged.mainPg).parent_path();
                staged.out = folderPath(web ? options.exportWeb : options.exportDesktop);

                if (const auto refusal = exporter::reusableDirRefusal(staged.out, facts.marker, flag); not refusal.empty())
                    return refuse(refusal);

                staged.keepDir = not options.tempDir.empty();
                auto& dir = staged.dir;
                dir = staged.keepDir ? folderPath(options.tempDir) : fs::path();

                if (staged.keepDir)
                    if (const auto refusal = exporter::reusableDirRefusal(dir, facts.tempMarker, "--temp"); not refusal.empty())
                        return refuse(refusal);

                if (const auto refusal = beforeWriting(); not refusal.empty())
                    return refuse(refusal);

                try
                {
                    if (staged.keepDir)
                        exporter::prepareReusableDir(dir, tempFiles, facts.tempMarker, "columba " + flag + " --temp: its files are rewritten by each export");
                    else
                        dir = exporter::makeTempDir(web ? "columba_web_" : "columba_export_");
                }
                catch (const std::exception& e)
                {
                    return refuse(std::string("no temporary folder (") + e.what() + ")");
                }

                const auto scripts = programScripts(staged.folder, staged.out, dir);

                if (const auto failure = stageSources(staged.folder, scripts, dir / "stage"); not failure.empty())
                    return staged.failed(failure);

                staged.level = options.level.value_or(VmOptimizationLevel::O3);
                staged.compiled = compileScripts(dir / "stage", scripts, staged.level, dir, facts.allowsOs);

                if (not staged.compiled.error.empty())
                    return staged.refuseAndClean(staged.compiled.error);

                steps.done("compiled " + std::to_string(staged.compiled.files.size()) + " scripts and " + std::to_string(staged.compiled.handlers.size())
                           + " handler programs at O" + std::to_string(static_cast<int>(staged.level)));

                for (const auto& skipped : staged.compiled.skipped)
                    steps.done("no handler program for " + skipped);

                if (const auto failure = writeShippedProgram(staged.folder, staged.out, dir, staged.compiled, dir); not failure.empty())
                    return staged.failed(failure);

                steps.done("wrote the program to ship into " + (dir / "program").string());

                if (not staged.projectPath.empty())
                {
                    ProjectFile project;
                    std::vector<std::string> errors;

                    if (readProjectFile(staged.projectPath, project, errors))
                        staged.projectName = not project.title.empty() ? project.title : project.name;
                }

                return 0;
            }

            // The gathered folder installed at out, the temp folder removed (kept with --temp), then the lines every
            // export ends with but its natives': `kind` names the export in the first. 0 or 1 (what failed printed)
            // With `tarGzOf` (the name of the runner in it) the folder is written as <out>.tar.gz instead
            int installExport(const StagedExport& staged, const fs::path& built, exporter::Steps& steps, const std::string& kind,
                              const std::string& tarGzOf = "")
            {
                const fs::path archive = staged.out.string() + ".tar.gz";

                if (not tarGzOf.empty())
                {
                    std::error_code ignored;
                    fs::remove(archive, ignored);

                    if (const auto failure = writeTarGz(built, staged.out.filename().generic_u8string(), archive, tarGzOf); not failure.empty())
                        return staged.failed(failure);

                    steps.done("wrote " + archive.string());
                }
                else if (const auto failure = exporter::installFolder(built, staged.out); not failure.empty())
                    return staged.failed(failure);
                else
                    steps.done("installed " + staged.out.string());

                std::error_code ignored;

                if (not staged.keepDir)
                    fs::remove_all(staged.dir, ignored);

                if (tarGzOf.empty())
                    std::cout << "Exported " << staged.out.string() << " (" << kind << ")" << std::endl;
                else
                    std::cout << "Exported " << archive.string() << " (" << kind << "): unpack it on Linux" << std::endl;

                std::cout << staged.compiled.files.size() << " scripts and " << staged.compiled.handlers.size() << " handler programs compiled" << std::endl;

                if (staged.keepDir)
                    std::cout << "The intermediate files are in " << staged.dir.string() << std::endl;

                return 0;
            }

            // <dir>/folder from the prebuilt runner's folder: its files but its record, its executable renamed to
            // `name` (executable on a Linux target), then the shipped program and the marker. "" or what failed
            std::string gatherPrebuiltFolder(const fs::path& runner, const std::string& target, const std::string& name, const fs::path& shipped,
                                             const fs::path& dir)
            {
                const auto folder = dir / "folder";
                const std::string runnerName = target == "windows" ? "columba-runner.exe" : "columba-runner";
                std::error_code error;

                fs::remove_all(folder, error);
                fs::create_directories(folder, error);

                if (error)
                    return "cannot make " + folder.string() + ": " + error.message();

                for (auto it = fs::directory_iterator(runner, error); not error and it != fs::directory_iterator(); it.increment(error))
                {
                    const auto entry = it->path().filename();

                    if (entry == "runner.sz")
                        continue;

                    fs::copy(it->path(), folder / (entry == runnerName ? fs::path(name) : entry),
                             fs::copy_options::recursive | fs::copy_options::overwrite_existing, error);

                    if (error)
                        return "cannot copy " + it->path().string() + ": " + error.message();
                }

                if (error)
                    return "cannot read " + runner.string() + ": " + error.message();

                if (not fs::is_regular_file(folder / name, error))
                    return "the runner has no " + runnerName + " in " + runner.string() + ": download columba again, or rebuild the runners";

                // A Linux runner made on Windows gets its bit from the archive instead
                if (target == "linux")
                    fs::permissions(folder / name, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add, error);

                if (error)
                    return "cannot make " + (folder / name).string() + " executable: " + error.message();

                return addProgramAndMarker(shipped, folder);
            }

            // <dir>/page from the prebuilt web runner's folder: its three files, the shipped program packed beside
            // them, index.html from its template stamped over the four. "" or what failed
            std::string gatherPrebuiltPage(const fs::path& runner, const std::string& title, bool threads, const fs::path& shipped, const fs::path& dir)
            {
                const auto page = dir / "page";
                std::error_code error;

                fs::remove_all(page, error);
                fs::create_directories(page, error);

                for (const char* name : {"columba.js", "columba.wasm", "columba.data"})
                    if (not error)
                        fs::copy_file(runner / name, page / name, fs::copy_options::overwrite_existing, error);

                // The runner's third-party notices go with the page, as they go with a desktop folder
                std::error_code absent;

                if (not error and fs::is_regular_file(runner / "THIRD-PARTY.md", absent))
                    fs::copy_file(runner / "THIRD-PARTY.md", page / "THIRD-PARTY.md", fs::copy_options::overwrite_existing, error);

                if (error)
                    return "cannot gather the page in " + page.string() + ": " + error.message();

                if (const auto failure = writeProgramPack(shipped, page / "program.pack"); not failure.empty())
                    return failure;

                const auto templatePath = runner / "index.html.in";
                const auto pageTemplate = readText(templatePath);

                if (pageTemplate.empty())
                    return "cannot read the page template " + templatePath.string();

                const auto stamp = filesStamp({page / "columba.js", page / "columba.wasm", page / "columba.data", page / "program.pack"});

                std::ofstream file(page / "index.html", std::ios::trunc);
                file << pageSource(pageTemplate, title, stamp, threads, "program.pack");

                std::ofstream marker(page / factsOf(Target::Web).marker, std::ios::trunc);
                marker << "columba --export-web: this folder is rewritten by each export\n";

                if (not file or not marker)
                    return "cannot write " + (page / "index.html").string();

                return "";
            }
        }

        // Both exports: what is shared, and where the targets part
        int exportTo(const RunnerOptions& options, Target target, const std::string& tree);

        int runDesktop(const RunnerOptions& options, const std::string& tree)
        {
#if not defined(__linux__) and not defined(_WIN32)
            (void)options;
            (void)tree;
            std::cout << "Export failed: --export is for Linux and Windows builds for now" << std::endl;
            return 1;
#else
            return exportTo(options, Target::Desktop, tree);
#endif
        }

        int run(const RunnerOptions& options, const std::string& threadsTree, const std::string& noThreadsTree)
        {
            return exportTo(options, Target::Web, options.noThreads ? noThreadsTree : threadsTree);
        }

        int exportTo(const RunnerOptions& options, Target target, const std::string& tree)
        {
            const bool web = target == Target::Web;
            const auto facts = factsOf(target);

            exporter::Steps steps(options.verbose, web ? "export-web" : "export");
            const bool threads = web ? not options.noThreads : true;

            WebToolchain toolchain;

            auto readToolchain = [&]() -> std::string {
                std::string error;

                if (not readToolchainRecord(tree, facts.record, toolchain, error))
                    return error;

                if (toolchain.threads != threads)
                    return tree + " is configured " + (toolchain.threads ? "with" : "without") + " threads: run cmake -DWEB_THREADS="
                           + (threads ? "ON" : "OFF") + " . and make " + facts.runner + " in it";

                steps.done("read the toolchain of " + tree);
                return "";
            };

            StagedExport staged;

            if (stageExport(options, target, steps, readToolchain, staged) != 0)
                return 1;

            const auto& dir = staged.dir;
            const auto& compiled = staged.compiled;

            // program.cpp, then natives.cpp when a native got C++
            std::vector<fs::path> sources = {dir / "program.cpp"};

            {
                const auto program = staged.facts(web, web or hostTarget() != "windows", options.width, options.height);

                std::ofstream file(dir / "program.cpp", std::ios::trunc);
                file << programSource({program.mainPg.c_str(), program.projectFile.c_str(), program.level, program.width, program.height,
                                       program.saveName.c_str()});

                if (not file)
                    return staged.failed("cannot write " + (dir / "program.cpp").string());
            }

            const bool hasCompiledNatives = std::any_of(compiled.outcomes.begin(), compiled.outcomes.end(),
                [](const NativeOutcome& outcome) { return outcome.compiled(); });

            if (hasCompiledNatives)
            {
#ifdef COLUMBA_WEB_EXPORT
                const std::vector<std::string> generator = {COLUMBA_BOOTSTRAP, COLUMBA_GEN_NATIVES, (dir / "natives.sz").string(),
                                                            (dir / "natives.cpp").string(), "export"};

                if (const auto failure = exporter::runStep(generator, "the natives generator"); not failure.empty())
                    return staged.failed(failure);

                steps.done("generated the natives' C++ into " + (dir / "natives.cpp").string(), generator);
                sources.push_back(dir / "natives.cpp");
#endif
            }

            std::vector<fs::path> objects;
            std::vector<fs::path> headers;
            const std::string compilerName = fs::path(toolchain.compiler).filename().string();

            for (const auto& source : sources)
            {
                auto object = source;
                auto depfile = source;
                object.replace_extension(".o");
                depfile.replace_extension(".d");

                const auto command = compileCommand(toolchain, source, object, depfile);

                if (const auto failure = exporter::runStep(command, compilerName); not failure.empty())
                    return staged.failed(failure);

                steps.done("compiled " + source.filename().string(), command);
                objects.push_back(object);

                for (auto& header : exporter::depfileHeaders(readText(depfile)))
                    headers.push_back(std::move(header));
            }

            // What the compile read must be what the libraries were built from
            std::error_code self;
            const auto columba = exporter::runningExecutable(self);
            const auto stale = staleEngineReason(toolchain.linkInputs, fs::path(tree) / "export" / facts.stamp, headers, tree, columba, facts.runner);

            if (not stale.empty())
                return staged.refuseAndClean(stale);

            steps.done("the tree's libraries are newer than the " + std::to_string(headers.size()) + " headers the compile read");

            fs::path built;

            if (web)
            {
                const auto link = linkCommand(toolchain, objects, dir / "program", dir / "columba.js");

                if (const auto failure = exporter::runStep(link, "the linker"); not failure.empty())
                    return staged.failed(failure);

                steps.done("linked " + (dir / "columba.js").string(), link);

                // The page from its template, the three files stamped. A columba built without its tree (a release)
                // never takes this path, and has no template to read
#ifdef COLUMBA_WEB_EXPORT
                const auto templatePath = fs::path(PG_SOURCE_DIR) / "examples" / "Columba" / "web" / "index.html.in";
#else
                const fs::path templatePath;
#endif
                const auto pageTemplate = readText(templatePath);

                if (pageTemplate.empty())
                    return staged.failed("cannot read the page template " + templatePath.string());

                built = dir / "page";
                std::error_code fsError;

                fs::remove_all(built, fsError);
                fs::create_directories(built, fsError);

                for (const char* name : {"columba.js", "columba.wasm", "columba.data"})
                    if (not fsError)
                        fs::copy_file(dir / name, built / name, fs::copy_options::overwrite_existing, fsError);

                if (fsError)
                    return staged.failed("cannot gather the page in " + built.string() + ": " + fsError.message());

                std::ofstream file(built / "index.html", std::ios::trunc);
                file << pageSource(pageTemplate, staged.title(), pageStamp(built / "columba.js", built / "columba.wasm", built / "columba.data"), threads);

                std::ofstream marker(built / facts.marker, std::ios::trunc);
                marker << "columba --export-web: this folder is rewritten by each export\n";

                if (not file or not marker)
                    return staged.failed("cannot write " + (built / "index.html").string());
            }
            else
            {
                const std::string name = staged.executable(hostTarget() == "windows");
#ifdef _WIN32
                const auto linked = dir / "linked.exe";   // the linker adds .exe to a name without it
#else
                const auto linked = dir / "linked";
#endif
                const auto link = desktopLinkCommand(toolchain, objects, linked);

                if (const auto failure = exporter::runStep(link, "the linker"); not failure.empty())
                    return staged.failed(failure);

                steps.done("linked " + linked.string(), link);

                if (const auto failure = gatherDesktopFolder(toolchain, linked, name, dir / "program", dir); not failure.empty())
                    return staged.failed(failure);

                built = dir / "folder";

                // The saves of the same program go on in the new folder
                if (const auto failure = keepSaves(staged.out, name, built); not failure.empty())
                    return staged.failed(failure);

                steps.done("gathered " + built.string());
            }

            if (installExport(staged, built, steps, web ? (threads ? "threads" : "no threads") : "desktop") != 0)
                return 1;

            printOutcomes(compiled.outcomes);

            return 0;
        }

        int runPrebuilt(const RunnerOptions& options, const std::string& target, const fs::path& runnersDir)
        {
            const bool web = target == "web" or target == "web-nothreads";

            exporter::Steps steps(options.verbose, web ? "export-web" : "export");

            RunnerRecord record;

            // A missing, foreign or outdated runner is refused before anything is written
            auto findTheRunner = [&]() -> std::string {
                if (const auto refusal = findRunner(runnersDir, target, COLUMBA_BUILD_ID, record); not refusal.empty())
                    return refusal;

                // A page template older than the pack would make a page that never fetches the program
                const auto pageTemplate = runnersDir / target / "index.html.in";

                if (web and readText(pageTemplate).find("@PROGRAM_PACK@") == std::string::npos)
                    return "the page template " + pageTemplate.string() + " does not load program.pack: rebuild the web runners";

                steps.done("found the " + target + " runner in " + (runnersDir / target).string() + ", built from " + record.commit);
                return "";
            };

            StagedExport staged;

            if (stageExport(options, web ? Target::Web : Target::Desktop, steps, findTheRunner, staged) != 0)
                return 1;

            const auto shipped = staged.dir / "program";
            const auto runner = runnersDir / target;

            // The files the export writes for the runner are never the program's own
            for (const char* own : {"program.sz", "program.pack"})
            {
                std::error_code error;

                if ((web or std::string(own) == "program.sz") and fs::exists(shipped / own, error))
                    return staged.refuseAndClean(std::string("the program has its own ") + own + ", which the export writes: rename it");
            }

            {
                // Binary: written on Windows in text mode, the facts would have CRLF line ends, which the Linux and
                // web runners do not read
                std::ofstream file(shipped / "program.sz", std::ios::binary | std::ios::trunc);
                file << programFactsText(staged.facts(web, target != "windows", options.width, options.height));

                if (not file)
                    return staged.failed("cannot write " + (shipped / "program.sz").string());
            }

            steps.done("wrote the program's facts into " + (shipped / "program.sz").string());

            fs::path built;
            std::string tarGzOf;

            if (web)
            {
                if (const auto failure = gatherPrebuiltPage(runner, staged.title(), target == "web", shipped, staged.dir); not failure.empty())
                    return staged.failed(failure);

                built = staged.dir / "page";
            }
            else
            {
                const std::string name = staged.executable(target == "windows");

                if (const auto failure = gatherPrebuiltFolder(runner, target, name, shipped, staged.dir); not failure.empty())
                    return staged.failed(failure);

                built = staged.dir / "folder";

                // A Linux folder made on Windows is an archive: there is no folder to keep saves from
                if (exportsAsTarGz(hostTarget(), target))
                    tarGzOf = name;
                // The saves of the same program go on in the new folder, whichever runner wrote the old one
                else if (const auto failure = keepSaves(staged.out, name, built); not failure.empty())
                    return staged.failed(failure);
            }

            steps.done("gathered " + built.string());

            if (installExport(staged, built, steps, target + ", prebuilt runner", tarGzOf) != 0)
                return 1;

            // Last, where they are seen: no native was compiled, each runs as bytecode
            for (const auto& outcome : staged.compiled.outcomes)
                std::cout << "native fun '" << outcome.name << "' runs as bytecode (prebuilt runner)" << std::endl;

            return 0;
        }

        std::string hostTarget()
        {
#ifdef _WIN32
            return "windows";
#else
            return "linux";
#endif
        }

        bool exportsAsTarGz(const std::string& host, const std::string& target)
        {
            return host == "windows" and target == "linux";
        }

        std::string findRunner(const fs::path& runnersDir, const std::string& target, const std::string& buildId, RunnerRecord& out)
        {
            // The windows runner cannot be built on Linux: the hint names where it comes from
            const std::string missing = "no " + target + " runner in " + runnersDir.string() +
                                        (target == "windows"
                                             ? ": the windows runner is built on Windows (make ColumbaRunners in a MinGW tree), or comes with the downloaded columba"
                                             : ": download columba again, or run make ColumbaRunners (desktop) / make ColumbaWebRunners (web) in the tree");

            const auto path = runnersDir / target / "runner.sz";
            std::error_code fsError;

            if (not fs::is_regular_file(path, fsError))
                return missing;

            // Read only: a serializer that saves would write the file back
            Serializer serializer(false);
            serializer.setFile(path.string());

            if (serializer.getSerializedMap().count("runner") == 0)
                return missing;

            out = serializer.deserializeObject<RunnerRecord>("runner");

            // A record that names another target or no build is damaged, as good as missing
            if (out.buildId.empty() or out.target != target)
                return missing;

            if (out.buildId != buildId)
                return "the " + target + " runner was built from " + out.commit + ", this columba from " + COLUMBA_BUILD_COMMIT +
                       ": they do not read the same bytecode; download them together, or rebuild the runners";

            return "";
        }
    }
}
