#include <unistd.h>

#include <iostream>
#include <optional>
#include <string>

#include "application.h"
#include "webprogram.h"

// The script playground's main: the runner frame writes the user's source to /program/main.pg before this runs.
// The program is fixed (no project, no save folder, O0, the frame's first size), and the runner is in playground mode
int main()
{
    static const pg::WebProgram program = {"/program/main.pg", "", 0, 960, 540, ""};

    pg::RunnerOptions options;
    std::string mainPg, error;
    std::optional<pg::ProjectFile> project;

    if (not pg::prepareWebRun(program, options, mainPg, project, error))
    {
        std::cerr << "columba: " << error << std::endl;
        return 1;
    }

    options.playground = true;

    if (chdir("/program") != 0)
    {
        std::cerr << "columba: cannot enter /program" << std::endl;
        return 1;
    }

    // Static: the browser runs the frames after main returns, and they use the app
    static pg::ColumbaApp app(options, mainPg, "/engine", project);

    return app.exec();
}
