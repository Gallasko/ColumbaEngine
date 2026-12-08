#include "webprogram.h"

#include <vector>

namespace pg
{
    bool prepareWebRun(const WebProgram& program, RunnerOptions& options, std::string& mainPg, std::optional<ProjectFile>& project,
                       std::string& error)
    {
        options.width = program.width;
        options.height = program.height;
        options.sizeGiven = false;

        if (program.level >= 0)
            options.level = static_cast<VmOptimizationLevel>(program.level);
        else
            options.level.reset();

        options.saveName = program.saveName ? program.saveName : "";

        // A page has no files to watch, and no folder it was started from but the program's
        options.watch = false;
        options.launchFolder = "/program";

        mainPg = program.mainPg ? program.mainPg : "";

        project.reset();

        const std::string projectFile = program.projectFile ? program.projectFile : "";

        if (projectFile.empty())
            return true;

        ProjectFile read;
        std::vector<std::string> errors;

        if (not readProjectFile(projectFile, read, errors))
        {
            const std::string line = errors.empty() ? "cannot be read" : errors.front();

            error = line.rfind("project.sz", 0) == 0 ? line : "project.sz: " + line;
            return false;
        }

        options.width = read.width;
        options.height = read.height;

        project = read;
        return true;
    }
}
