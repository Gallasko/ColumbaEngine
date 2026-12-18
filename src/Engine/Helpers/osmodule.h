#pragma once

#include "Compiler/vm.h"
#include "Compiler/native_module.h"

namespace pg
{
    /**
     * Os Module
     * Runs commands and reads the environment, the time and folders; available only to the
     * command-line tool and desktop Columba programs. EntitySystem::setupVm never registers it, so
     * a game, a mod or the web build cannot run a command.
     *
     *   import "os" as os
     *   var r = os.call(["git", "log", "--oneline", "-5"])   // a list runs directly, no shell
     *   var s = os.call("git log --oneline | wc -l")         // a string runs through /bin/sh -c (cmd.exe /d /s /c on Windows)
     *   var a = os.call(["cat"], {input: "text", cwd: "/tmp"})
     *   // r.code, r.out, r.err
     *
     * A command that fails returns its exit code; a command that cannot start returns 127 with the reason
     * in err; a command killed by a signal returns 128 + the signal number. Only invalid arguments raise
     * script errors. On Windows, a program's text output is returned as written, with CRLF line endings.
     */
    class OsModule : public NativeModule
    {
    public:
        OsModule()
        {
            addNativeFunction("call", nativeCall, {callSpec, callWithOptionsSpec});
            addNativeFunction("env", nativeEnv, {envSpec});
            addNativeFunction("time", nativeTime, {timeSpec});
            addNativeFunction("formatTime", nativeFormatTime, {formatTimeSpec});
            addNativeFunction("listDir", nativeListDir, {listDirSpec});
            addNativeFunction("isDir", nativeIsDir, {isDirSpec});
            addNativeFunction("makeDir", nativeMakeDir, {makeDirSpec});
            addNativeFunction("exit", nativeExit, {exitSpec});
        }

        // What each function takes and gives (native_spec.h). All read or change state outside their
        // arguments (a process, the environment, the clock, the C locale strftime names months by, the
        // folders), so a call is neither dropped nor moved; none keeps or writes a script value
        static inline const NativeSpec callSpec{"{any}", {Param("string|[string]").named("command")}, Outside};
        static inline const NativeSpec callWithOptionsSpec{"{any}", {Param("string|[string]").named("command"), Param("{string}").named("options")}, Outside};
        static inline const NativeSpec envSpec{"string?", {Param("string").named("name")}, Outside};
        static inline const NativeSpec timeSpec{"int", {}, Outside};
        static inline const NativeSpec formatTimeSpec{"string", {Param("int|float").named("ms"), Param("string").named("format")}, Outside};
        static inline const NativeSpec listDirSpec{"[string]", {Param("string").named("path")}, Outside};
        static inline const NativeSpec isDirSpec{"bool", {Param("string").named("path")}, Outside};
        static inline const NativeSpec makeDirSpec{"none", {Param("string").named("path")}, Outside};
        // Never returns: std::exit, after flushing stdout and stderr
        static inline const NativeSpec exitSpec{"none", {Param("int").named("code")}, Outside};

        // call(command) / call(command, {input, cwd})
        // Runs a command, waits for it to finish and returns {code, out, err}; a string runs through /bin/sh
        // (cmd.exe on Windows), and a list (the program, then its arguments) runs directly
        // Errors: the command is neither a string nor a list of strings, or is an empty list; the options are not a table, have a key other than input and cwd, or have a value that is not a string. A command that fails or cannot start is not an error; its exit code is returned
        static Value nativeCall(VM* vm, int argCount, Value* args);

        // env(name): returns the value of the environment variable, or none when it is not set
        // Errors: the name is not a string
        static Value nativeEnv(VM* vm, int argCount, Value* args);

        // time(): returns the number of milliseconds since 1970-01-01 UTC
        // See also: formatTime
        static Value nativeTime(VM* vm, int argCount, Value* args);

        // formatTime(ms, format): formats the time `ms` in UTC with strftime's conversions ("%Y-%m-%d")
        // Errors: the time is not a number or the format is not a string, the time is outside the range of the system calendar, or the result is longer than 255 characters (a non-empty format that produces no output raises the same error)
        // See also: time
        static Value nativeFormatTime(VM* vm, int argCount, Value* args);

        // listDir(path): returns the sorted names of the entries in the folder
        // Errors: the path is not a string, or is not a folder
        // See also: isDir, makeDir
        static Value nativeListDir(VM* vm, int argCount, Value* args);

        // isDir(path): returns whether the path is a folder
        // Errors: the path is not a string
        // See also: listDir, makeDir
        static Value nativeIsDir(VM* vm, int argCount, Value* args);

        // makeDir(path): creates the folder and any missing parent folders
        // Errors: the path is not a string, or the folder cannot be created (no permission, or a file already exists there)
        // See also: isDir, listDir
        static Value nativeMakeDir(VM* vm, int argCount, Value* args);

        // exit(code): ends the program immediately
        // Errors: the code is not an int
        static Value nativeExit(VM* vm, int argCount, Value* args);
    };
}
