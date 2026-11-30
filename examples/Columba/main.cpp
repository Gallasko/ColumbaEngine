#include <filesystem>
#include <iostream>
#include <string>
#include <system_error>

#include "application.h"
#include "runneroptions.h"

#include "Files/enginepaths.h"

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

    std::error_code fsError;
    const fs::path cwd = fs::current_path(fsError);
    const fs::path script = fs::absolute(options.script, fsError).lexically_normal();

    if (not fs::is_regular_file(script, fsError))
    {
        std::cerr << "columba: cannot open " << script.string() << "\n";
        return 1;
    }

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
    fs::current_path(script.parent_path(), fsError);

    if (fsError)
    {
        std::cerr << "columba: cannot enter " << script.parent_path().string() << ": " << fsError.message() << "\n";
        return 1;
    }

    // The engine saves the program's systems in save/ next to it
    fs::create_directories("save", fsError);

    pg::ColumbaApp app(options, script.string(), engineRoot);

    return app.exec();
}
