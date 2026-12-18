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
    namespace programexport
    {
        // columba --export-web makes a page, columba --export a desktop folder: the same exporter
        enum class Target { Web, Desktop };

        // What differs between the targets, the rest is shared
        struct TargetFacts
        {
            const char* record;       // the toolchain record in <tree>/export
            const char* stamp;        // touched when its runner is built, in <tree>/export
            const char* runner;       // the target that builds them
            const char* marker;       // in an export of it
            const char* tempMarker;   // in a --temp folder of it
            bool allowsOs;            // a program of it may import os
        };

        TargetFacts factsOf(Target target);

        // The record runner.sz of a prebuilt runner: the system it is for, the build identity and commit of the
        // columba it was built with, and whether it is the web runner with threads
        struct RunnerRecord
        {
            std::string target, buildId, commit;
            bool threads = false;

            inline static std::string getType() { return "RunnerRecord"; }
        };

        // "linux" or "windows": the system this columba runs on
        std::string hostTarget();

        // Whether an export made on `host` for `target` is a .tar.gz: a Linux folder made on Windows, as NTFS cannot
        // keep the executable bit of its runner
        bool exportsAsTarGz(const std::string& host, const std::string& target);

        // The runner folder runnersDir/<target>, its record read and its build identity checked against `buildId`.
        // "" or the refusal line, which names the target and what to do
        std::string findRunner(const std::filesystem::path& runnersDir, const std::string& target, const std::string& buildId,
                               RunnerRecord& out);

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

            // Each function that cannot be a handler (it uses a variable of its file), with why: --verbose names them
            std::vector<std::string> skipped;

            // "" when every script compiled
            std::string error;
        };

        // Each script of the stage compiled as a hook is (the runner's modules, a `sys` module, `os` only when
        // allowsOs), with the stage as the current folder, and the hook program of each function of it that can be
        // a handler. Writes natives.sz (every typed native) into dir, nothing into the stage
        CompiledProgram compileScripts(const std::filesystem::path& stage, const std::vector<std::filesystem::path>& scripts,
                                       VmOptimizationLevel level, const std::filesystem::path& dir, bool allowsOs = false);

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

        // A folder as given, absolute and normal, without a trailing slash: "page/" and "." name a folder of their own
        std::filesystem::path folderPath(const std::string& given);

        // "" when every library and the tree's stamp (written when `make <runner>` ends) are there, and every header
        // the export's compile read is older than the stamp and than `columba` (the compiler of the bytecode).
        // Otherwise the line telling what to build: `runner` in `tree`, or Columba
        std::string staleEngineReason(const std::vector<std::string>& libraries, const std::filesystem::path& stamp,
                                      const std::vector<std::filesystem::path>& headers, const std::string& tree,
                                      const std::filesystem::path& columba, const std::string& runner = "ColumbaWebRunner");

        // 12 hex digits of aot::hashOf over the three files' bytes, in order: a new .wasm never meets an old .js
        std::string pageStamp(const std::filesystem::path& js, const std::filesystem::path& wasm, const std::filesystem::path& data);

        // The stamp over any number of files, in order (pageStamp's three-file form calls it)
        std::string filesStamp(const std::vector<std::filesystem::path>& files);

        // The shipped folder as one file the page unpacks under /program: "columba-pack 1\n", then one
        // "<relative path>\n<size>\n" per file (sorted, '/' separators), then "\n", then every file's bytes in that order.
        // "" or what failed; a path holding '\n' is refused
        std::string writeProgramPack(const std::filesystem::path& shipped, const std::filesystem::path& pack);

        // The reverse, into `out`: (relative path, bytes) per file. "" or what is wrong with the file
        std::string readProgramPack(const std::filesystem::path& pack, std::vector<std::pair<std::string, std::string>>& out);

        // The page template with @TITLE@ (as text), @STAMP@, @NEEDS_THREADS@ (true/false) and @PROGRAM_PACK@ (the
        // quoted file name of the pack, '' for a linked page) filled. `programPack` is "" or "program.pack"
        std::string pageSource(const std::string& pageTemplate, const std::string& title, const std::string& stamp, bool threads,
                               const std::string& programPack = "");

        // The whole export: with the trees this columba was configured with when it has the target's toolchain
        // (and --prebuilt is not given), otherwise with the prebuilt runners beside it. 0 written, 1 not (what
        // failed printed)
        int run(const RunnerOptions& options);

        // The same with the two web trees given
        int run(const RunnerOptions& options, const std::string& threadsTree, const std::string& noThreadsTree);

        // columba --export: the desktop folder, with the toolchain of `tree` (this columba's own build tree)
        int runDesktop(const RunnerOptions& options, const std::string& tree);

        // The executable's name: every character but [A-Za-z0-9._-] made '-', none of '.' or '-' at the start;
        // "game" when nothing is left. For a Windows target, its trailing dots dropped and ".exe" added
        std::string executableName(const std::string& folderName, bool windows);

        // The export with the prebuilt runner of runnersDir/<target> (target is "linux", "windows", "web" or
        // "web-nothreads"): the program compiled to bytecode and its facts written to program.sz, nothing compiled
        // nor linked, every native run as bytecode. 0 written, 1 not (what failed printed)
        int runPrebuilt(const RunnerOptions& options, const std::string& target, const std::filesystem::path& runnersDir);

        // c++ linking the objects with the record's inputs and flags into output
        std::vector<std::string> desktopLinkCommand(const WebToolchain& toolchain, const std::vector<std::filesystem::path>& objects,
                                                    const std::filesystem::path& output);

        // <dir>/folder: the executable as `name`, each of engineFiles' "src@dst" copied to dst (a file or a whole
        // folder), `shipped` copied to program/, the marker .columba_export. "" or what failed
        std::string gatherDesktopFolder(const WebToolchain& toolchain, const std::filesystem::path& executable, const std::string& name,
                                        const std::filesystem::path& shipped, const std::filesystem::path& dir);

        // <out>/program/save copied into <folder>/program/save when <out>/<name> exists (the same program); nothing
        // otherwise. "" or what failed
        std::string keepSaves(const std::filesystem::path& out, const std::string& name, const std::filesystem::path& folder);
    }
}
