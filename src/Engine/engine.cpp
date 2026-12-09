// Fixed engine.cpp
#include "stdafx.h"
#include "engine.h"
#include "window.h"
#include "Files/enginepaths.h"
#include "logger.h"
#include "Systems/basicsystems.h"
#include "Profiler/profiler.h"
#include "Profiler/profilerstats.h"
#include "UI/displayscale.h"

#include <algorithm>

#ifdef __ANDROID__
#include "Files/androidfiles.h"

#include <android/log.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>
#ifndef PG_NO_THREADS
#include <emscripten/wasmfs.h>
#endif
#endif

using namespace pg;

namespace
{
    static const char* const DOM = "Engine";

#ifdef PG_NO_THREADS
    // Without an ecs thread the systems run in the frame callback: a few passes a frame, so that an event and
    // what answers it land in the same frame, as long as they leave the frame its time to be drawn
    constexpr int SerialPassesPerFrame = 4;
    constexpr double SerialPassBudgetMs = 6.0;

    // A change that moves the page is answered over several passes (a layout places its children, they resize,
    // what hangs on them follows). Drawn in between it shows half placed, so the passes go on past the figures
    // above while the last ones left work behind, up to these. The passes of such a change are the heavy ones
    // (rows built again, text set): a frame held back once is better than a few drawn wrong
    constexpr int SerialSettlePasses = 16;
    constexpr double SerialSettleBudgetMs = 200.0;

    // A system that already ran may hold an event for its next pass: one quiet pass is not yet the end
    constexpr int SerialQuietPasses = 2;
#endif

#ifdef __ANDROID__
    // Android throws stdout and stderr away. They are sent through a pipe to a thread that writes
    // each line to logcat, under ColumbaEngine, for the life of the process
    void sendOutputToLogcat()
    {
        static bool sent = false;

        if (sent)
            return;

        sent = true;

        setvbuf(stdout, nullptr, _IOLBF, 0);
        setvbuf(stderr, nullptr, _IONBF, 0);

        int ends[2];

        if (pipe(ends) != 0)
            return;

        dup2(ends[1], STDOUT_FILENO);
        dup2(ends[1], STDERR_FILENO);
        close(ends[1]);

        std::thread([readEnd = ends[0]]()
        {
            char buffer[1024];
            std::string line;
            ssize_t got;

            // A signal that interrupts the read is no end: a reader that stopped would let the pipe fill,
            // and the next printf would block its thread
            while ((got = read(readEnd, buffer, sizeof(buffer))) > 0 or (got < 0 and errno == EINTR))
            {
                for (ssize_t i = 0; i < got; ++i)
                {
                    if (buffer[i] != '\n')
                    {
                        line += buffer[i];
                        continue;
                    }

                    __android_log_write(ANDROID_LOG_INFO, "ColumbaEngine", line.c_str());
                    line.clear();
                }
            }

            if (not line.empty())
                __android_log_write(ANDROID_LOG_INFO, "ColumbaEngine", line.c_str());

            close(readEnd);
        }).detach();
    }
#endif
}

Engine::Engine(const std::string& name, const EngineConfig& engineConfig)
    : appName(name), config(engineConfig)
{
    LOG_THIS_MEMBER(DOM);
    savePath = constructSavePath();
}

Engine::~Engine()
{
    LOG_THIS_MEMBER(DOM);

    if (mainWindow and mainWindow->ecs)
    {
        LOG_INFO(DOM, "Stopping ECS before engine teardown...");
        try
        {
            mainWindow->ecs->stop();
            LOG_INFO(DOM, "ECS stopped cleanly");
        }
        catch (const std::exception& e)
        {
            LOG_ERROR(DOM, "Exception during ECS stop: " << e.what());
        }
    }

    if (mainWindow)
    {
        delete mainWindow;
    }

#ifdef PROFILE
    // Export as late as possible so the "Shutdown" scopes recorded during
    // window/ECS teardown are part of the capture.
    try
    {
        Profiler::instance().exportAllToCSV("profile_data.csv");
        ProfilerStats::instance().exportToCSV("profile_stats.csv");
    }
    catch (...)
    {
        std::cerr << "Failed to export profiler data" << std::endl;
    }
#endif

#ifdef __EMSCRIPTEN__
    if (initThread)
    {
        try
        {
            if (initThread->joinable())
                initThread->join();
        }
        catch (const std::exception& e)
        {
            printf("Error joining init thread: %s\n", e.what());
        }

        delete initThread;
    }
#endif

    LOG_INFO(DOM, "Engine destroyed");
}

