#pragma once

#include <memory>
#include <string>

#include "engine.h"

#include "runneroptions.h"

namespace pg
{
    struct VM;

    /** @brief The runner's default font, relative to its engine root; also what tells its engine folder from another */
    constexpr const char* defaultFontPath = "res/font/Inter_24pt-Regular.ttf";

    /**
     * @brief The columba runner: a window whose program is a PgScript file.
     *
     * The engine reads its own files from the engine root; the program's paths are relative to the
     * current directory, which main() has set to the folder of the script.
     */
    class ColumbaApp
    {
    public:
        /** @param scriptPath absolute path of the program's main.pg */
        ColumbaApp(const RunnerOptions& options, const std::string& scriptPath, const std::string& engineRoot);
        ~ColumbaApp();

        /** @brief 1 when main.pg failed to run, otherwise the engine's code */
        int exec();

    private:
        RunnerOptions options;
        std::string scriptPath;
        Engine engine;

        /** @brief The VM main.pg runs on, kept for the program's lifetime */
        std::unique_ptr<VM> programVm;

        bool failed = false;
    };
}
