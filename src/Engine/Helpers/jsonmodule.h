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
        static inline const NativeSpec parseSpec{"any", {Param("string")}};
        static inline const NativeSpec checkSpec{"string?", {Param("string")}, Pure};
        static inline const NativeSpec stringifySpec{"string", {Param("any")}, Pure};
        static inline const NativeSpec stringifyIndentedSpec{"string", {Param("any"), Param("int")}, Pure};

        JsonModule()
        {
            addNativeFunction("parse", nativeParse, {parseSpec});
            addNativeFunction("stringify", nativeStringify, {stringifySpec, stringifyIndentedSpec});
            addNativeFunction("check", nativeCheck, {checkSpec});
        }

        // parse(text)
        // The value a JSON text holds: an object as a table, an array as a list; text that is not JSON throws
        static Value nativeParse(VM* vm, int argCount, Value* args);

        // check(text): why the text is not JSON (as parse would say), none when it is
        static Value nativeCheck(VM* vm, int argCount, Value* args);

        // stringify(value) / stringify(value, indent)
        // A value as JSON text, compact, or with `indent` spaces a level
        static Value nativeStringify(VM* vm, int argCount, Value* args);
    };
}
