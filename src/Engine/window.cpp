#include "stdafx.h"

#include "window.h"

#ifndef PG_GLES
#include "gl_debug.hpp"
#endif
#include "UI/displayscale.h"

#include <string>
#include <chrono>

#include "ECS/entitysystem.h"
#include "ECS/loggersystem.h"

#include "Renderer/renderer.h"

#include "Input/input.h"
#include "Input/inputcomponent.h"
#include "Input/clipboard.h"

#include "UI/focusable.h"

#ifdef PROFILE
#include "Profiler/profiler.h"
#endif

#include "2D/position.h"

#include "Compiler/vm.h"
#include "Files/enginepaths.h"

#include "Systems/coresystems.h"
#include "Systems/lognativemodule.h"

#include "Audio/audiosystem.h"

#include "Init/coresystems.h"
#include "Init/rendersystems.h"
#include "Init/inputsystems.h"
#include "Init/uisystems.h"
#include "Init/audiosystems.h"
#include "Init/scriptmodules.h"

#include "logger.h"
#include "serialization.h"

#include "SDL_net.h"

namespace pg
{
    namespace
    {
        static const char * const DOM = "Window";

        void getAllControllers(Input *inputHandler)
        {
            for (int i = 0; i < SDL_NumJoysticks(); i++)
            {
                if (SDL_IsGameController(i))
                {
                    inputHandler->addGamepad(SDL_GameControllerOpen(i));
                }
            }
        }

#ifdef __ANDROID__
        // SDL calls a watch as it sends the event, before Android pauses the app: the save is done by then
        int appLifecycleWatch(void* userdata, SDL_Event* event)
        {
            static_cast<Window*>(userdata)->onAppLifecycle(event->type);

            return 0;
        }

        // SDL gives the screen's pixels; the page is laid in units of the display's density, as on web
        // (Engine::exec measures the window in them): one unit is displayPixelRatio() pixels
        int toPageUnits(int pixels)
        {
            return static_cast<int>(std::lround(static_cast<float>(pixels) / displayPixelRatio()));
        }
#endif
    }

    void handleAppLifecycle(EntitySystem& ecs, uint32_t sdlEventType)
    {
        switch (sdlEventType)
        {
            case SDL_APP_WILLENTERBACKGROUND:
                // The app may be killed once hidden: nothing ticks any more, then what it has is written,
                // on a still ecs (a pass beside the save could write the same file, or change what is saved)
                ecs.stop();
                ecs.forceSaveNow();
                break;

            case SDL_APP_DIDENTERFOREGROUND:
                ecs.start();
                break;

            default:
                break;
        }
    }

    // Todo better define save path
    Window::Window(const std::string &title, const std::string& savePath) : title(title)
    {
        PROFILE_SCOPE("Window::ctor", "Init");

        ecs = new EntitySystem(savePath);
        // screenUi = nullptr;
        mousePos = new Point2D();
        terminalSink = new std::shared_ptr<pg::Logger::LogSink>(pg::Logger::registerSink<pg::TerminalSink>());

        LOG_THIS_MEMBER(DOM);

        LOG_INFO(DOM, "Window creation...");

        inputHandler = new Input();

        LOG_INFO(DOM, "Initializing script vm");

        // [Start] Script vm definition
        vm = new VM();

        ecs->setupVm(*vm);

        vm->addNativeModule("log", LogNativeModule{*static_cast<std::shared_ptr<pg::Logger::LogSink>*>(terminalSink)});

        // The boot scripts find the engine's own files (shaders) under this prefix, "" = the current directory
        vm->defineGlobal("__engineRoot", vm->createString(engineRoot()));

        // Script to configure the logger
        {
            PROFILE_SCOPE("logManager.pg", "Init");
            vm->interpretFromFile(enginePath("res/logManager.pg"));
        }
        // [End] Script vm definition

        LOG_INFO(DOM, "Window creation done");
    }

