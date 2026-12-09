#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "application.h"
#include "webprogram.h"

#include "Files/enginepaths.h"

// An exported desktop program's main (columba --export): the program is the one program.cpp names. Everything is
// beside the executable: the engine's files (res/, shader/) and the program (program/, its saves in program/save/).
// The command line's words are the program's `args`
int main(int argc, char** argv)
{
#if not defined(__linux__) and not defined(_WIN32)
    (void)argc;
    (void)argv;
    std::cerr << "this program was exported for Linux or Windows" << std::endl;
    return 1;
#else
    std::ios_base::sync_with_stdio(false);

    namespace fs = std::filesystem;

    std::error_code fsError;
    const std::string cwd = fs::current_path(fsError).string();
    const std::string exeDir = pg::executableDir();

    std::vector<std::string> args(argv + 1, argv + argc);

    pg::RunnerOptions options;
    std::string mainPg, error;
    std::optional<pg::ProjectFile> project;

    if (not pg::prepareDesktopRun(pg::columbaWebProgram, exeDir, cwd, args, options, mainPg, project, error))
    {
        std::cerr << error << std::endl;
        return 1;
    }

    // COLUMBA_QUIT_AFTER=S: the window closes after S seconds, as columba's --quit-after closes it (the command line
    // is the program's): a script or a CI run of an exported program ends it as a closed window does, saves written
    if (const char* quitAfter = std::getenv("COLUMBA_QUIT_AFTER"))
    {
        char* end = nullptr;
        const double seconds = std::strtod(quitAfter, &end);

        if (end != quitAfter and *end == '\0' and seconds > 0.0)
            options.quitAfter = seconds;
    }

    // The program's paths (textures, fonts, files, hook scripts) are relative to its own folder
    const fs::path programFolder = fs::path(exeDir) / "program";
    fs::current_path(programFolder, fsError);

    if (fsError)
    {
        std::cerr << "cannot enter " << programFolder.string() << ": " << fsError.message() << std::endl;
        return 1;
    }

    // The engine saves the program's systems in save/ next to it
    fs::create_directories("save", fsError);

    // A local, as in columba's main: on the desktop exec returns when the window closed, and the app goes with main
    // (a static would be torn down after the engine's own statics)
    pg::ColumbaApp app(options, mainPg, exeDir, project);

    return app.exec();
#endif
}
