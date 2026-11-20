#pragma once

#include <optional>
#include <string>

#include "ECS/entitysystem.h"

namespace pg
{
    /** @brief What `columba [options] <main.pg>` was asked to do */
    struct RunnerOptions
    {
        /** @brief The script as given, not yet made absolute */
        std::string script;

        int width = 1280;
        int height = 720;

        /** @brief None: the engine's default level */
        std::optional<VmOptimizationLevel> level;

        /** @brief --no-watch: do not reload changed scripts */
        bool watch = true;

        /** @brief --quit-after S: close the window after S seconds, 0 = never (for tests) */
        double quitAfter = 0.0;
    };

    /** @brief Fill `out` from the command line; false and a one-line message in `error` when it is wrong */
    bool parseRunnerOptions(int argc, char** argv, RunnerOptions& out, std::string& error);

    /** @brief The usage text */
    std::string runnerUsage();
}
