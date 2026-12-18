#pragma once

#include "Compiler/vm.h"
#include "Compiler/native_module.h"

namespace pg
{
    /**
     * Json Module
     * Converts JSON text to PgScript values and back, keeping keys in their order:
     *
     *   import "json" as json
     *   var record = json.parse(readFile("record.json"))
     *   writeFile("record.json", json.stringify(record, 2))
     *
     * Objects become tables, arrays become lists, and null becomes none. A number written without
     * '.' or an exponent becomes an int when it fits in one; every other number becomes a double.
     */
    class JsonModule : public NativeModule
    {
    public:
        // Deeper nesting than this is refused both ways (it also stops a table containing itself)
        static constexpr int MAX_DEPTH = 512;

        // parse gives a value of its own (a new list or table), so it is not Pure, as copy and split are not
        static inline const NativeSpec parseSpec{"any", {Param("string").named("text")}};
        static inline const NativeSpec checkSpec{"string?", {Param("string").named("text")}, Pure};
        static inline const NativeSpec stringifySpec{"string", {Param("any").named("value")}, Pure};
        static inline const NativeSpec stringifyIndentedSpec{"string", {Param("any").named("value"), Param("int").named("indent")}, Pure};

        JsonModule()
        {
            addNativeFunction("parse", nativeParse, {parseSpec});
            addNativeFunction("stringify", nativeStringify, {stringifySpec, stringifyIndentedSpec});
            addNativeFunction("check", nativeCheck, {checkSpec});
        }

        // parse(text)
        // Returns the value a JSON text holds, with objects as tables and arrays as lists; invalid JSON raises an error
        // Errors: the argument is not a string, the text is not valid JSON (the error gives the line and column), or the nesting is deeper than 512
        // See also: check, stringify
        static Value nativeParse(VM* vm, int argCount, Value* args);

        // check(text): returns the reason the text is not valid JSON (the error parse would give), or none when it is valid
        // Errors: the argument is not a string
        // See also: parse
        static Value nativeCheck(VM* vm, int argCount, Value* args);

        // stringify(value) / stringify(value, indent)
        // Converts a value to JSON text, either compact or with `indent` spaces per level
        // Errors: the indent is not an int from 0 to 16; the value contains a function, a class or a class instance; a list or table contains itself, or the nesting is deeper than 512; a float is not finite; a table has both the key 5 and the key "5"
        // See also: parse
        static Value nativeStringify(VM* vm, int argCount, Value* args);
    };
}
