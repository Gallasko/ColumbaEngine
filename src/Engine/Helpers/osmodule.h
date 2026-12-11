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
        // Runs a command and waits for it: a string through /bin/sh, or a list (the program, then its
        // arguments) run directly; gives {code, out, err}. Not on Windows yet
        // Errors: a command that is neither a string nor a list of strings, or an empty list; options that are not a table, or with a key other than input and cwd, or a value that is not a string; any call on Windows. A command that fails or cannot start is not an error: it gives its code
        static Value nativeCall(VM* vm, int argCount, Value* args);

        // env(name): the variable's value, none when it is not set
        // Errors: a name that is not a string
        static Value nativeEnv(VM* vm, int argCount, Value* args);

        // time(): milliseconds since 1970-01-01 UTC
        // See also: formatTime
        static Value nativeTime(VM* vm, int argCount, Value* args);

        // formatTime(ms, format): `ms` in UTC with strftime's conversions ("%Y-%m-%d")
        // Errors: a time that is not a number or a format that is not a string, a time the system calendar cannot hold, or a result longer than 255 characters (a non-empty format that writes nothing raises the same)
        // See also: time
        static Value nativeFormatTime(VM* vm, int argCount, Value* args);

        // listDir(path): the names in the folder, sorted
        // Errors: a path that is not a string, or that is not a folder
        // See also: isDir, makeDir
        static Value nativeListDir(VM* vm, int argCount, Value* args);

        // isDir(path): whether it is a folder
        // Errors: a path that is not a string
        // See also: listDir, makeDir
        static Value nativeIsDir(VM* vm, int argCount, Value* args);

        // makeDir(path): the folder and its missing parents
        // Errors: a path that is not a string, or a folder it cannot make (no right to, or a file already there)
        // See also: isDir, listDir
        static Value nativeMakeDir(VM* vm, int argCount, Value* args);

        // exit(code): ends the program at once
        // Errors: a code that is not an int
        static Value nativeExit(VM* vm, int argCount, Value* args);
    };
}
