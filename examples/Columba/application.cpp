#include "stdafx.h"

#include "application.h"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <system_error>

#include "logger.h"
#include "playground.h"
#include "window.h"

#include "Compiler/vm.h"
#include "Compiler/script_errors.h"
#include "ECS/entitysystem.h"
#include "ECS/entitysystem_vm_modules.h"
#include "ECS/scriptwatchersystem.h"
#include "Files/enginepaths.h"
#include "Files/filemanager.h"
#include "Project/projectapply.h"
#include "Helpers/osmodule.h"
#include "UI/enginefactories.h"
#include "UI/prefabfactory.h"
#include "UI/ttftext.h"

#ifdef __linux__
#include <SDL2/SDL.h>
#else
#include <SDL.h>
#endif

namespace pg
{
    namespace
    {
        constexpr const char* DOM = "Columba";

        // Ask the window to close, as its close button does
        void requestClose()
        {
            SDL_Event close{};
            close.type = SDL_WINDOWEVENT;
            close.window.event = SDL_WINDOWEVENT_CLOSE;
            SDL_PushEvent(&close);
        }

        // --quit-after: closes the window once the time is spent (wall clock, so it does not depend on the ECS pace)
        struct QuitAfterSystem : public System<InitSys>
        {
            explicit QuitAfterSystem(double seconds) : seconds(seconds) {}

            std::string getSystemName() const override { return "Columba Quit After"; }

            void init() override { start = std::chrono::steady_clock::now(); }

            void execute() override
            {
                if (done)
                    return;

                if (std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() >= seconds)
                {
                    done = true;
                    requestClose();
                }
            }

            double seconds;
            bool done = false;
            std::chrono::steady_clock::time_point start;
        };

        EngineConfig configFor(const RunnerOptions& options, const std::string& engineRoot)
        {
            EngineConfig config;
            config.width = options.width;
            config.height = options.height;
            config.engineRoot = engineRoot;

            // A columba program has no manifest.json: none is looked for (the default path warned on every run)
            config.manifestPath = "";

            // An exported page: its saves in a folder of their own, apart from any other program of the site
            if (not options.saveName.empty())
                config.saveSystemFile = options.saveName + "/system.sz";

            return config;
        }
    }

