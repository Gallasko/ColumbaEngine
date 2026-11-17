#include "script.h"

#include "Input/inputcomponent.h"
#include "Input/sdlevents.h"
#include "Helpers/process.h"

#include <iostream>
#include <sstream>

#ifdef _WIN32
#include <SDL.h>
#else
#include <SDL2/SDL.h>
#endif

using namespace pg;

namespace writer
{
    ScriptSystem::ScriptSystem(const std::string& script)
    {
        std::stringstream all(script);
        std::string part;
        while (std::getline(all, part, ';'))
        {
            std::stringstream words(part);
            Step step;
            if (not (words >> step.at >> step.action))
                continue;
            if (step.action == "type" or step.action == "sh")
            {
                std::string rest;
                std::getline(words, rest);
                if (not rest.empty() and rest[0] == ' ')
                    rest.erase(0, 1);
                step.args.push_back(rest);
            }
            else
            {
                std::string word;
                while (words >> word)
                    step.args.push_back(word);
            }
            steps.push_back(step);
        }
    }

    void ScriptSystem::execute()
    {
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (releaseAt >= 0.0 and seconds >= releaseAt)
        {
            releaseAt = -1.0;
            SDL_Event up{};
            up.type = SDL_MOUSEBUTTONUP;
            up.button.button = SDL_BUTTON_LEFT;
            SDL_PushEvent(&up);
        }
        while (next < steps.size() and steps[next].at <= seconds)
        {
            const Step& step = steps[next++];
            if (step.action == "click" and step.args.size() == 2)
            {
                // Through SDL, as the mouse does, so the engine's click areas take it too
                SDL_Event motion{};
                motion.type = SDL_MOUSEMOTION;
                motion.motion.x = std::stoi(step.args[0]);
                motion.motion.y = std::stoi(step.args[1]);
                SDL_PushEvent(&motion);
                SDL_Event down{};
                down.type = SDL_MOUSEBUTTONDOWN;
                down.button.button = SDL_BUTTON_LEFT;
                SDL_PushEvent(&down);
                releaseAt = seconds + 0.15;
            }
            else if (step.action == "wheel" and step.args.size() == 1)
            {
                SDL_Event wheel{};
                wheel.type = SDL_MOUSEWHEEL;
                wheel.wheel.y = std::stoi(step.args[0]);
                SDL_PushEvent(&wheel);
            }
            else if (step.action == "quit")
            {
                // Closes the window as its close button does, so the app's destructors run
                SDL_Event quit{};
                quit.type = SDL_WINDOWEVENT;
                quit.window.event = SDL_WINDOWEVENT_CLOSE;
                SDL_PushEvent(&quit);
            }
            else if (step.action == "sh" and step.args.size() == 1)
                process::run({"sh", "-c", step.args[0]}, {});
            else if (step.action == "type" and step.args.size() == 1)
                ecsRef->sendEvent(OnSDLTextInput{step.args[0]});
            else if (step.action == "key" and step.args.size() == 1)
            {
                const std::string& key = step.args[0];
                if (key == "ctrl+s")
                    ecsRef->sendEvent(OnSDLScanCode{SDL_SCANCODE_S, KMOD_CTRL});
                else if (key == "escape")
                    ecsRef->sendEvent(OnSDLScanCode{SDL_SCANCODE_ESCAPE, 0});
                else if (key == "enter")
                    ecsRef->sendEvent(OnSDLScanCode{SDL_SCANCODE_RETURN, 0});
                else if (key == "end")
                    ecsRef->sendEvent(OnSDLScanCode{SDL_SCANCODE_END, KMOD_CTRL});
            }
            std::cout << "[writer script] " << step.at << " " << step.action << std::endl;
        }
    }
}
