#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <system_error>

#include "application.h"
#include "runneroptions.h"
#include "programexport.h"

#include "Files/enginepaths.h"
#include "Project/projectfile.h"

namespace fs = std::filesystem;

// columba [options] <main.pg>: open a window and run a PgScript program
int main(int argc, char *argv[])
{
    std::ios_base::sync_with_stdio(false);

    pg::RunnerOptions options;
    std::string error;

    if (not pg::parseRunnerOptions(argc, argv, options, error))
    {
        std::cerr << "columba: " << error << "\n" << pg::runnerUsage();
        return 2;
    }

    // --export or --export-web: the program written as a desktop folder or a web page, no window opened
    if (not options.exportWeb.empty() or not options.exportDesktop.empty())
        return pg::programexport::run(options);

    std::error_code fsError;
    const fs::path cwd = fs::current_path(fsError);

    std::string mainPg, projectPath;

    if (not pg::resolveProgram(options.script, mainPg, projectPath, error))
    {
        std::cerr << "columba: " << error << "\n";
        return 1;
    }

    // A project is read before the window opens: a wrong one opens no window
    std::optional<pg::ProjectFile> project;

    if (not projectPath.empty())
    {
        pg::ProjectFile read;
        std::vector<std::string> errors;

        if (not pg::readProjectFile(projectPath, read, errors))
        {
            for (const auto& line : errors)
                std::cerr << "columba: " << (line.rfind("project.sz:", 0) == 0 ? "" : "project.sz: ") << line << "\n";

            return 1;
        }

        if (not options.sizeGiven)
        {
            options.width = read.width;
            options.height = read.height;
        }

        project = read;
    }

    const fs::path programFolder = fs::path(mainPg.empty() ? projectPath : mainPg).parent_path();

    const std::string exeDir = pg::executableDir();
    // The runner's own font tells its engine folder from another engine tree (the repo root has res/ and shader/ too)
    const std::string engineRoot = pg::findEngineRoot(exeDir, cwd.string(), pg::defaultFontPath);

    if (engineRoot.empty())
    {
        std::cerr << "columba: engine files (res/logManager.pg, " << pg::defaultFontPath << ", shader/) not found next to " << (exeDir.empty() ? std::string("the binary") : exeDir) << " or in " << cwd.string() << "\n";
        return 1;
    }

    // A program argument naming a file is relative to where columba was started: main.pg reads that folder as launchFolder
    options.launchFolder = cwd.string();

    // The program's paths (textures, fonts, files, hook scripts) are relative to its own folder
    fs::current_path(programFolder, fsError);

    if (fsError)
    {
        std::cerr << "columba: cannot enter " << programFolder.string() << ": " << fsError.message() << "\n";
        return 1;
    }

    // The engine saves the program's systems in save/ next to it
    fs::create_directories("save", fsError);

    pg::ColumbaApp app(options, mainPg, engineRoot, project);

    return app.exec();
}
