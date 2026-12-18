#pragma once

#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>

#include "Compiler/vm.h"
#include "Compiler/native_module.h"

#include "logger.h"

namespace pg
{
    /**
     * Log Module
     * Lets a script print through the engine and configure the filters of a log sink
     */
    class LogNativeModule : public NativeModule
    {
    public:
        LogNativeModule(std::shared_ptr<Logger::LogSink> sink)
        {
            // Prints its arguments on the terminal, concatenated without separators, after the prefix "[Script]: "
            // Errors: an argument is not a bool, a number or a string (none also raises an error)
            addNativeFunction("log", [](VM* vm, int argCount, Value* args) -> Value {
                std::string output;

                for (int i = 0; i < argCount; ++i)
                {
                    output += vm->valueToElement(args[i]).toString();
                }

                std::cout << "[Script]: " << output << std::endl;

                return makeBoolValue(true);
            }, {logSpec});

            // Hides the engine logs of a scope, under the given filter name
            //
            // Errors logged in that scope are still shown unless the third argument is false. Returns false
            // when there is no log sink.
            // Errors: the name or the scope is not a string, or the third argument is not a bool
            // See also: addFilterLevel
            addNativeFunction("addFilterScope", [sink](VM* vm, int argCount, Value* args) -> Value {
                if (argCount < 2 or argCount > 3)
                {
                    throw std::runtime_error("addFilterScope expects 2 or 3 arguments (name, scope, bypassErrors)");
                }

                if (not IS_STRING(args[0]) or not IS_STRING(args[1]))
                {
                    throw std::runtime_error("addFilterScope expects the name and the scope to be strings");
                }

                bool bypassErrors = true;

                if (argCount == 3)
                {
                    if (not IS_BOOL(args[2]))
                    {
                        throw std::runtime_error("addFilterScope expects the third argument to be a boolean (bypassErrors)");
                    }

                    bypassErrors = AS_BOOL(args[2]);
                }

                if (not sink)
                {
                    LOG_ERROR("Log Module", "Trying to add a filter to a sinkless log module");

                    return makeBoolValue(false);
                }

                sink->addFilter(vm->asString(args[0]), new Logger::LogSink::FilterScope(vm->asString(args[1]), true, bypassErrors));

                return makeBoolValue(true);
            }, {addFilterScopeSpec, addFilterScopeBypassSpec});

            // Hides the engine logs of a level ("log", "info", "mile", "test" or "error"), under the given filter
            // name, and returns false for an unknown level
            // Errors: the name or the level is not a string
            // See also: addFilterScope
            addNativeFunction("addFilterLevel", [sink](VM* vm, int argCount, Value* args) -> Value {
                const static std::unordered_map<std::string, Logger::InfoLevel> stringToLevel = {
                    {"log",   Logger::InfoLevel::log},
                    {"info",  Logger::InfoLevel::info},
                    {"mile",  Logger::InfoLevel::mile},
                    {"test",  Logger::InfoLevel::test},
                    {"error", Logger::InfoLevel::error}
                };

                if (argCount != 2)
                {
                    throw std::runtime_error("addFilterLevel expects exactly 2 arguments (name, level)");
                }

                if (not IS_STRING(args[0]) or not IS_STRING(args[1]))
                {
                    throw std::runtime_error("addFilterLevel expects the name and the level to be strings");
                }

                const auto level = vm->asString(args[1]);

                const auto it = stringToLevel.find(level);

                if (it == stringToLevel.end())
                {
                    LOG_ERROR("Log Module", "Trying to filter an unknown log level: " << level);

                    return makeBoolValue(false);
                }

                if (not sink)
                {
                    LOG_ERROR("Log Module", "Trying to add a filter to a sinkless log module");

                    return makeBoolValue(false);
                }

                sink->addFilter(vm->asString(args[0]), new Logger::LogSink::FilterLogLevel(it->second));

                return makeBoolValue(true);
            }, {addFilterLevelSpec});

            // Turns the terminal's verbose log details on or off, and returns false when the logs do not go to a terminal
            // Errors: the argument is not a bool
            // See also: log
            addNativeFunction("setVerboseLogs", [sink](VM*, int argCount, Value* args) -> Value {
                if (argCount != 1 or not IS_BOOL(args[0]))
                {
                    throw std::runtime_error("setVerboseLogs expects exactly 1 boolean argument (enabled)");
                }

                auto terminal = dynamic_cast<TerminalSink*>(sink.get());

                if (not terminal)
                {
                    LOG_ERROR("Log Module", "Cannot set verbose logs, sink is not a TerminalSink");

                    return makeBoolValue(false);
                }

                terminal->setVerboseInfo(AS_BOOL(args[0]));

                return makeBoolValue(true);
            }, {setVerboseLogsSpec});
        }

        // What each function takes and gives (native_spec.h). All write outside their arguments (the
        // terminal, the log sink's filters), so a call is neither dropped nor moved; none keeps or writes
        // a script value. log turns each argument to text through VM::valueToElement, which raises on
        // anything but a bool, a number or a string (none included)
        static inline const NativeSpec logSpec{"bool", {Param("bool|int|float|string...").named("values")}, Outside};
        static inline const NativeSpec addFilterScopeSpec{"bool", {Param("string").named("name"), Param("string").named("scope")}, Outside};
        static inline const NativeSpec addFilterScopeBypassSpec{"bool", {Param("string").named("name"), Param("string").named("scope"), Param("bool").named("bypassErrors")}, Outside};
        static inline const NativeSpec addFilterLevelSpec{"bool", {Param("string").named("name"), Param("string").named("level")}, Outside};
        static inline const NativeSpec setVerboseLogsSpec{"bool", {Param("bool").named("enabled")}, Outside};
    };
}
