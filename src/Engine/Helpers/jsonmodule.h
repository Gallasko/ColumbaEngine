#pragma once

#include "Compiler/vm.h"
#include "Compiler/native_module.h"

namespace pg
{
    /**
     * Json Module
     * JSON text to PgScript values and back, keys kept in their order:
     *
     *   import "json" as json
     *   var record = json.parse(readFile("record.json"))
     *   writeFile("record.json", json.stringify(record, 2))
     *
     * Objects are tables, arrays lists, null is none. A number written without '.' or an
     * exponent is an int when it fits one, every other number a double.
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
        // The value a JSON text holds: an object as a table, an array as a list; text that is not JSON throws
        // Errors: an argument that is not a string, text that is not JSON (the error gives its line and column), or nesting deeper than 512
        // See also: check, stringify
        static Value nativeParse(VM* vm, int argCount, Value* args);

        // check(text): why the text is not JSON (as parse would say), none when it is
        // Errors: an argument that is not a string
        // See also: parse
        static Value nativeCheck(VM* vm, int argCount, Value* args);

        // stringify(value) / stringify(value, indent)
        // A value as JSON text, compact, or with `indent` spaces a level
        // Errors: an indent that is not an int from 0 to 16; a function, a class or an instance of a class in the value; a list or table that contains itself or nesting deeper than 512; a float that is not finite; a table with both the key 5 and the key "5"
        // See also: parse
        static Value nativeStringify(VM* vm, int argCount, Value* args);
    };
}
