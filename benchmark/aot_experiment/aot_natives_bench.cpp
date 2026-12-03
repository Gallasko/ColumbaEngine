// The experiment's three loops as native funs (natives/*.pg), timed interpreted and as the C++
// tools/gen_natives.pg wrote for them (cmake/typed_natives.cmake). Each script times its own hot call,
// best of its rounds, and prints `time <ns>` and `check <sum>`: the two runs must print the same check.
//
//   taskset -c 3 ./aot_natives_bench            (pi 5000000 7, matmul 150 5, boids 4000 7)
//
// Speedups to compare with the hand-written typed C++ of README.md.

#include "Compiler/aot/registry.h"
#include "Compiler/vm.h"
#include "ECS/entitysystem.h"

#include <chrono>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>

using namespace pg;

namespace
{
    struct Timed
    {
        bool ok = false;
        double ns = 0.0;
        std::string check;
    };

    Timed runScript(const std::string& path, int64_t size, int64_t reps, bool natives)
    {
        aot::AotRegistry::instance().setEnabled(natives);

        EntitySystem ecs;
        ecs.setVMOptimizationLevel(VmOptimizationLevel::O3);
        ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

        VM vm;
        ecs.setupVm(vm);

        vm.defineNative("clockNs", [](VM*, int, Value*) -> Value {
            const auto now = std::chrono::steady_clock::now().time_since_epoch();
            return makeIntValue(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
        });
        vm.defineNative("benchSize", [size](VM*, int, Value*) -> Value { return makeIntValue(size); });
        vm.defineNative("benchReps", [reps](VM*, int, Value*) -> Value { return makeIntValue(reps); });

        Timed out;
        out.ok = vm.interpretFromFile(path) == InterpretResult::OK;

        std::istringstream lines(vm.testOutput);
        std::string line;

        while (std::getline(lines, line))
        {
            if (line.rfind("time ", 0) == 0)
                out.ns = std::stod(line.substr(5));
            else if (line.rfind("check ", 0) == 0)
                out.check = line.substr(6);
        }

        aot::AotRegistry::instance().setEnabled(true);
        return out;
    }
}

int main()
{
    struct Loop
    {
        const char* name;
        int64_t size;
        int64_t reps;
        double handWritten;  // README.md: the hand-written typed C++ over the O3 interpreter
    };

    const Loop loops[] = {
        {"pi", 5000000, 7, 24.5},
        {"matmul", 150, 5, 9.5},
        {"boids", 4000, 7, 5.8},
    };

    int failures = 0;

    for (const Loop& loop : loops)
    {
        const std::string path = std::string(AOT_BENCH_DIR) + "/" + loop.name + ".pg";

        const Timed interpreted = runScript(path, loop.size, loop.reps, false);
        const Timed generated = runScript(path, loop.size, loop.reps, true);

        const bool same = interpreted.ok and generated.ok and interpreted.check == generated.check;
        const double speedup = generated.ns > 0.0 ? interpreted.ns / generated.ns : 0.0;
        const bool fast = speedup >= 0.8 * loop.handWritten;

        std::printf("%-7s interpreted %10.0f us   generated %9.0f us   x%5.1f   hand-written x%4.1f (goal >= x%4.1f)%s%s\n",
                    loop.name, interpreted.ns / 1000.0, generated.ns / 1000.0, speedup, loop.handWritten, 0.8 * loop.handWritten,
                    same ? "" : "   RESULTS DIFFER", fast ? "" : "   BELOW GOAL");

        if (not same)
        {
            std::printf("        check interpreted %s, generated %s\n", interpreted.check.c_str(), generated.check.c_str());
            ++failures;
        }
    }

    return failures;
}
