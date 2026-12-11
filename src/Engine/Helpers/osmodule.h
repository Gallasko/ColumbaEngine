#pragma once

#include "Compiler/vm.h"
#include "Compiler/native_module.h"

namespace pg
{
    /**
     * Os Module
     * Commands, the environment, time and folders, for the command-line tool and desktop Columba
     * programs only: never registered by EntitySystem::setupVm, so a game, a mod or the web build
     * cannot run a command.
     *
     *   import "os" as os
     *   var r = os.call(["git", "log", "--oneline", "-5"])   // a list runs directly, no shell
     *   var s = os.call("git log --oneline | wc -l")         // a string runs through /bin/sh -c (cmd.exe /d /s /c on Windows)
     *   var a = os.call(["cat"], {input: "text", cwd: "/tmp"})
     *   // r.code, r.out, r.err
     *
     * A command that fails gives its code; one that cannot start gives 127 and the reason in err;
     * one killed by a signal gives 128 + the signal. Only wrong arguments are script errors. On Windows a
     * program's text output comes as it writes it, with CRLF line ends.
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
        static inline const NativeSpec callSpec{"{any}", {Param("string|[string]")}, Outside};
        static inline const NativeSpec callWithOptionsSpec{"{any}", {Param("string|[string]"), Param("{string}")}, Outside};
        static inline const NativeSpec envSpec{"string?", {Param("string")}, Outside};
        static inline const NativeSpec timeSpec{"int", {}, Outside};
        static inline const NativeSpec formatTimeSpec{"string", {Param("int|float"), Param("string")}, Outside};
        static inline const NativeSpec listDirSpec{"[string]", {Param("string")}, Outside};
        static inline const NativeSpec isDirSpec{"bool", {Param("string")}, Outside};
        static inline const NativeSpec makeDirSpec{"none", {Param("string")}, Outside};
        // Never returns: std::exit, after flushing stdout and stderr
        static inline const NativeSpec exitSpec{"none", {Param("int")}, Outside};

        // call(command) / call(command, {input, cwd})
        // Runs a command and waits for it: a string through /bin/sh, or a list (the program, then its
        // arguments) run directly; gives {code, out, err}. Not on Windows yet
        static Value nativeCall(VM* vm, int argCount, Value* args);

        // env(name): the variable's value, none when it is not set
        static Value nativeEnv(VM* vm, int argCount, Value* args);

        // time(): milliseconds since 1970-01-01 UTC
        static Value nativeTime(VM* vm, int argCount, Value* args);

        // formatTime(ms, format): `ms` in UTC with strftime's conversions ("%Y-%m-%d")
        static Value nativeFormatTime(VM* vm, int argCount, Value* args);

        // listDir(path): the names in the folder, sorted
        static Value nativeListDir(VM* vm, int argCount, Value* args);

        // isDir(path): whether it is a folder
        static Value nativeIsDir(VM* vm, int argCount, Value* args);

        // makeDir(path): the folder and its missing parents
        static Value nativeMakeDir(VM* vm, int argCount, Value* args);

        // exit(code): ends the program at once
        static Value nativeExit(VM* vm, int argCount, Value* args);
    };
}