    Window::~Window()
    {
        LOG_THIS_MEMBER(DOM);

        LOG_INFO(DOM, "Window destruction...");

        PROFILE_BEGIN("Window::shutdown", "Shutdown");

#ifdef __ANDROID__
        SDL_DelEventWatch(appLifecycleWatch, this);
#endif

        {
            PROFILE_SCOPE("EcsStop", "Shutdown");
            ecs->stop();
        }

        // Profiling data is exported later, in ~Engine, so that the
        // "Shutdown" scopes recorded here are part of the capture.

        // audioSystem points to a system owned by the ECS, so closeSDLMixer
        // MUST run before `delete ecs` (which destroys the AudioSystem).
        // Calling it after the delete dereferences a freed object — caught
        // by ASan as a heap-use-after-free at shutdown.
        if (audioSystem != nullptr)
            audioSystem->closeSDLMixer();
        audioSystem = nullptr;

        // The vm modules hold references to the ecs, so it goes first
        delete vm;
        vm = nullptr;

        {
            PROFILE_SCOPE("EcsDelete", "Shutdown");
            delete ecs;
        }

        // delete screenUi;
        delete mousePos;
        delete static_cast<std::shared_ptr<pg::Logger::LogSink>*>(terminalSink);

        LOG_INFO(DOM, "ECS stopped");

        if (inputHandler != nullptr)
        {
            inputHandler->clearGamepads();

            delete inputHandler;
        }

        // LOG_INFO(DOM, "Shutting down network backend...");
        // SDLNet_Quit();

#ifndef PG_WSL
        SDL_GL_MakeCurrent(window, NULL);
        SDL_GL_DeleteContext(context);
#else
        // In WSL, OpenGL context creation fails, so we skip context cleanup to avoid errors.
        LOG_WARNING(DOM, "Skipping OpenGL context cleanup due to WSL compatibility issues");
#endif
        SDL_DestroyWindow(window);
        SDL_Quit();

        PROFILE_END("Window::shutdown", "Shutdown");

        LOG_INFO(DOM, "Window destruction done");
    }

    bool Window::init(int width, int height, bool isFullscreen, SDL_Window* sdlWindow)
    {
        LOG_THIS_MEMBER(DOM);

        this->width = width;
        this->height = height;

        windowRequests.setCurrentSize(width, height);

        // Todo put back SDL_WINDOW_RESIZABLE flag
        int flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN;
        // int flags = SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN;

        if (isFullscreen)
        {
            flags = SDL_WINDOW_FULLSCREEN | SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN;
        }

#ifdef __ANDROID__
        // The whole screen, on all its pixels (Engine::exec gives the display's size). Resizable, or SDL locks
        // the orientation the phone was held in at launch over the manifest's (SDLActivity.setOrientationBis)
        flags = SDL_WINDOW_FULLSCREEN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN;
#endif

#ifndef __EMSCRIPTEN__
        LOG_INFO(DOM, "Initializing SDL...");

        // if (SDL_Init(SDL_INIT_EVERYTHING) == 0)
        if (not (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) == 0))
        {
            LOG_ERROR(DOM, "SDL initialisation failed");
            LOG_ERROR(DOM, SDL_GetError());

            return false;
        }

        // Audio on its own: a machine with no sound device (a server, a CI runner) runs the game silent
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
        {
            LOG_ERROR(DOM, "No audio, the game runs without sound: " << SDL_GetError());
        }

        LOG_INFO(DOM, "SDL initialized successfully");
#endif
        // Enable file dropping
        SDL_EventState(SDL_DROPFILE, SDL_ENABLE);

#ifndef __EMSCRIPTEN__
#ifdef PG_GLES
        // Android: the same ES 3.0 context as the browser (Engine::exec sets it there)
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#else
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);

        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);
#endif

        SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
        SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
        SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
        SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
        SDL_GL_SetAttribute(SDL_GL_BUFFER_SIZE, 32);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
