#pragma once

#include <optional>
#include <string>

#include "runneroptions.h"

#include "Project/projectfile.h"

namespace pg
{
    /** @brief What an exported page runs, written by columba --export-web into its program.cpp */
    struct WebProgram
    {
        /** @brief "/program/main.pg", or "" when a project.sz runs alone */
        const char* mainPg;

        /** @brief "/program/project.sz", or "" */
        const char* projectFile;

        /** @brief A VmOptimizationLevel, or -1 for the runner's default */
        int level;

        /** @brief The window before the page resizes it */
        int width, height;

        /** @brief The output folder's name: the program saves in /save/<saveName>/ */
        const char* saveName;
    };

    /** @brief Defined by the generated program.cpp, read by the web main */
    extern const WebProgram columbaWebProgram;

    /**
     * @brief The runner's options, main.pg and project for an exported program, as main.cpp makes them from a command line
     *
     * Size, level and save folder from `program`, no file watch, launchFolder "/program". A project.sz is read
     * here, its size taken. False and the reason in `error` (starting with "project.sz") when the project is wrong.
     */
    bool prepareWebRun(const WebProgram& program, RunnerOptions& options, std::string& mainPg, std::optional<ProjectFile>& project,
                       std::string& error);

    /**
     * @brief The same for an exported desktop program (columba --export)
     *
     * program.mainPg and projectFile are relative to <exeDir>/program ("main.pg", ""); `args` are the command line's
     * words after the executable, `cwd` the folder it was started from (main.pg's launchFolder). No file watch, saves
     * in <exeDir>/program/save (saveName empty).
     */
    bool prepareDesktopRun(const WebProgram& program, const std::string& exeDir, const std::string& cwd, const std::vector<std::string>& args,
                           RunnerOptions& options, std::string& mainPg, std::optional<ProjectFile>& project, std::string& error);

    /**
     * @brief What a prebuilt runner runs: the same facts as WebProgram, read from program/program.sz
     *
     * A runner that is not linked with the program's settings finds them in this file, which the export writes.
     */
    struct ProgramFacts
    {
        /** @brief "main.pg" (desktop) or "/program/main.pg" (web), "" for a project alone */
        std::string mainPg;

        /** @brief "project.sz" or "/program/project.sz", or "" */
        std::string projectFile;

        /** @brief A VmOptimizationLevel, or -1 for the runner's default */
        int level = -1;

        /** @brief The window before the program resizes it */
        int width = 1280, height = 720;

        /** @brief Web only: the program saves in /save/<saveName>/, "" on the desktop */
        std::string saveName;

        inline static std::string getType() { return "ProgramFacts"; }
    };

    /** @brief The text of the program.sz file for `facts`, the whole file */
    std::string programFactsText(const ProgramFacts& facts);

    /** @brief Read the facts from `path`. False, and "<path>: no program facts" in `error`, when the file is missing or holds none */
    bool readProgramFacts(const std::string& path, ProgramFacts& out, std::string& error);
}
