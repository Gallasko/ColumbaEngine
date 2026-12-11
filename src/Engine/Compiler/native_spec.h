#pragma once

#include "object.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pg
{
    // What a native does to an argument. Written beside the function and read by the analyses; nothing
    // checks it at registration
    enum Effect : uint32_t
    {
        Reads = 1,
        WritesElements = 2,
        Reorders = 4,
        WritesFields = 8,
        AddsFields = 16,
        Keeps = 32,
        // The result is this argument itself
        Returned = 64
    };

    enum NativeFlag : uint32_t
    {
        NoFlag = 0,
        Pure = 1,
        Outside = 2,
        RunsScripts = 4,
        // The result is argument 0's length, and argument 0 a list, a string or a plain table: row
        // hoisting reads a native that measures so
        Measures = 8,
        // Given arguments of its spec's types, it does not raise: with Pure, the C++ a native fun is
        // compiled to may run it in any order with the other operands (NativeFacts::reorderable).
        // toInt, toFloat, toString and len are marked although their `any` lets through what makes them
        // raise (a string that is no number, a float past the int range, a list, a table, a function or
        // a class with no text, a value with no length): their error keeps no order against another
        // operand's. abs(int) is marked although its inlined form raises
        // through checkedInt on INT64_MIN: the same rule
        NoRaise = 16
    };

    // Where a result comes from, when it is not new
    struct ResultFrom
    {
        enum Kind : uint8_t { Fresh, EntryOf, FieldOf, Holding } kind = Fresh;
        int8_t arg = -1;
        int8_t key = -1;
        int8_t fallback = -1;
    };

    ResultFrom fresh();
    ResultFrom entryOf(int arg);
    ResultFrom fieldOf(int table, int key, int fallback = -1);
    ResultFrom holding(int arg);

    // Where a native puts what it is given
    struct Placement
    {
        enum Kind : uint8_t { Nowhere, StoredIn, EntriesStoredIn } kind = Nowhere;
        int8_t into = -1;
    };

    Placement StoredIn(int into);
    Placement EntriesStoredIn(int into);

    // Where the arguments of a function parameter come from
    struct Source
    {
        enum Kind : uint8_t { Unsaid, ElementsOf, KeysOf, DeclaredTypes } kind = Unsaid;
        int8_t arg = -1;
    };

    Source elementsOf(int arg);
    Source keysOf(int arg);
    Source declaredTypes();

    enum When : uint8_t { AnyTime, DuringCall };

    struct CallContract
    {
        Source with;
        When when = AnyTime;
    };

    CallContract CalledWith(Source with, When when);

    struct Param
    {
        Param(const char* type, uint32_t effects = Reads);
        Param(const char* type, uint32_t effects, Placement placement);
        Param(const char* type, uint32_t effects, CallContract calls);

        // The same parameter with its name, for the docs and an editor's hints: Param("string").named("path").
        // No analysis reads it
        Param named(const char* parameterName) const
        {
            Param copy = *this;
            copy.name = parameterName;
            return copy;
        }

        std::string type;
        uint32_t effects;
        Placement placement;
        CallContract calls;
        std::string name;
    };

    struct NativeSpec
    {
        NativeSpec(const char* result, std::vector<Param> params, uint32_t flags = NoFlag, ResultFrom from = fresh());

        std::string result;
        std::vector<Param> params;
        uint32_t flags;
        ResultFrom from;
    };

    // A specific function, not bound to the name at runtime: reached by its hidden name, called only when proved
    struct NativeOverload
    {
        std::string hiddenName;
        NativeFn function;
        std::vector<NativeSpec> specs;
    };

    struct NativeDeclaration
    {
        std::vector<NativeSpec> specs;
        std::vector<NativeOverload> overloads;
    };

    // "sort" and 0 -> "sort@0"
    std::string overloadName(const std::string& name, size_t index);
}