    ColumbaApp::ColumbaApp(const RunnerOptions& options, const std::string& scriptPath, const std::string& engineRoot, const std::optional<ProjectFile>& project) :
        options(options), scriptPath(scriptPath), project(project), engine("Columba", configFor(options, engineRoot))
    {
        engine.setSetupFunction([this](EntitySystem& ecs, Window& window)
        {
            auto ttf = ecs.createSystem<TTFTextSystem>(window.masterRenderer);
            ttf->registerFont(enginePath(defaultFontPath), "default");

            // ui.buildTree builds widget trees from the engine's kinds (Panel, Text, Button...)
            registerEnginePrefabFactories(ecs.createSystem<PrefabFactoryRegistry>());

            ecs.enableCollision();

            // An exported page's folder in the save mount, made once the engine mounted it (a folder made before
            // would stand where the mount goes): no save is written before this runs
            if (not this->options.saveName.empty())
            {
                const std::string folder = "/" + EngineConfig{}.saveFolder + "/" + this->options.saveName;

                std::error_code ignored;
                std::filesystem::create_directories(folder, ignored);

                ecs.getComponentRegistry()->setSystemSaveFile(folder + "/systems.sz");
            }

#ifndef __EMSCRIPTEN__
            if (this->options.watch)
                ecs.createSystem<ScriptWatcherSystem>();

            // The runner is a command-line tool: its programs may run commands, list folders, read the environment
            ecs.registerCustomVmModule("os", OsModule{});
#endif

            if (this->options.level)
                ecs.setVMOptimizationLevel(*this->options.level);

            if (this->options.quitAfter > 0.0)
                ecs.createSystem<QuitAfterSystem>(this->options.quitAfter);

            programVm = std::make_unique<VM>();
            ecs.setupVm(*programVm);

            // The words after the script on the command line, for main.pg
            Value programArgs = programVm->createVector();

            for (const auto& word : this->options.programArgs)
                programVm->asVector(programArgs)->fields.push_back(programVm->createString(word));

            // For scripts: args, a list of strings holding the words that follow the script on columba's command
            // line; the main.pg of a Columba program and the scripts listed in its project.sz
            programVm->defineGlobal("args", programArgs);
            // For scripts: launchFolder, the folder columba was started from, against which a relative path in
            // args is resolved; the main.pg of a Columba program and the scripts listed in its project.sz
            programVm->defineGlobal("launchFolder", programVm->createString(this->options.launchFolder));

            // The project: window, assets and data components before the program, its scene after it
            if (this->project)
            {
                std::vector<std::string> errors;

                if (not applyProjectSetup(ecs, *window.masterRenderer, window.windowRequests, *this->project, errors))
                {
                    for (const auto& line : errors)
                        LOG_ERROR(DOM, "project.sz: " << line);

                    failed = true;
                    requestClose();
                    return;
                }
            }

            // main.pg, then the project's scripts in order: the first that fails stops the program
            std::vector<std::string> scripts;

            if (not this->scriptPath.empty())
                scripts.push_back(this->scriptPath);

            if (this->project)
                scripts.insert(scripts.end(), this->project->scripts.begin(), this->project->scripts.end());

            // One flag for the run: @pg:stopped is written once, by a hook or by main.pg
            auto playgroundStopped = std::make_shared<bool>(false);

            // The playground page reads these lines: the script's errors, the program's bytecode, the moment it runs
            // and its stop (once, however many hooks fail in a frame)
            if (this->options.playground)
            {
                // The listing compiles the scripts: their errors come once, from the run, so the sink is set after it
                for (const auto& script : scripts)
                {
                    if (not UniversalFileAccessor::exists(script))
                        continue;

                    bool compiled = false;
                    writePlaygroundLine(std::cout, "bc", bytecodeListing(ecs, script, compiled));
                }

                // Errors after the stop are dropped: a handler that fails again before the close lands says nothing new
                // (the stop is written after the first error, so that one always gets through)
                setScriptErrorSink([stopped = playgroundStopped](const std::string& text) {
                    if (not *stopped)
                        writePlaygroundLine(std::cerr, "error", text);
                });

                // The script's own prints, marked: the engine's stdout lines stay unmarked
                // (an empty print is an empty line, which writePlaygroundLine would skip)
                setScriptPrintSink([](const std::string& line) {
                    if (line.empty())
                        std::cout << "@pg:out " << std::endl;
                    else
                        writePlaygroundLine(std::cout, "out", line);
                });

                ecs.setHookErrorHandler([stopped = playgroundStopped](const std::string&) {
                    writePlaygroundStopped(std::cerr, *stopped);
                    requestClose();
                });

                std::cout << "@pg:run" << std::endl;
            }

            for (const auto& script : scripts)
            {
                LOG_INFO(DOM, "Running " << script);

                // A program shipped compiled (columba --export-web) has the .pgc alone
                const bool compiledOnly = not UniversalFileAccessor::exists(script) and UniversalFileAccessor::exists(script + "c");
                const auto result = compiledOnly ? programVm->interpretFromBytecodeFile(script + "c") : programVm->interpretFromFile(script);

                if (result != InterpretResult::OK)
                {
                    if (this->options.playground)
                        writePlaygroundStopped(std::cerr, *playgroundStopped);

                    LOG_ERROR(DOM, script << " failed to run, closing");

#ifdef __EMSCRIPTEN__
                    // A web Release build logs nothing: the page shows this line (its printErr)
                    std::cerr << script << " failed to run, closing" << std::endl;
#endif
                    failed = true;
                    requestClose();
                    return;
                }
            }

            if (this->project)
                applyProjectStart(ecs, *this->project);
        });
    }

    ColumbaApp::~ColumbaApp() = default;

    int ColumbaApp::exec()
    {
        int code = engine.exec();

        return failed ? 1 : code;
    }
}