#endif
        LOG_INFO(DOM, "Creating WindowSDL...");

        if (sdlWindow)
        {
            window = sdlWindow;
        }
        else
        {
            window = SDL_CreateWindow(title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, width, height, flags);
        }

        if (window != nullptr)
        {
            LOG_INFO(DOM, "WindowSDL initialised");
        }
        else
        {
            LOG_ERROR(DOM, "WindowSDL init failed");
            return false;
        }

        LOG_INFO(DOM, "Creating OpenGL context...");

        // OpenGL context
        context = SDL_GL_CreateContext(window);

        if (context)
        {
            LOG_INFO(DOM, "OpenGL Context initialised");
        }
        else
        {
            LOG_ERROR(DOM, "OpenGL Context init failed: " << SDL_GetError());
            return false;
        }

        // OpenGL setup
#ifndef PG_GLES
        glewExperimental = GL_TRUE;
        GLenum initGLEW(glewInit());

        if (initGLEW == GLEW_OK)
        {
            LOG_INFO(DOM, "GLEW initialised");
        }
        else
        {
            LOG_ERROR(DOM, "GLEW init failed");
            return false;
        }
#endif

        LOG_INFO(DOM, "Getting all connected controllers...");

        getAllControllers(inputHandler);

        LOG_INFO(DOM, "Got all connected controllers");

#ifndef __EMSCRIPTEN__
        // Get graphics info
        const GLubyte *renderer = glGetString(GL_RENDERER);
        const GLubyte *version = glGetString(GL_VERSION);

        LOG_INFO(DOM, "Renderer: " << renderer);
        LOG_INFO(DOM, "OpenGL version supported " << version);
#endif

        LOG_INFO(DOM, "Setting gl functions...");
        // glViewport(0, 0, width, height);
        // Todo set this or not
        // glEnable(GL_CULL_FACE);
        // glDisable(GL_CULL_FACE);
        LOG_INFO(DOM, "Disable cull face");
            // printf("Enable cull face");
#ifndef __EMSCRIPTEN__
        // glEnable(GL_DEPTH_TEST);
#endif
        LOG_INFO(DOM, "Enable depth testing");
        // No glEnable(GL_ALPHA_TEST): the fixed alpha test is gone from the 3.3 core context asked for above
        // and from ES 3.0, so the call only raised GL_INVALID_ENUM (1280, logged at the first swap).
        // The alpha test is the fragment shader's job.
        // Blend is now managed per-draw-call via OpenGLState (default: on, SrcAlpha/OneMinusSrcAlpha).
        // The initial GL state must match OpenGLState defaults so the first setState() diff is correct.
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        LOG_INFO(DOM, "GL functions set");

#ifndef PG_GLES
        if (glDebugMessageControlARB != NULL)
        {
            glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);

            glDebugMessageCallback((GLDEBUGPROCARB)debugGlErrorCallback, NULL);
            GLuint unusedIds = 0;
            glDebugMessageControl(GL_DONT_CARE, GL_DONT_CARE, GL_DONT_CARE, 0, &unusedIds, GL_TRUE);
        }

        // Set swap interval once during initialization (VSync: 0 = disabled, 1 = enabled)
        SDL_GL_SetSwapInterval(0);
        LOG_INFO(DOM, "VSync disabled (swap interval set to 0)");
#endif

        // Todo add a flag to enable/disable this
        // if (SDLNet_Init() < 0)
        // {
        //     LOG_ERROR(DOM, "SDLNet_Init failed: " << SDLNet_GetError());
        //     return false;
        // }

#ifdef __ANDROID__
        SDL_AddEventWatch(appLifecycleWatch, this);