std::string Engine::constructSavePath() const
{
#ifdef __EMSCRIPTEN__
    return "/" + config.saveFolder + "/" + config.saveSystemFile;
#else
    return config.saveFolder + "/" + config.saveSystemFile;
#endif
}

Engine& Engine::setSetupFunction(std::function<void(EntitySystem&, Window&)> setup)
{
    this->setup = setup;

    return *this;
}

Engine& Engine::setPostInitFunction(std::function<void(EntitySystem&, Window&)> postInit)
{
    this->postInit = postInit;

    return *this;
}

EntitySystem* Engine::getECS() const
{
    return mainWindow ? mainWindow->ecs : nullptr;
}

void Engine::setupFilesystem()
{
#if defined(__EMSCRIPTEN__) && defined(PG_NO_THREADS)
    printf("Setting up the IndexedDB save folder...\n");
#elif defined(__EMSCRIPTEN__)
    printf("Setting up WasmFS filesystem (OPFS mount will happen in init thread)...\n");
#else
    LOG_INFO(DOM, "Desktop save path: " << config.saveFolder);
#endif
}

void Engine::initializeWindow()
{
    printf("Creating window: %s (%dx%d)\n", appName.c_str(), config.width, config.height);

    try
    {
        mainWindow = new pg::Window(appName, savePath);
        printf("Window created successfully with save path: %s\n", savePath.c_str());
        windowReady = true;
    }
    catch (const std::exception& e)
    {
        printf("Failed to create window: %s\n", e.what());
        windowReady = false;
    }
}

void Engine::initializeECS()
{
    if (not mainWindow)
    {
        printf("Cannot initialize ECS without window\n");
        return;
    }

    printf("Initializing engine...\n");

    try
    {
        mainWindow->renderFrameLimiter.setTargetFPS(config.targetFPS);
        mainWindow->ecs->setEcsTargetFPS(config.ecsTargetFPS);
        mainWindow->ecs->setEcsPassesPerFrame(config.ecsPassesPerFrame);

        {
            PROFILE_SCOPE("Window::initEngine", "Init");
            mainWindow->initEngine();
        }

        // Version check: load manifest and compare against saved version
        PROFILE_BEGIN("VersionCheck", "Init");
        auto versionResult = versionManager.initialize(
            config.manifestPath, *mainWindow->ecs,
            config.autoWipeSaveOnMajorBump, config.autoRunMigrations);
        PROFILE_END("VersionCheck", "Init");

        if (versionResult.isMajorBump)
        {
            printf("Major version bump: save wiped (%s -> %s)\n",
                   versionResult.oldVersion.toString().c_str(),
                   versionResult.newVersion.toString().c_str());
        }
        else if (versionResult.isNewInstall)
        {
            printf("New install: version %s\n",
                   versionResult.newVersion.toString().c_str());
        }
        else if (!versionResult.isSameVersion)
        {
            printf("Version updated: %s -> %s\n",
                   versionResult.oldVersion.toString().c_str(),
                   versionResult.newVersion.toString().c_str());
        }

        printf("Config: %dx%d\n", config.width, config.height);

        if (setup)
        {
            printf("Setting up systems...\n");
            PROFILE_SCOPE("UserSetup", "Init");
            setup(*mainWindow->ecs, *mainWindow);
        }
        else
        {
            printf("No initializer provided, using default systems...\n");
        }

        if (config.autoStartECS)
        {
            printf("Starting ECS (auto-start enabled)...\n");
            PROFILE_SCOPE("EcsStart", "Init");
            mainWindow->ecs->start();
        }
        else
        {
            printf("ECS auto-start disabled - call getECS()->start() manually when ready\n");
        }
        ecsReady = true;

#ifdef __EMSCRIPTEN__
        // Register browser lifecycle callbacks so data is saved on tab hide / page close.
        // Using a file-scope pointer is safe here: only one Engine exists per page.
        static EntitySystem* s_ecsForSave = nullptr;
        s_ecsForSave = mainWindow->ecs;

        // Save when the tab/window loses visibility (switch tab, minimize, etc.)
        emscripten_set_visibilitychange_callback(nullptr, false,
            [](int, const EmscriptenVisibilityChangeEvent* e, void*) -> EM_BOOL {
                if (e->hidden && s_ecsForSave)
                    s_ecsForSave->forceSaveNow();
                return EM_TRUE;
            });

        // Save on page refresh / close (beforeunload fires synchronously)
        emscripten_set_beforeunload_callback(nullptr,
            [](int, const void*, void*) -> const char* {
                if (s_ecsForSave)
                    s_ecsForSave->forceSaveNow();
                return nullptr; // nullptr = no "Are you sure?" dialog
            });

        printf("Registered browser save callbacks (visibilitychange + beforeunload)\n");
#endif

        if (postInit)
        {
            printf("Running post-init...\n");
            PROFILE_SCOPE("UserPostInit", "Init");
            postInit(*mainWindow->ecs, *mainWindow);
        }
        else
        {
            printf("No post-init provided, nothing to be done...\n");
        }

        // mainWindow->ecs->dumbTaskflow();
        printf("Engine initialized successfully\n");
    }
    catch (const std::exception& e)
    {
        printf("ECS initialization failed: %s\n", e.what());
        ecsReady = false;
    }
}

