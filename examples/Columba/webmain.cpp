#include <unistd.h>

#include <iostream>
#include <optional>
#include <string>

#include "application.h"
#include "webprogram.h"

#include "Compiler/aot/registry.h"

// An exported page's main (columba --export-web): no command line but the page's --info, the program is the one
// program.cpp names. The engine's files are packed at /engine, the program at /program; saves go in /save/<saveName>/
int main(int argc, char** argv)
{
    // ?info in the page's address: what became of each native fun, on the console (the logs compile to nothing here)
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--info")
            pg::aot::AotRegistry::instance().setReport(true);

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

    // Static: the browser runs the frames after main returns (exec returns at once), and they use the app
    static pg::ColumbaApp app(options, mainPg, "/engine", project);

    return app.exec();
}
