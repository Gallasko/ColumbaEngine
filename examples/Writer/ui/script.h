#pragma once

#include "ECS/entitysystem.h"

#include <chrono>
#include <string>
#include <vector>

// For checking the window by screenshots, as the editor demo does: with WRITER_SCRIPT set, plays
// timed steps as a mouse and a keyboard would, separated by ';':
//   "2 click 1124 64; 3 wheel -5; 4 type Hello; 5 key ctrl+s; 6 key escape; 7 sh echo x >> file; 9 quit"
// (wheel: up when positive, at the pointer's last click)
// (key: [ctrl+][shift+] s, l, escape, enter, end, home, left, right, up, down; "end" alone: ctrl+end)
// (seconds since the start, then the step). Prints each step to stdout
namespace writer
{
    struct ScriptSystem : public pg::System<pg::InitSys>
    {
        struct Step
        {
            double at = 0.0;
            std::string action;
            std::vector<std::string> args;
        };

        explicit ScriptSystem(const std::string& script);

        std::string getSystemName() const override { return "Writer Script System"; }
        void init() override { start = std::chrono::steady_clock::now(); }
        void execute() override;

        std::vector<Step> steps;
        size_t next = 0;
        double releaseAt = -1.0;        // a click's button goes up a moment after it went down
        std::chrono::steady_clock::time_point start;
    };
}
