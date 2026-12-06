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

        // A native fun whose C++ an exported executable holds, found in AotRegistry by (name, hash)
        struct ExportedNative
        {
            const char* name;
            const char* hash;
        };

        // What PgCompilerBootstrap --export embeds in the executable it writes (examples/PgCompiler/export.cpp)
        struct ExportedProgram
        {
            const unsigned char* bytecode;
            size_t size;
            const char* script;              // the path given to --export: getArg(1)
            int level;                       // a VmOptimizationLevel
            const ExportedNative* natives;   // nativeCount of them (nullptr when none)
            size_t nativeCount;
        };

        // An exported executable's whole main: info logs when PG_EXPORT_INFO=1, every listed native checked
        // in AotRegistry (one missing: "native fun '<name>' (<hash>) is not in this executable" on stderr, exit 1),
        // getArg as {argv[0], script, argv[1..]}, the program run and reported
        int runExported(int argc, char** argv, const ExportedProgram& program);
    }
}
