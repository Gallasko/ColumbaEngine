#pragma once

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"

#include "runneroptions.h"
#include "webprogram.h"
#include "webtoolchain.h"

namespace pg
{
    /**
     * columba --export-web <out> main.pg: the program as a web page, its natives compiled to wasm and linked with
     * the runner of a web build tree (ColumbaWebRunner, its record export/columba_web_toolchain.sz). The page holds
     * the program's bytecode and assets, no source: every script and every hook program of a function that can be
     * a handler is compiled here.
     */
    namespace webexport
    {
        // Every .pg under folder, recursively, relative to it and sorted; none under folder/save, `out` or `temp`
        // (either may be empty)
        std::vector<std::filesystem::path> programScripts(const std::filesystem::path& folder, const std::filesystem::path& out,
                                                          const std::filesystem::path& temp);

        // The scripts (relative to folder) copied into stage at the same paths, and nothing else: no .pgc of the
        // folder is ever read by the compile. "" or what failed
        std::string stageSources(const std::filesystem::path& folder, const std::vector<std::filesystem::path>& scripts,
                                 const std::filesystem::path& stage);

        struct CompiledProgram
        {
            // Once per (name, hash, file)
            std::vector<NativeOutcome> outcomes;

            // "hooks/a.pgc" -> its bytecode
            std::vector<std::pair<std::string, std::vector<char>>> files;

            // precompiledHandlerPath -> the hook program's bytecode
            std::vector<std::pair<std::string, std::vector<char>>> handlers;

            // "" when every script compiled
            std::string error;
        };

        // Each script of the stage compiled as a hook is (the runner's modules, a `sys` module, no `os`), with the
        // stage as the current folder, and the hook program of each function of it that can be a handler. Writes
        // natives.sz (every typed native) into dir, nothing into the stage
        CompiledProgram compileScripts(const std::filesystem::path& stage, const std::vector<std::filesystem::path>& scripts,
                                       VmOptimizationLevel level, const std::filesystem::path& dir);

        // <dir>/program, what the page packs at /program: the folder's files but its .pg, .pgc, save/, `out` and `temp`,
        // then the compiled files and handler programs at their paths. "" or what failed
        std::string writeShippedProgram(const std::filesystem::path& folder, const std::filesystem::path& out,
                                        const std::filesystem::path& temp, const CompiledProgram& compiled,
                                        const std::filesystem::path& dir);

        // program.cpp: #include "webprogram.h" and the definition of pg::columbaWebProgram
        std::string programSource(const WebProgram& program);

        // em++ compiling source into object, the headers it read written to depfile (-MMD)
        std::vector<std::string> compileCommand(const WebToolchain& toolchain, const std::filesystem::path& source,
                                                const std::filesystem::path& object, const std::filesystem::path& depfile);

        // em++ linking the objects with the tree's libraries into output (<temp>/columba.js, .wasm and .data beside it):
        // the engine's files packed at /engine, `shipped` at /program
        std::vector<std::string> linkCommand(const WebToolchain& toolchain, const std::vector<std::filesystem::path>& objects,
                                             const std::filesystem::path& shipped, const std::filesystem::path& output);

        // "" when every library is there and every header is older than the oldest of them: each library was built
        // from the headers the export's compile read. Otherwise the line telling to make ColumbaWebRunner in `tree`.
        // The runner's archive may be older than its engine's (it is not remade when its objects did not change)
        std::string staleEngineReason(const std::vector<std::string>& libraries, const std::vector<std::filesystem::path>& headers,
                                      const std::string& tree);

        // 12 hex digits of aot::hashOf over the three files' bytes, in order: a new .wasm never meets an old .js
        std::string pageStamp(const std::filesystem::path& js, const std::filesystem::path& wasm, const std::filesystem::path& data);

        // The page template with @TITLE@ (as text), @STAMP@ and @NEEDS_THREADS@ (true/false) filled
        std::string pageSource(const std::string& pageTemplate, const std::string& title, const std::string& stamp, bool threads);

        // The whole export with the trees this columba was configured with: 0 written, 1 not (what failed printed)
        int run(const RunnerOptions& options);

        // The same with the two web trees given
        int run(const RunnerOptions& options, const std::string& threadsTree, const std::string& noThreadsTree);
    }
}