#ifdef __EMSCRIPTEN__
static void mainLoopCallback(void* arg)
{
    void** args = static_cast<void**>(arg);
    Engine* engine = static_cast<Engine*>(args[0]);

#ifdef PG_NO_THREADS
    // No init thread: the window is made here, once the saves kept by the browser are back in the save folder
    static bool windowAsked = false;

    if (not windowAsked)
    {
        if (not EM_ASM_INT({ return Module.pgSavesReady ? 1 : 0; }))
            return;

        windowAsked = true;

        engine->initializeWindow();
    }
#endif

    if (not engine->windowReady.load())
    {
        printf("Window not ready, returning early\n");
        return;
    }

    if (not engine->initialized)
    {
        printf("Starting initialization sequence...\n");

        if (engine->mainWindow && args[1])
        {
            printf("Initializing window with SDL context...\n");
            try
            {
                engine->mainWindow->init(engine->config.width, engine->config.height, engine->config.fullscreen, static_cast<SDL_Window*>(args[1]));

                printf("Window SDL init completed\n");
            }
            catch (const std::exception& e)
            {
                printf("Exception during window init: %s\n", e.what());

                return;
            }
        }
        else
        {
            printf("Cannot init window: mainWindow=%p, arg=%p\n", engine->mainWindow, args[1]);
        }

        printf("Initializing ECS...\n");

        try
        {
            engine->initializeECS();

            printf("ECS initialization completed\n");
        }
        catch (const std::exception& e)
        {
            printf("Exception during ECS init: %s\n", e.what());
            return;
        }

        if (engine->mainWindow)
        {
            printf("Resizing window to %dx%d...\n", engine->config.width, engine->config.height);

            try
            {
                engine->mainWindow->resize(engine->config.width, engine->config.height);
                printf("Window resize completed\n");
            }
            catch (const std::exception& e)
            {
                printf("Exception during window resize: %s\n", e.what());
                return;
            }
        }

        engine->initialized = true;

        printf("Full initialization complete - entering main loop\n");
    }

    if (not engine->mainWindow)
    {
        printf("Error: mainWindow is null in main loop\n");
        return;
    }

    SDL_Event event;
    while (SDL_PollEvent(&event))
    {
        engine->mainWindow->processEvents(event);

    }

#ifdef PG_NO_THREADS
    if (engine->ecsReady.load())
    {
        const double passesStart = emscripten_get_now();

        int pass = 0;
        int quiet = 0;
        bool again = false;

        do
        {
            engine->mainWindow->ecs->executeOnce();

            ++pass;

            quiet = engine->mainWindow->ecs->hasPendingWork() ? 0 : quiet + 1;

            const double spent = emscripten_get_now() - passesStart;

            const bool usual = pass < SerialPassesPerFrame and spent < SerialPassBudgetMs;
            const bool settling = quiet < SerialQuietPasses and pass < SerialSettlePasses and spent < SerialSettleBudgetMs;

            again = usual or settling;
        }
        while (again);
    }
#endif

    engine->mainWindow->render();

    if (engine->mainWindow->requestQuit())
    {
        printf("Quit requested, cancelling main loop\n");
        emscripten_cancel_main_loop();
    }
}
#endif

