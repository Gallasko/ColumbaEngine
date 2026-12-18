#pragma once

#include "Compiler/vm.h"
#include "Compiler/native_module.h"

namespace pg
{
    /**
     * Sz Module
     * Converts the engine's .sz text (serialization.h) to PgScript values and back:
     *
     *   import "sz" as sz
     *   var file = sz.parse(readFile("natives/game.sz"))
     *   writeFile("out.sz", sz.stringify(file))
     *
     * A file is a table holding `__version` (the first line of the file), then each top-level object
     * under its name. An object is a table with its class in `__className` (as tableserialization.h
     * names it), its named parts under their names, and its unnamed objects, in order, in `__items`.
     * A `Vector` is a list. An attribute is converted according to its type: int, size_t and the other
     * integer types become an int; float and double a float; bool a bool; string and any other type a string.
     *
     * stringify parses its output again before returning it: a value that the format cannot reproduce
     * exactly (for example, a string with a newline) raises an error naming the value's path, so
     * stringify never returns a file that reads back differently.
     */
    class SzModule : public NativeModule
    {
    public:
        // Deeper nesting than this is refused both ways (it also stops a table containing itself)
        static constexpr int MAX_DEPTH = 512;

        // parse gives a new table, so it is not Pure, as copy and split are not
        static inline const NativeSpec parseSpec{"{any}?", {Param("string").named("text")}};
        static inline const NativeSpec checkSpec{"string?", {Param("string").named("text")}, Pure};
        static inline const NativeSpec stringifySpec{"string", {Param("{any}").named("file")}, Pure};

        SzModule()
        {
            addNativeFunction("parse", nativeParse, {parseSpec});
            addNativeFunction("stringify", nativeStringify, {stringifySpec});
            addNativeFunction("check", nativeCheck, {checkSpec});
        }

        // parse(text): returns the file table, or none when the text is not valid .sz
        // Errors: the argument is not a string (text that is not valid .sz returns none and is not an error)
        // See also: check, stringify
        static Value nativeParse(VM* vm, int argCount, Value* args);

        // check(text): returns the reason the text is not valid .sz (as parse would find it), or none when it is valid
        // Errors: the argument is not a string
        // See also: parse
        static Value nativeCheck(VM* vm, int argCount, Value* args);

        // stringify(file): returns the .sz text, which parse reads back
        // Errors: the argument is not a table; the __version is not this engine's; an object table has no __className, or its __items is not a list; a key is an int; a key or class name contains a character the format splits on; the value contains none, a non-finite float, a function or a class; the nesting is deeper than 512; a value would read back differently (for example, a string with a newline)
        // See also: parse
        static Value nativeStringify(VM* vm, int argCount, Value* args);
    };
}
