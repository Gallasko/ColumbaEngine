#pragma once

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"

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
    }
}
