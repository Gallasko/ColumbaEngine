#pragma once

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"

#include <string>
#include <vector>

namespace pg
{
    /**
     * What a script run needs beyond the engine library: the command-line tools and the exported
     * programs both run through it, so a script behaves the same in either. The library links no
     * engine itself; each consumer links its own.
     */
    namespace host
    {
        struct Options
        {
            VmOptimizationLevel level = VmOptimizationLevel::O3;
            bool profiling = false;
            std::vector<std::string> args;   // what getArg reads: [0] the binary, [1] the script, then the user's
        };

        // The terminal sink the CLI sets: info logs only when asked
        void setLogSink(bool showInfo);

        // The CLI's VM: the level on ecs, ecs.setupVm(vm), the os module, and the natives log, getArg, getArgCount
        // (getArg out of range gives ""). Profiling enabled when asked
        void setupVm(EntitySystem& ecs, VM& vm, const Options& options);

        // A compiled program held in memory
        InterpretResult runBytecode(VM& vm, const std::vector<char>& bytecode, const std::string& scriptName);

        // vm.testOutput and the result's log line, as the CLI prints them; 0 when the program ran, 1 otherwise
        int report(VM& vm, InterpretResult result);
    }
}
