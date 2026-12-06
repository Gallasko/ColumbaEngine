#include "stdafx.h"

#include "scripthost.h"

#include "logger.h"
#include "ECS/entitysystem.h"
#include "ECS/loggersystem.h"
#include "Helpers/osmodule.h"
#include "Compiler/aot/registry.h"

#include <cstdlib>
#include <iostream>
#include <memory>

namespace pg
{
    namespace host
    {
        namespace
        {
            static const char *const DOM = "App";

            Value nativeLogInfo(VM* vm, int argCount, Value* args)
            {
                if (argCount != 1)
                    throw std::runtime_error("logInfo expects exactly one argument");

                if (IS_STRING(args[0]))
                    LOG_INFO(DOM, vm->asString(args[0]));
                else if (IS_INT(args[0]))
                    LOG_INFO(DOM, AS_INT(args[0]));
                else if (IS_BOOL(args[0]))
                    LOG_INFO(DOM, AS_BOOL(args[0]));
                else if (IS_DOUBLE(args[0]))
                    LOG_INFO(DOM, AS_DOUBLE(args[0]));
                else
                    LOG_INFO(DOM, "Unsupported type for logInfo");

                return makeBoolValue(true);
            }
        }

        void setLogSink(bool showInfo)
        {
            auto terminalSink = std::shared_ptr<Logger::LogSink>(Logger::registerSink<TerminalSink>());

            auto* sink = dynamic_cast<TerminalSink*>(terminalSink.get());
            if (sink)
                sink->setVerboseInfo(false);  // Disable verbose info (domain, file, function)

            terminalSink->addFilter("log", new Logger::LogSink::FilterLogLevel(Logger::InfoLevel::log));
            terminalSink->addFilter("mile", new Logger::LogSink::FilterLogLevel(Logger::InfoLevel::mile));
            terminalSink->addFilter("test", new Logger::LogSink::FilterLogLevel(Logger::InfoLevel::test));
            terminalSink->addFilter("warn", new Logger::LogSink::FilterLogLevel(Logger::InfoLevel::warning));

            if (not showInfo)
                terminalSink->addFilter("info", new Logger::LogSink::FilterLogLevel(Logger::InfoLevel::info));
        }

        void setupVm(EntitySystem& ecs, VM& vm, const Options& options)
        {
            ecs.setVMOptimizationLevel(options.level);

            if (options.profiling)
                vm.enableProfiling();

            ecs.setupVm(vm);
            // Commands, the environment and folders: for tools run from the command line, never for games
            vm.addNativeModule("os", OsModule{});

            vm.defineNative("log", nativeLogInfo);

            const auto args = options.args;

            vm.defineNative("getArg", [args](VM* vmArg, int argCount, Value* values) -> Value {
                if (argCount != 1)
                    throw std::runtime_error("getArg expects exactly 1 argument (index)");

                if (not IS_INT(values[0]))
                    throw std::runtime_error("getArg expects an integer argument");

                const int64_t index = AS_INT(values[0]);

                if (index < 0 or index >= static_cast<int64_t>(args.size()))
                    return vmArg->createString("");

                return vmArg->createString(args[index]);
            });

            vm.defineNative("getArgCount", [args](VM*, int argCount, Value*) -> Value {
                if (argCount != 0)
                    throw std::runtime_error("getArgCount expects no arguments");

                return makeIntValue(static_cast<int64_t>(args.size()));
            });
        }

        InterpretResult runBytecode(VM& vm, const std::vector<char>& bytecode, const std::string& scriptName)
        {
            return vm.interpretFromCachedBytecode(bytecode, 0, scriptName);
        }

        int report(VM& vm, InterpretResult result)
        {
            switch (result)
            {
                case InterpretResult::OK:
                    LOG_INFO(DOM, "File executed successfully");

                    std::cout << vm.testOutput << std::endl;

                    return 0;
                case InterpretResult::COMPILE_ERROR:
                    LOG_ERROR(DOM, "Compile error occurred");
                    break;
                case InterpretResult::RUNTIME_ERROR:
                    // What ran before the error still printed
                    std::cout << vm.testOutput << std::endl;
                    LOG_ERROR(DOM, "Runtime error occurred");
                    break;
            }

            return 1;
        }

        int runExported(int argc, char** argv, const ExportedProgram& program)
        {
            // As the CLI's main: its print speed and its output order
            std::ios_base::sync_with_stdio(false);

            const char* info = std::getenv("PG_EXPORT_INFO");
            setLogSink(info and std::string(info) == "1");

            // A native the payload names but this executable lacks would run as bytecode unnoticed: refused
            for (size_t i = 0; i < program.nativeCount; ++i)
            {
                const ExportedNative& native = program.natives[i];

                if (not aot::AotRegistry::instance().find(native.name, native.hash))
                {
                    std::cerr << "native fun '" << native.name << "' (" << native.hash << ") is not in this executable" << std::endl;
                    return 1;
                }
            }

            Options options;
            options.level = static_cast<VmOptimizationLevel>(program.level);
            options.args = {argc > 0 ? argv[0] : "", program.script};

            for (int i = 1; i < argc; i++)
                options.args.push_back(argv[i]);

            EntitySystem ecs;

            auto vm = std::make_unique<VM>();

            setupVm(ecs, *vm, options);

            const std::vector<char> bytecode(program.bytecode, program.bytecode + program.size);

            return report(*vm, runBytecode(*vm, bytecode, program.script));
        }
    }
}
