#include "stdafx.h"

#include "playground.h"

#include <iostream>
#include <sstream>

#include "Compiler/vm.h"

namespace pg
{
    namespace
    {
        // std::cout goes to a buffer for its lifetime, and back even when an exception leaves
        struct CoutToBuffer
        {
            std::ostringstream buffer;
            std::streambuf* saved;

            CoutToBuffer() : saved(std::cout.rdbuf(buffer.rdbuf())) {}
            ~CoutToBuffer() { std::cout.rdbuf(saved); }
        };
    }

    std::string bytecodeListing(EntitySystem& ecs, const std::string& script, bool& compiled)
    {
        CoutToBuffer capture;

        compiled = false;

        // The ECS sets a VM's passes from its level: O0 for the listing, then its own level back
        const auto level = ecs.getVMOptimizationLevel();
        ecs.setVMOptimizationLevel(VmOptimizationLevel::O0);

        try
        {
            VM vm;
            ecs.setupVm(vm);
            vm.printFinalBytecode = true;

            compiled = vm.interpretFromFile(script, true) == InterpretResult::OK;
        }
        catch (const std::exception&)
        {
            compiled = false;
        }

        ecs.setVMOptimizationLevel(level);

        return capture.buffer.str();
    }

    void writePlaygroundLine(std::ostream& out, const std::string& tag, const std::string& text)
    {
        std::istringstream lines(text);
        std::string line;

        while (std::getline(lines, line))
            out << "@pg:" << tag << " " << line << "\n";

        out.flush();
    }

    void writePlaygroundStopped(std::ostream& out, bool& stopped)
    {
        if (stopped)
            return;

        stopped = true;
        out << "@pg:stopped" << std::endl;
    }
}
