#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

#include "engine.h"
#include "window.h"

#include "Files/enginepaths.h"
#include "UI/ttftext.h"

#include "flocksystem.h"

namespace fs = std::filesystem;

// columba's font, which also tells its engine folder from the repo's own res/
constexpr const char* fontPath = "res/font/Inter_24pt-Regular.ttf";

// boids-cpp [count] [--bench]: the columba boids sample in C++, to compare the two
//
//   count     the boids at first (2000)
//   --bench   a seeded flock stepped by a fixed 1/60 s: prints the mean step of steps 51..350, then closes
int main(int argc, char *argv[])
{
    std::ios_base::sync_with_stdio(false);

    pg::boids::Options options;

    for (int i = 1; i < argc; ++i)
    {
        const std::string word = argv[i];

        if (word == "--bench")
            options.bench = true;
        else if (std::atoi(word.c_str()) > 0)
            options.start = std::atoi(word.c_str());
        else
        {
            std::cerr << "usage: boids-cpp [count] [--bench]\n";
            return 2;
        }
    }

    // Built next to columba: the same engine files, found the same way
    std::error_code fsError;
    const std::string engineRoot = pg::findEngineRoot(pg::executableDir(), fs::current_path(fsError).string(), fontPath);

    if (engineRoot.empty())
    {
        std::cerr << "boids-cpp: engine files not found next to the binary; build the Columba target first\n";
        return 1;
    }

    pg::EngineConfig config;
    config.engineRoot = engineRoot;

    // columba's default size: the same room for the flock
    config.width = 1280;
    config.height = 720;

    pg::Engine engine("Boids (C++)", config);

    // The same setup as columba's, without the script side
    engine.setSetupFunction([options](pg::EntitySystem& ecs, pg::Window& window)
    {
        auto ttf = ecs.createSystem<pg::TTFTextSystem>(window.masterRenderer);
        ttf->registerFont(pg::enginePath(fontPath), "default");

        window.windowRequests.setTitle("Boids (C++)");
        window.windowRequests.setClearColor(12, 14, 24);

        ecs.createSystem<pg::FlockSystem>(&window.windowRequests, options);
    });

    return engine.exec();
}
