#include <unistd.h>

#include <iostream>
#include <optional>
#include <string>

#include "application.h"
#include "webprogram.h"

// An exported page's main (columba --export-web): no command line, the program is the one program.cpp names.
// The engine's files are packed at /engine, the program at /program; saves go in /save/<saveName>/
int main(int, char**)
{
    pg::RunnerOptions options;
    std::string mainPg, error;
    std::optional<pg::ProjectFile> project;

    if (not pg::prepareWebRun(pg::columbaWebProgram, options, mainPg, project, error))
    {
        std::cerr << "columba: " << error << std::endl;
        return 1;
    }

    // The program's paths (textures, fonts, files, hook scripts) are relative to its own folder
    if (chdir("/program") != 0)
    {
        std::cerr << "columba: cannot enter /program" << std::endl;
        return 1;
    }

    pg::ColumbaApp app(options, mainPg, "/engine", project);

    return app.exec();
}
