#pragma once

#include <optional>
#include <string>
#include <vector>

#include "ECS/entitysystem.h"

namespace pg
{
    /** @brief What `columba [options] <main.pg>` was asked to do */
    struct RunnerOptions
    {
        /** @brief The script as given, not yet made absolute */
        std::string script;

        int width = 1280;
        int height = 720;

        /** @brief --width or --height was given: it wins over the project's size */
        bool sizeGiven = false;

        /** @brief None: the engine's default level */
        std::optional<VmOptimizationLevel> level;

        /** @brief --no-watch: do not reload changed scripts */
        bool watch = true;

        /** @brief --quit-after S: close the window after S seconds, 0 = never (for tests) */
        double quitAfter = 0.0;

        /** @brief The words that follow the script on the command line; the program reads them as `args` */
        std::vector<std::string> programArgs;

        /** @brief The folder columba was started from, which the program reads as `launchFolder`; a relative path in `args` is relative to this folder */
        std::string launchFolder;

        /** @brief An exported page's save folder, /save/<saveName>/; empty on the desktop (save/ beside the program) */
        std::string saveName;

        /** @brief --export-web <out>: write the program as a web page into this folder instead of running it */
        std::string exportWeb;

        /** @brief --export <out>: write the program as a desktop folder instead of running it */
        std::string exportDesktop;

        /** @brief --target linux|windows, with --export: the system the program is for; empty means the system columba runs on */
        std::string target;

        /** @brief --prebuilt, with --export or --export-web: link nothing, use the runner found in runners/<target> */
        bool prebuilt = false;

        /** @brief --no-threads: link with the web tree without threads (a page for any host and any frame) */
        bool noThreads = false;

        /** @brief --temp <dir>: the export's intermediate files there, kept */
        std::string tempDir;

        /** @brief The browser playground's run (its web main sets it, no switch): errors and the bytecode go out as @pg: lines, a failure stops the program */
        bool playground = false;

        /** @brief --verbose: each step of the export, with its time and command */
        bool verbose = false;
    };

    /** @brief Fill `out` from the command line; false and a one-line message in `error` when it is wrong */
    bool parseRunnerOptions(int argc, char** argv, RunnerOptions& out, std::string& error);

    /**
     * @brief What `given` (a main.pg or a program folder) runs: absolute paths of its main.pg and of the project.sz beside it.
     *
     * A folder needs a main.pg, a project.sz or both; a missing one is left empty. False and a one-line message in `error`
     * when there is nothing to run.
     */
    bool resolveProgram(const std::string& given, std::string& mainPg, std::string& projectFile, std::string& error);

    /** @brief The usage text */
    std::string runnerUsage();
}