int Engine::exec()
{
#ifdef __ANDROID__
    // Before anything is written: what the engine prints is read in logcat
    sendOutputToLogcat();
#endif

    printf("Starting engine with config - App: %s, Size: %dx%d, Save: %s\n",
           appName.c_str(), config.width, config.height, config.saveFolder.c_str());

#ifdef __ANDROID__
    // Before anything reads a file: the app's own folder for what is written, the APK for what is
    // shipped, the engine's files among them at its root
    installAndroidFiles();

    config.engineRoot = "";
#endif

    setEngineRoot(config.engineRoot);

    setupFilesystem();

#ifdef __EMSCRIPTEN__
    printf("Starting Emscripten build...\n");

#ifdef PG_NO_THREADS
    // OPFS needs a thread. The save folder is kept in IndexedDB instead: what the browser holds is read back
    // before the window is made (see the frame callback), and every file written there is stored on its own.
    printf("Mounting IndexedDB at /%s...\n", config.saveFolder.c_str());
    std::string savePath = "/" + config.saveFolder;

    EM_ASM({
        var path = UTF8ToString($0);

        try { FS.mkdir(path); } catch (e) {}

        Module.pgSavesReady = false;

        try {
            FS.mount(IDBFS, { autoPersist: true }, path);

            FS.syncfs(true, function (err) {
                if (err) console.error('The saves could not be read back:', err);

                Module.pgSavesReady = true;
            });
        } catch (e) {
            // No IndexedDB here (a private window, a locked down frame): the game runs, and keeps nothing
            console.error('The save folder is not kept by this browser:', e);

            Module.pgSavesReady = true;
        }
    }, savePath.c_str());
#else
    // OPFS must be mounted from a pthread (not the main thread)
    printf("Mounting OPFS backend at /%s...\n", config.saveFolder.c_str());
    std::string savePath = "/" + config.saveFolder;
    backend_t backend = wasmfs_create_opfs_backend();
    int err = wasmfs_create_directory(savePath.c_str(), 0777, backend);
    if (err != 0 && errno != EEXIST)
        printf("Warning: OPFS directory creation returned %d (errno=%d)\n", err, errno);
    else
        printf("OPFS backend mounted at %s\n", savePath.c_str());
#endif

    printf("Initializing SDL...\n");
    if (SDL_Init(SDL_INIT_AUDIO | SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) != 0)
    {
        printf("SDL_Init failed: %s\n", SDL_GetError());
        return -1;
    }
    printf("SDL initialized\n");

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BUFFER_SIZE, 32);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);

    Uint32 windowFlags = SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN;

#ifdef __EMSCRIPTEN__
    // In a browser a dense screen (a 4K monitor at 200 %, a phone) gives the canvas more pixels
    // than the page has units: drawn on all of them, and what is rasterised ahead (fonts, icons)
    // is rasterised for them, or the browser stretches a small picture and everything is soft
    windowFlags |= SDL_WINDOW_ALLOW_HIGHDPI;

    displayPixelRatio() = std::clamp(static_cast<float>(emscripten_get_device_pixel_ratio()), 1.0f, 3.0f);
    printf("Display pixel ratio: %.2f\n", displayPixelRatio());
#endif

    if (config.resizable)
        windowFlags |= SDL_WINDOW_RESIZABLE;
    if (config.fullscreen)
        windowFlags |= SDL_WINDOW_FULLSCREEN;

    printf("Creating SDL window...\n");

    SDL_Window* pWindow = SDL_CreateWindow(
        appName.c_str(),
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        config.width, config.height,
        windowFlags
    );

    if (not pWindow)
    {
        printf("Failed to create SDL window for Emscripten\n");
        return -1;
    }

