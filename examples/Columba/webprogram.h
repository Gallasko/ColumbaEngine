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
}
