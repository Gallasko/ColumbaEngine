#pragma once

#include "Compiler/vm.h"
#include "Compiler/native_module.h"

namespace pg
{
    /**
     * Sz Module
     * The engine's .sz text (serialization.h) to PgScript values and back:
     *
     *   import "sz" as sz
     *   var file = sz.parse(readFile("natives/game.sz"))
     *   writeFile("out.sz", sz.stringify(file))
     *
     * The file is a table: `__version` (its first line), then each top-level object by its name.
     * An object is a table, its class in `__className` (as tableserialization.h names it), its named
     * parts by name, its unnamed objects in order in `__items`. A `Vector` is a list. An attribute is
     * a value by its type: int, size_t and the other integer types an int; float and double a float;
     * bool a bool; string and any other type a string.
     *
     * stringify reads its text back before giving it: a value the format would not give back as it
     * was (a string with a newline, say) is an error naming its path, never a file that reads different.
     */
    class SzModule : public NativeModule
    {
    public:
        // Deeper nesting than this is refused both ways (it also stops a table containing itself)
        static constexpr int MAX_DEPTH = 512;

        // parse gives a new table, so it is not Pure, as copy and split are not
        static inline const NativeSpec parseSpec{"{any}?", {Param("string")}};
        static inline const NativeSpec checkSpec{"string?", {Param("string")}, Pure};
        static inline const NativeSpec stringifySpec{"string", {Param("{any}")}, Pure};

        SzModule()
        {
            addNativeFunction("parse", nativeParse, {parseSpec});
            addNativeFunction("stringify", nativeStringify, {stringifySpec});
            addNativeFunction("check", nativeCheck, {checkSpec});
        }

        // parse(text): the file table, none when the text is not .sz
        static Value nativeParse(VM* vm, int argCount, Value* args);

        // check(text): why the text is not .sz (as parse would find), none when it is
        static Value nativeCheck(VM* vm, int argCount, Value* args);

        // stringify(file): the text parse reads back
        static Value nativeStringify(VM* vm, int argCount, Value* args);
    };
}