#ifdef PG_NO_THREADS
    printf("SDL window created, the window is initialized by the frame callback...\n");
#else
    printf("SDL window created, starting init thread...\n");

    // Start the init thread AFTER SDL setup so OPFS promises can resolve
    // once the browser event loop is running (after emscripten_set_main_loop_arg)
    initThread = new std::thread([this]()
    {
        printf("Window init thread started...\n");

        this->initializeWindow();

        printf("Window init thread completed\n");
    });
#endif

    auto args = new void*[2]{this, pWindow};

    emscripten_set_main_loop_arg(mainLoopCallback, args, 0, 1);

#else
    printf("Starting desktop build...\n");

    PROFILE_BEGIN("EngineInit", "Init");

    {
        PROFILE_SCOPE("InitializeWindow", "Init");
        initializeWindow();
    }

    if (not mainWindow)
    {
        printf("Failed to create window on desktop\n");
        return -1;
    }

#ifdef __ANDROID__
    // The whole screen, whatever the config asks, in the orientations the game allows. As on web the page
    // is laid in units of the display's density (its dpi over 160, clamped as on web) and drawn on all its
    // pixels: the window is measured in those units, the pointer too (Window::processEvents)
    SDL_SetHint(SDL_HINT_ORIENTATIONS, androidOrientations());

    SDL_InitSubSystem(SDL_INIT_VIDEO);

    float ddpi = 0.0f;

    displayPixelRatio() = SDL_GetDisplayDPI(0, &ddpi, nullptr, nullptr) == 0 ? std::clamp(ddpi / 160.0f, 1.0f, 3.0f) : 1.0f;

    SDL_DisplayMode displayMode;

    if (SDL_GetDesktopDisplayMode(0, &displayMode) == 0)
    {
        config.width = static_cast<int>(std::lround(displayMode.w / displayPixelRatio()));
        config.height = static_cast<int>(std::lround(displayMode.h / displayPixelRatio()));
    }

    config.fullscreen = true;

    printf("Display: %dx%d units, pixel ratio %.2f\n", config.width, config.height, displayPixelRatio());
#endif

    {
        PROFILE_SCOPE("Window::init", "Init");

        // Its reason is in the logs (SDL's error): going on would crash on a window it has not
        if (not mainWindow->init(config.width, config.height, config.fullscreen))
        {
            printf("Failed to initialize the window on desktop\n");
            return -1;
        }
    }

    {
        PROFILE_SCOPE("InitializeECS", "Init");
        initializeECS();
    }

    {
        PROFILE_SCOPE("Resize", "Init");
        mainWindow->resize(config.width, config.height);
    }

    initialized = true;

    PROFILE_END("EngineInit", "Init");

    printf("Desktop initialization complete\n");

    bool running = true;
    while (running)
    {
        SDL_Event event;
        while (SDL_PollEvent(&event))
        {
            mainWindow->processEvents(event);
        }

#ifdef __ANDROID__
        // The activity is ending: its surface may be gone already, nothing more is drawn
        if (mainWindow->requestQuit())
            break;
#endif

        mainWindow->render();

        if (mainWindow->requestQuit())
        {
            running = false;
        }
    }

#ifdef __ANDROID__
    // SDL 2.28 keeps the process when SDL_main returns, and a launch from the home screen would enter
    // SDL_main again over this engine and its window. The game ends here instead: the ecs stopped and
    // what it has written, as for the background, the window torn down, then the process
    mainWindow->ecs->stop();
    mainWindow->ecs->forceSaveNow();

    delete mainWindow;
    mainWindow = nullptr;

    // _exit, not exit: the activity's own threads (hwui) still run, and the static destructors exit
    // runs would destroy mutexes they lock, which aborts the process. What is ours is written: only
    // the streams are flushed
    std::cout.flush();
    std::cerr.flush();
    std::fflush(nullptr);
    _exit(0);
#endif
#endif

    return 0;
}