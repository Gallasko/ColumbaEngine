#include "osmodule.h"
#include "process.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char** environ;
#endif

namespace pg
{
    namespace
    {
        std::string stringArgument(VM* vm, int argCount, Value* args, const char* name)
        {
            if (argCount != 1 or not IS_STRING(args[0]))
                throw std::runtime_error(std::string("os.") + name + " expects one string");
            return vm->asString(args[0]);
        }

        bool isTable(VM* vm, Value value)
        {
            return IS_INSTANCE(value) and vm->asInstance(value)->klass == vm->asClass(vm->tableClassValue());
        }

        Value callResult(VM* vm, int code, const std::string& out, const std::string& err)
        {
            Value table = vm->createTable();

            Value outValue = vm->createString(out);
            Value errValue = vm->createString(err);

            ObjInstance* result = vm->asInstance(table);
            result->setField("code", makeIntValue(code), vm);
            result->setField("out", outValue, vm);
            result->setField("err", errValue, vm);

            return table;
        }

    }

    Value OsModule::nativeCall(VM* vm, int argCount, Value* args)
    {
        if (argCount != 1 and argCount != 2)
            throw std::runtime_error("os.call expects a command and, optionally, a table of options");

        // The command: a string for the shell, or the program and its arguments
        std::vector<std::string> argv;
        if (IS_STRING(args[0]))
        {
            argv = {"sh", "-c", vm->asString(args[0])};
        }
        else if (IS_VECTOR(args[0]))
        {
            for (Value part : vm->asVector(args[0])->fields)
            {
                if (not IS_STRING(part))
                    throw std::runtime_error("os.call: every element of a command list must be a string");
                argv.push_back(vm->asString(part));
            }

            if (argv.empty())
                throw std::runtime_error("os.call: a command list needs at least the program");
        }
        else
        {
            throw std::runtime_error("os.call: the command is a string (run by /bin/sh) or a list of strings (run directly)");
        }

        const bool throughShell = IS_STRING(args[0]);

        std::string input, cwd;
        bool hasCwd = false;

        if (argCount == 2)
        {
            if (not isTable(vm, args[1]))
                throw std::runtime_error("os.call: the options are a table, {input: ..., cwd: ...}");

            ObjInstance* options = vm->asInstance(args[1]);
            if (options->intCount() > 0)
                throw std::runtime_error("os.call: the options take only the keys input and cwd");

            for (size_t slot = 0; slot < options->fieldCount(); ++slot)
            {
                const std::string& key = options->fieldName(slot);
                const Value value = options->fieldValue(slot);

                if (IS_UNDEFINED(value))
                    continue;

                if (key != "input" and key != "cwd")
                    throw std::runtime_error("os.call: unknown option '" + key + "' (input and cwd only)");

                if (not IS_STRING(value))
                    throw std::runtime_error("os.call: the option '" + key + "' must be a string");

                if (key == "input")
                {
                    input = vm->asString(value);
                }
                else
                {
                    cwd = vm->asString(value);
                    hasCwd = true;
                }
            }
        }

#ifdef _WIN32
        (void)throughShell;
        (void)hasCwd;
        throw std::runtime_error("os.call is not available on Windows yet");
#else
        if (throughShell)
            argv[0] = "/bin/sh";

        process::Options options;
        options.input = input;
        if (hasCwd)
            options.cwd = cwd;

        process::Result result = process::run(argv, options);

        // What could not start says so as os.call did: "os.call: cannot ..."
        if (result.code == 127 and result.out.empty() and result.err.rfind("cannot ", 0) == 0)
            result.err = "os.call: " + result.err;

        return callResult(vm, result.code, result.out, result.err);
#endif
    }

    Value OsModule::nativeEnv(VM* vm, int argCount, Value* args)
    {
        const std::string name = stringArgument(vm, argCount, args, "env");
        const char* value = std::getenv(name.c_str());
        return value ? vm->createString(std::string(value)) : makeNoneValue();
    }

    Value OsModule::nativeTime(VM*, int argCount, Value*)
    {
        if (argCount != 0)
            throw std::runtime_error("os.time takes no argument");

        const auto since = std::chrono::system_clock::now().time_since_epoch();
        return makeIntValue(std::chrono::duration_cast<std::chrono::milliseconds>(since).count());
    }

    Value OsModule::nativeFormatTime(VM* vm, int argCount, Value* args)
    {
        if (argCount != 2 or not (IS_INT(args[0]) or IS_DOUBLE(args[0])) or not IS_STRING(args[1]))
            throw std::runtime_error("os.formatTime expects a time in milliseconds and a format string");

        const double ms = IS_INT(args[0]) ? static_cast<double>(AS_INT(args[0])) : AS_DOUBLE(args[0]);
        const std::time_t seconds = static_cast<std::time_t>(std::floor(ms / 1000.0));
        const std::string format = vm->asString(args[1]);

        std::tm utc{};
#ifdef _WIN32
        if (gmtime_s(&utc, &seconds) != 0)
#else
        if (gmtime_r(&seconds, &utc) == nullptr)
#endif
            throw std::runtime_error("os.formatTime: a time out of range");

        if (format.empty())
            return vm->createString(std::string());

        char buffer[256];
        const size_t length = std::strftime(buffer, sizeof(buffer), format.c_str(), &utc);
        if (length == 0)
            throw std::runtime_error("os.formatTime: the result is longer than 255 characters");

        return vm->createString(std::string(buffer, length));
    }

    Value OsModule::nativeListDir(VM* vm, int argCount, Value* args)
    {
        const std::string path = stringArgument(vm, argCount, args, "listDir");

        std::error_code error;
        if (not std::filesystem::is_directory(path, error))
            throw std::runtime_error("os.listDir: '" + path + "' is not a folder");

        std::vector<std::string> names;
        for (const auto& entry : std::filesystem::directory_iterator(path, error))
            names.push_back(entry.path().filename().string());

        if (error)
            throw std::runtime_error("os.listDir: cannot read '" + path + "': " + error.message());

        std::sort(names.begin(), names.end());

        Value list = vm->createVector();
        for (const auto& name : names)
        {
            Value item = vm->createString(name);
            vm->asVector(list)->fields.push_back(item);
        }
        return list;
    }

    Value OsModule::nativeIsDir(VM* vm, int argCount, Value* args)
    {
        const std::string path = stringArgument(vm, argCount, args, "isDir");
        std::error_code error;
        return makeBoolValue(std::filesystem::is_directory(path, error));
    }

    Value OsModule::nativeMakeDir(VM* vm, int argCount, Value* args)
    {
        const std::string path = stringArgument(vm, argCount, args, "makeDir");

        std::error_code error;
        std::filesystem::create_directories(path, error);
        if (error or not std::filesystem::is_directory(path))
            throw std::runtime_error("os.makeDir: cannot make '" + path + "'" + (error ? ": " + error.message() : std::string(": something else is there")));

        return makeNoneValue();
    }

    Value OsModule::nativeExit(VM*, int argCount, Value* args)
    {
        if (argCount != 1 or not IS_INT(args[0]))
            throw std::runtime_error("os.exit expects an int exit code");

        std::cout.flush();
        std::cerr.flush();
        std::exit(static_cast<int>(AS_INT(args[0])));
    }
}
