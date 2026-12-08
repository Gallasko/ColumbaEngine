#pragma once

#include <cstdarg>
#include <mutex>
#include <memory>
#include <chrono>
#include <cstdint>

// Todo see if we support multiple window rendering in which case we need to correctly send the events to correct window

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <SDL2/SDL.h>
#include <SDL_opengles2.h>
// #include <SDL_opengl_glext.h>
#include <GLES2/gl2.h>
// #include <GLFW/glfw3.h>
#endif

// The GL include hub: PG_GLES, GLEW or the ES headers by platform
#include "Helpers/openglobject.h"

#include <ECS/entityref.h>

#include <Profiler/framelimiter.h>
#include <Systems/windowrequests.h>

namespace pg
{
    // Forward declarations
    class EntitySystem;
    class Input;
    // class UiComponent;
    struct VM;
    class MasterRenderer;
    struct AudioSystem;
    using _unique_id = uint64_t;
    template<typename T> struct CompRef;
    struct Point2D;

    /**
     * @brief The app sent to the background or brought back (Android)
     *
     * SDL_APP_WILLENTERBACKGROUND: the ecs is stopped, then the save is written on it. The app may be
     * killed once hidden, so all of it is done before this returns. SDL_APP_DIDENTERFOREGROUND: the ecs is
     * started again. Any other event changes nothing.
     */
    void handleAppLifecycle(EntitySystem& ecs, uint32_t sdlEventType);

    class Window
    {
    public:
        Window(const std::string &title, const std::string& savePath = "save/savedata.sz");
        virtual ~Window();

        bool init(int width, int height, bool isFullscreen, SDL_Window* sdlWindow = nullptr);
        virtual bool initEngine();

        virtual void processEvents(const SDL_Event& event);

        void resize(int width, int height);

        virtual void render();

        inline void receivedQuitRequest() { needToQuit = true; }

        inline bool requestQuit() const { return needToQuit; }

        const Input * getInputHandler() const { return inputHandler; }

        // Hide + pin the cursor to the window center (manual relative-mouse
        // mode that works on WSL where SDL_SetRelativeMouseMode is unreliable).
        // Call with false to restore the system cursor in place.
        void setCursorLocked(bool locked);

        // Current window size in pixels. Exposed so input/look controllers
        // can do edge-based cursor recentering without re-querying SDL.
        int getWidth()  const { return width; }
        int getHeight() const { return height; }

        // Toggle between windowed and borderless-fullscreen (desktop
        // resolution). Bound to F10 in processEvents.
        void toggleFullscreen();

        // The app sent to the background or brought back: back in the foreground, the OpenGL context is
        // made current first, and the app quits if it was lost. Called by an SDL event watch on Android.
        void onAppLifecycle(uint32_t sdlEventType);

    public:
        EntitySystem* ecs;

        /** Script vm of the window, runs the boot scripts (res/logManager.pg, res/setupRenderer.pg, res/sysRegister.pg) */
        VM* vm = nullptr;

        MasterRenderer *masterRenderer = nullptr;

        /** Paces the render loop when a target FPS is set (0 = uncapped).
         *  Wired to EngineConfig::targetFPS; runtime-adjustable. */
        FrameLimiter renderFrameLimiter;

        /** What scripts ask of the window (the window module): applied at the start of each frame */
        WindowRequests windowRequests;

    protected:
        void swapBuffer();

        /** Adds a frame to the second being timed; a second spent, gives windowRequests its timings */
        void tallyTimings(int64_t drawUs);

    private:
        SDL_Window* window = nullptr;
        SDL_GLContext context;

        std::string title;
        bool needToQuit = false;

        uint64_t currentTime = 0;

        uint32_t nbFrame = 0;

        // The second being timed (render thread): its start, its frames, its drawing time, the pictures shown before it
        std::chrono::steady_clock::time_point timingStart{};
        int64_t timingFrames = 0;
        int64_t timingDrawUs = 0;
        size_t timingShownAtStart = 0;

        int width = 1, height = 1;

        Input *inputHandler = nullptr;
        AudioSystem *audioSystem = nullptr;

        EntityRef screenEntity;
        // CompRef<UiComponent>* screenUi;

        Point2D* mousePos;

        std::mutex renderMutex;

        float xSensitivity = 1.0f;
        float ySensitivity = 1.0f;

        // Todo: remove this
        void* terminalSink; // std::shared_ptr<Logger::LogSink>
    };
}