#endif

        return true;
    }

    void Window::onAppLifecycle(uint32_t sdlEventType)
    {
        // Back ends the activity: SDL queues SDL_QUIT, then wakes the paused app, which comes back to the
        // foreground only to quit. The ecs stays stopped and the context is left alone (as SDL does then)
        if (sdlEventType == SDL_APP_DIDENTERFOREGROUND and SDL_HasEvent(SDL_QUIT))
            return;

        // SDL keeps the context across a pause; a device that drops it anyway would draw nothing, and what
        // was uploaded to it is not made again: quit, the saves are on disk and Android starts the app anew
        if (sdlEventType == SDL_APP_DIDENTERFOREGROUND and SDL_GL_MakeCurrent(window, context) != 0)
        {
            LOG_ERROR(DOM, "OpenGL context lost: quitting");

            SDL_Event quit{};
            quit.type = SDL_QUIT;
            SDL_PushEvent(&quit);

            // The render loop is told at once, before it draws on the lost context
            receivedQuitRequest();

            return;
        }

        handleAppLifecycle(*ecs, sdlEventType);
    }

    bool Window::initEngine()
    {
        LOG_THIS_MEMBER(DOM);

        // glViewport(0, 0, width, height);

        {
            PROFILE_SCOPE("registerCoreSystems", "Init");
            registerCoreSystems(ecs);
        }

        {
            PROFILE_SCOPE("registerRenderSystems", "Init");
            masterRenderer = registerRenderSystems(ecs, vm, width, height);
        }

        {
            PROFILE_SCOPE("registerUiSystems", "Init");
            registerUiSystems(ecs);
        }

        {
            PROFILE_SCOPE("registerInputSystems", "Init");
            registerInputSystems(ecs, inputHandler);
        }

        {
            PROFILE_SCOPE("registerAudioSystem", "Init");
            audioSystem = registerAudioSystem(ecs);
        }

        // Every script VM made from now on (hooks, script runners, a host's own VM) gets renderer, input, log and theme
        registerScriptModules(ecs, vm, masterRenderer, inputHandler, *static_cast<std::shared_ptr<pg::Logger::LogSink>*>(terminalSink), &windowRequests);

        // Script to configure all the users systems
        {
            PROFILE_SCOPE("sysRegister.pg", "Init");
            vm->interpretFromFile(enginePath("res/sysRegister.pg"));
        }

        // // Log taskflow for this window
        // ecs->dumbTaskflow();


        screenEntity = ecs->createEntity();
        // Todo remove this
        // delete screenUi;
        // screenUi = new CompRef<UiComponent>(ecs->attach<UiComponent>(*screenEntity));
        // (*screenUi)->width = width;
        // (*screenUi)->height = height;
        // (*screenUi)->setZ(-1);

        auto screenPos = ecs->attach<PositionComponent>(screenEntity);
        screenPos->setWidth(width);
        screenPos->setHeight(height);
        screenPos->setZ(-1);

        ecs->attach<UiAnchor>(screenEntity);

        ecs->attach<FocusableComponent>(screenEntity);

        ecs->attach<MouseLeftClickComponent>(screenEntity, makeCallable<OnFocus>(screenEntity->id));

        // (*screenUi)->update();

        ecs->attach<EntityName>(screenEntity, "__MainWindow");

        return true;
    }

    void Window::processEvents(const SDL_Event& event)
    {
        switch(event.type)
        {
            case SDL_WINDOWEVENT:
                switch (event.window.event)
                {
                    // User clicked on 'x' to close the window
                    case SDL_WINDOWEVENT_CLOSE:
                        LOG_INFO(DOM, "User wants to close the window, quiting ...");
                        needToQuit = true;
                        break;
                    // User resized the window
                    case SDL_WINDOWEVENT_RESIZED:
                        LOG_INFO(DOM, "MESSAGE: Resizing window... New width: " << event.window.data1 << ", new height: " << event.window.data2);

#ifdef __ANDROID__
                        this->resize(toPageUnits(event.window.data1), toPageUnits(event.window.data2));
#else
                        this->resize(event.window.data1, event.window.data2);
#endif
                        break;
                    default:
                        break;
                }
                break;

#ifdef __ANDROID__
            // The activity ends (Back, or the system): SDL sends both, and nothing after them
            case SDL_QUIT:
            case SDL_APP_TERMINATING:
                LOG_INFO(DOM, "The activity ends, quitting ...");
                needToQuit = true;
                break;
#endif

            case SDL_DROPFILE:
            {
                char* dropFile = event.drop.file;
                LOG_INFO(DOM, "User dropped a file: "<< dropFile);

                ecs->sendEvent(DropFileEvent{dropFile});

                SDL_free(dropFile);
                break;
            }

            case SDL_KEYUP:
                inputHandler->registerKeyInput(event.key.keysym.scancode, Input::InputState::KEYRELEASED);
                ecs->sendEvent(OnSDLScanCodeReleased{event.key.keysym.scancode, event.key.keysym.mod});
#ifdef __ANDROID__
                // SDL 2.28 takes the back key as a plain key, so the system's back (ending the activity,
                // then SDL_QUIT) runs only when asked. A game that sets SDL_HINT_ANDROID_TRAP_BACK_BUTTON
                // keeps the key for itself
                if (event.key.keysym.scancode == SDL_SCANCODE_AC_BACK and not SDL_GetHintBoolean(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, SDL_FALSE))
                    SDL_AndroidBackButton();
#endif
                break;

            case SDL_KEYDOWN:
                LOG_MILE(DOM, "Key pressed : " << event.key.keysym.scancode);
                // Todo make the key configurable
                // F9 toggles borderless fullscreen. Gated on key.repeat == 0
                // so holding the key doesn't spam the toggle at key-repeat rate.
                if (event.key.keysym.scancode == SDL_SCANCODE_F9 and event.key.repeat == 0)
                {
                    toggleFullscreen();
                }
                inputHandler->registerKeyInput(event.key.keysym.scancode, Input::InputState::KEYPRESSED);
                ecs->sendEvent(OnSDLScanCode{event.key.keysym.scancode, event.key.keysym.mod});
                break;

            case SDL_MOUSEBUTTONDOWN:
                LOG_MILE(DOM, "Button pressed : " << event.button.button);
                inputHandler->registerMouseInput(event.button.button, Input::InputState::MOUSEPRESS);
                break;

            case SDL_MOUSEBUTTONUP:
                inputHandler->registerMouseInput(event.button.button, Input::InputState::MOUSERELEASE);
                break;

            case SDL_FINGERDOWN:
                ecs->sendEvent(OnSDLFingerDown{event.tfinger.x, event.tfinger.y});
                break;

            case SDL_MOUSEMOTION:
            {
                SDL_MouseMotionEvent motion = event.motion;

#ifdef __ANDROID__
                motion.x = toPageUnits(motion.x);
                motion.y = toPageUnits(motion.y);
                motion.xrel = toPageUnits(motion.xrel);
                motion.yrel = toPageUnits(motion.yrel);
#endif

                Point2D currentPos {static_cast<float>(motion.x), static_cast<float>(motion.y)};
                Point2D mouseDelta {(currentPos.x - mousePos->x) * xSensitivity, (currentPos.y - mousePos->y) * ySensitivity};

                inputHandler->registerMouseMove(currentPos, mouseDelta);

                // Forward the raw SDL motion (including xrel/yrel) so FPS-style
                // look controllers can consume the delta directly without
                // racing the main-thread input reset that zeroes mouseDelta.
                ecs->sendEvent(OnSDLMouseMotion{motion.x, motion.y, motion.xrel, motion.yrel});

                *mousePos = currentPos;
                break;
            }

            case SDL_CONTROLLERDEVICEADDED:
                // Todo
                LOG_INFO(DOM, "Gamepad added !");
                break;

            case SDL_CONTROLLERDEVICEREMOVED:
                // Todo
                LOG_INFO(DOM, "Gamepad removed !");
                break;

            case SDL_CONTROLLERBUTTONDOWN:
                LOG_INFO(DOM, "Gamepad Button pressed : " << event.cbutton.button);
                ecs->sendEvent(OnSDLGamepadPressed{event.cbutton.which, event.cbutton.button});
                break;

            case SDL_CONTROLLERBUTTONUP:
                ecs->sendEvent(OnSDLGamepadReleased{event.cbutton.which, event.cbutton.button});
                break;

            case SDL_CONTROLLERAXISMOTION:
                ecs->sendEvent(OnSDLGamepadAxisChanged{event.caxis.which, event.caxis.axis, event.caxis.value});
                break;

            case SDL_TEXTINPUT:
                LOG_MILE(DOM, "MESSAGE: Text input: " << std::string(event.text.text));
                ecs->sendEvent(OnSDLTextInput{std::string(event.text.text)});
                break;

            case SDL_MOUSEWHEEL:
                LOG_MILE(DOM, "MESSAGE: Mouse wheel scrolled: " << event.wheel.y);
                ecs->sendEvent(OnSDLMouseWheel{event.wheel.x, event.wheel.y});
                break;
        }
    }

    void Window::resize(int width, int height)
    {
        LOG_THIS_MEMBER(DOM);

        this->width = width;
        this->height = height;

        windowRequests.setCurrentSize(width, height);

        // std::lock_guard<std::mutex> lock(renderMutex);

        // The window is measured in the page's units, and drawn on the pixels it has: more of
        // them on a dense screen (SDL_WINDOW_ALLOW_HIGHDPI), the same number on any other
        int drawnWidth = width;
        int drawnHeight = height;

        if (window)
            SDL_GL_GetDrawableSize(window, &drawnWidth, &drawnHeight);

        if (drawnWidth <= 0 or drawnHeight <= 0)
        {
            drawnWidth = width;
            drawnHeight = height;
        }

        glViewport(0, 0, drawnWidth, drawnHeight);

        drawablePixelRatio() = width > 0 ? static_cast<float>(drawnWidth) / static_cast<float>(width) : 1.0f;

        auto ent = ecs->getEntity("__MainWindow");
        if (ent and ent->has<PositionComponent>())
        {
            auto pos = ent->get<PositionComponent>();

            pos->setWidth(width);

            pos->setHeight(height);
        }

        // if (areNotAlmostEqual((*screenUi)->width, width))
        // {
        //     (*screenUi)->setWidth(width);
        // }

        // if (areNotAlmostEqual((*screenUi)->height, height))
        // {
        //     (*screenUi)->setHeight(height);
        // }

        ecs->sendEvent(ResizeEvent{static_cast<float>(width), static_cast<float>(height)});
    }

    void Window::setCursorLocked(bool locked)
    {
        if (not window)
            return;

        if (locked)
        {
            SDL_ShowCursor(SDL_DISABLE);

            // Use SDL_GetWindowSize rather than the cached width/height so we
            // stay correct after a resize even if the cache is stale.
            int w = 0, h = 0;
            SDL_GetWindowSize(window, &w, &h);

            const int cx = w / 2;
            const int cy = h / 2;

            SDL_WarpMouseInWindow(window, cx, cy);

            // Keep the engine's own mousePos cache in sync so the next
            // SDL_MOUSEMOTION delta computed in processEvents() is relative
            // to the center, not to the stale pre-warp position.
            if (mousePos)
                *mousePos = Point2D{static_cast<float>(cx), static_cast<float>(cy)};
        }
        else
        {
            SDL_ShowCursor(SDL_ENABLE);
        }
    }

    void Window::toggleFullscreen()
    {
        if (not window)
            return;

        const Uint32 flags = SDL_GetWindowFlags(window);
        const bool currentlyFullscreen = (flags & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;

        // SDL_WINDOW_FULLSCREEN_DESKTOP is a superset of SDL_WINDOW_FULLSCREEN
        // in terms of flag bits, so the check above catches both.
        if (SDL_SetWindowFullscreen(window, currentlyFullscreen ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP) != 0)
        {
            LOG_ERROR(DOM, "SDL_SetWindowFullscreen failed: " << SDL_GetError());
        }
    }

    void Window::render()
    {
#ifdef PROFILE
        PROFILE_FRAME_BEGIN();
#endif

        // Frame-start signal for the ECS pass pacer (N passes per frame)
        ecs->ecsPassPacer.frameStarted();

        // The clipboard is SDL's, used on this (the video) thread only
        Clipboard::service(ecs);

        currentTime = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        static auto lastTime = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();

        masterRenderer->setCurrentTime(currentTime);

        // What scripts asked of the window since the last frame: SDL is called here, on the main thread
        if (auto title = windowRequests.takeTitle(); title and window)
            SDL_SetWindowTitle(window, title->c_str());

        if (auto size = windowRequests.takeSize(); size and window)
        {
            SDL_SetWindowSize(window, size->first, size->second);
            resize(size->first, size->second);
        }

        if (windowRequests.takeColorChange())
            masterRenderer->requestRender();

        masterRenderer->setWindowSize(this->width, this->height);

        bool shouldRedraw = masterRenderer->needRedraw();

        int64_t drawUs = 0;

        if (shouldRedraw)
        {
            const auto clear = windowRequests.clearColor();
            glClearColor(clear[0], clear[1], clear[2], 1.0f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

#ifdef PROFILE
            {
                PROFILE_SCOPE("Render", "Render");
#endif
                const auto drawStart = std::chrono::steady_clock::now();

                masterRenderer->renderAll();

                drawUs = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - drawStart).count();
#ifdef PROFILE
            }
#endif
            swapBuffer();

            masterRenderer->endRender();
        }

        nbFrame++;

        tallyTimings(drawUs);

        lastTime = currentTime;

#ifdef PROFILE
        {
            PROFILE_SCOPE("Input", "Input");
#endif
            inputHandler->updateInput(float(currentTime - lastTime) / 1000);
#ifdef PROFILE
        }

        PROFILE_FRAME_END();
#endif

#ifndef __EMSCRIPTEN__
        // Cap the render loop to the configured target FPS
        // (the browser's requestAnimationFrame already paces Emscripten builds)
        renderFrameLimiter.pace();
#endif
    }

    void Window::tallyTimings(int64_t drawUs)
    {
        const auto now = std::chrono::steady_clock::now();

        if (timingStart == std::chrono::steady_clock::time_point{})
        {
            timingStart = now;
            timingShownAtStart = masterRenderer->getNbShownFrames();
            ecs->passTimer.take();

            return;
        }

        timingFrames++;
        timingDrawUs += drawUs;

        const double seconds = std::chrono::duration<double>(now - timingStart).count();

        if (seconds < 1.0)
            return;

        const auto passes = ecs->passTimer.take();
        const size_t shown = masterRenderer->getNbShownFrames();

        FrameTimings timings;
        timings.framesPerSecond = timingFrames / seconds;
        timings.picturesPerSecond = (shown - timingShownAtStart) / seconds;
        timings.drawMs = timingDrawUs / 1000.0 / timingFrames;
        timings.passesPerSecond = passes.count / seconds;
        timings.passMs = passes.count > 0 ? passes.totalUs / 1000.0 / passes.count : 0.0;
        timings.passMaxMs = passes.maxUs / 1000.0;

        windowRequests.setTimings(timings);

        timingStart = now;
        timingFrames = 0;
        timingDrawUs = 0;
        timingShownAtStart = shown;
    }

    void Window::swapBuffer()
    {
        // Check OpenGL error
#ifdef PROFILE
        {
            PROFILE_SCOPE("SwapBuffer", "GL Error Checking");
#endif
            // In a browser glGetError waits for the GPU to be done with the whole frame, every frame, and a
            // release web build logs nothing: the check is only kept where its message can be read
#if !defined(__EMSCRIPTEN__) || defined(DEBUG)
            GLenum err;
            while ((err = glGetError()) != GL_NO_ERROR)
            {
                LOG_ERROR(DOM, "OpenGL error: " << err);
            }
#endif
#ifdef PROFILE
        }

        {
            PROFILE_SCOPE("SwapBuffer", "Swap");
#endif
            SDL_GL_SwapWindow(window);
#ifdef PROFILE
        }
#endif
    }
}