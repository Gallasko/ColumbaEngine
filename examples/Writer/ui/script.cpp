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
                // [ctrl+][shift+]<name>; "end" alone is the document's end (ctrl+end)
                std::string key = step.args[0];
                int mod = 0;
                for (const auto& [prefix, bit] : {std::pair<std::string, int>{"ctrl+", KMOD_CTRL}, {"shift+", KMOD_SHIFT}, {"ctrl+", KMOD_CTRL}})
                    if (key.rfind(prefix, 0) == 0)
                    {
                        mod |= bit;
                        key = key.substr(prefix.size());
                    }
                if (key == "end" and mod == 0)
                    mod = KMOD_CTRL;
                static const std::vector<std::pair<std::string, SDL_Scancode>> names{
                    {"s", SDL_SCANCODE_S}, {"l", SDL_SCANCODE_L}, {"escape", SDL_SCANCODE_ESCAPE}, {"enter", SDL_SCANCODE_RETURN},
                    {"end", SDL_SCANCODE_END}, {"home", SDL_SCANCODE_HOME}, {"left", SDL_SCANCODE_LEFT}, {"right", SDL_SCANCODE_RIGHT},
                    {"up", SDL_SCANCODE_UP}, {"down", SDL_SCANCODE_DOWN}};
                for (const auto& [name, code] : names)
                    if (key == name)
                        ecsRef->sendEvent(OnSDLScanCode{code, static_cast<uint16_t>(mod)});
            }
            std::cout << "[writer script] " << step.at << " " << step.action << std::endl;
        }
    }
}
