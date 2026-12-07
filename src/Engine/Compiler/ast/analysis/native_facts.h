#pragma once

/**
 * @file native_facts.h
 * @brief What the analyses know of a native: its declared specs (native_spec.h) read as the typer's types.
 */

#include "types.h"

#include "Compiler/native_spec.h"

#include <cstddef>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace pg
{
    struct VM;

    namespace ast
    {
        namespace analysis
        {
            // What the effects analysis models of a native call, derived from its specs (NativeFacts::kindOf).
            // What each kind means to the analysis is its row in nativeKindTable below
            enum class NativeKind : uint8_t
            {
                None,     // Not a native known
                Fresh,    // Returns a value of its own (a number, a string, a new list of strings)
                Lookup,   // Returns the field of its first named by its second, or its third (lookup, pick)
                Entry,    // Returns an entry of its first (findBy)
                Copy,     // Returns a new table or list holding what its first holds
                Push,     // Writes its first, puts its second in it
                Insert,   // Writes its first, puts its third in it
                Take,     // Writes its first, returns an entry of it (pop, removeAt)
                Merge,    // Writes its first, puts what its second holds in it, returns the first
                Count     // Not a kind: how many there are, the size of factsOf's table
            };

            // What a native call returns, to the effects analysis
            enum class Returns : uint8_t
            {
                Unknown,         // Anything: the call is one not followed, as a call of a function not known
                Fresh,           // A value of its own: a table of its own when NativeFacts::makesTable says so
                FieldOrDefault,  // The field of its first named by its second, or its third: the builder makes a phi of it
                EntryOfFirst,    // An entry of its first
                NewHolding,      // A new table, made at the call, holding what its first holds
                First            // Its first argument itself
            };

            // What a native call puts into its first argument, as one more entry of it
            enum class Stored : uint8_t
            {
                Nothing,
                Argument1,            // Its argument at index 1 (its second)
                Argument2,            // Its argument at index 2 (its third)
                HoldingsOfArgument1   // What its argument at index 1 holds
            };

            // What a native call of a kind means to the effects analysis: the builder (ssa.cpp) reads
            // `returns` and `stored`, the evaluator (summaries.cpp) `returns`, `writesFirst` and `copiesFirst`
            struct NativeKindFacts
            {
                Returns returns;
                bool writesFirst;  // It writes the entries of its first argument
                Stored stored;
                bool copiesFirst;  // The table it returns holds what its first argument holds
            };

            struct NativeKindRow
            {
                NativeKind kind;
                NativeKindFacts facts;
            };

            // One row a kind, in the order of NativeKind
            constexpr NativeKindRow nativeKindTable[] = {
                //                       returns                  writesFirst  stored                       copiesFirst
                { NativeKind::None,   { Returns::Unknown,        false,       Stored::Nothing,             false } },
                { NativeKind::Fresh,  { Returns::Fresh,          false,       Stored::Nothing,             false } },
                { NativeKind::Lookup, { Returns::FieldOrDefault, false,       Stored::Nothing,             false } },
                { NativeKind::Entry,  { Returns::EntryOfFirst,   false,       Stored::Nothing,             false } },
                { NativeKind::Copy,   { Returns::NewHolding,     false,       Stored::Nothing,             true  } },
                { NativeKind::Push,   { Returns::First,          true,        Stored::Argument1,           false } },
                { NativeKind::Insert, { Returns::First,          true,        Stored::Argument2,           false } },
                { NativeKind::Take,   { Returns::EntryOfFirst,   true,        Stored::Nothing,             false } },
                { NativeKind::Merge,  { Returns::First,          true,        Stored::HoldingsOfArgument1, false } },
            };

            constexpr bool rowsInKindOrder()
            {
                for (size_t i = 0; i < std::size(nativeKindTable); ++i)
                {
                    if (nativeKindTable[i].kind != static_cast<NativeKind>(i))
                        return false;
                }

                return true;
            }

            static_assert(std::size(nativeKindTable) == static_cast<size_t>(NativeKind::Count), "a NativeKind without its row in nativeKindTable");
            static_assert(rowsInKindOrder(), "nativeKindTable's rows are not in the order of NativeKind");

            // The row of a kind
            constexpr NativeKindFacts factsOf(NativeKind kind)
            {
                return nativeKindTable[static_cast<size_t>(kind)].facts;
            }

            struct NativeShape
            {
                std::vector<std::string> variables;   // "<T>" -> {"T"}
                Type result;
                std::vector<Type> parameters;
                bool variadic = false;
                const NativeSpec* spec = nullptr;     // what it was parsed from
            };

            // Type text for specs: today's specifier grammar plus unions (int|string), none, T (a declared
            // variable), (A,B)->R, T? and a trailing T...; nullopt when it is not one
            std::optional<NativeShape> parseSpec(const NativeSpec& spec);

            // The methods a list has of itself (NativeFacts::isListMethod): `v.push(x)` runs `push(v, x)`,
            // and `len` is a table's and a string's too. The VM gives each as a global of its own name with
            // "__" before it, which no import is needed for: what ListMethodsPass turns such a call into, and
            // the name the typed AST writes for it ("push" -> "__push")
            inline std::string listNativeName(const std::string& method) { return "__" + method; }

            // The method a list native is ("__push" -> "push"); a name without "__" before it is its own
            // (`push(xs, v)` calls the method under its plain name)
            inline std::string methodName(const std::string& listNative)
            {
                return listNative.rfind("__", 0) == 0 ? listNative.substr(2) : listNative;
            }

            // What a native gives a function it calls, of one of its own arguments: the argument itself, an
            // entry of it, or a key of it (a string or an int, no object). Bits: where a name's specs give
            // different ones (sort of a list gives entries, of a table keys), the parameter may be either
            enum Given : uint8_t { GivenValue = 1, GivenEntry = 2, GivenKey = 4 };

            class NativeFacts
            {
            public:
                // vm == nullptr: baseNativeSpecs()
                explicit NativeFacts(const VM* vm);

                const NativeDeclaration* declaration(const std::string& name) const;

                // Parsed once and cached; a name one of whose specs fails to parse has none, silently
                const std::vector<NativeShape>& shapes(const std::string& name) const;

                // What each analysis reads of a native, from its specs. A name with none answers as an
                // unknown call does: None, false, nullopt. Where a name's specs disagree, so does the answer

                // An effect no kind has a word for (RunsScripts, Outside, Keeps, Reorders, a CallContract,
                // a function parameter) is None, an unknown call. A new table holding the entries of the
                // first is Copy. A native that calls an argument (callsArgument) is None too: the effects
                // analysis runs the function it is given at the call, beside the native's own effects
                NativeKind kindOf(const std::string& name) const;

                // Fresh, and the result may be a list or a table: one of its own that a body may write
                bool makesTable(const std::string& name) const;

                // Each argument read only, no function called, no script run (Outside allowed)
                bool readOnly(const std::string& name) const;

                // readOnly, nothing outside (no Outside), Pure and NoRaise by every spec: a call the C++ of a
                // native fun may run in any order with the other operands
                bool reorderable(const std::string& name) const;

                // Its first argument a list whose entries it writes, no script run
                bool listWriter(const std::string& name) const;

                // Its result one of its first argument's entries
                bool returnsEntry(const std::string& name) const;

                // Its result its first argument itself, by any of its specs: a result kept names that
                // argument as well
                bool returnsFirst(const std::string& name) const;

                // Its result never a list or a table, no script run
                bool noTable(const std::string& name) const;

                // Its result its first argument's length
                bool measures(const std::string& name) const;

                // The index of the argument it puts into its first, nullopt when none
                std::optional<size_t> storedFrom(const std::string& name) const;

                // Every name declared that is a listWriter, or measures a list: a list's methods. Made once
                const std::set<std::string>& listMethodNatives() const;

                // listNativeName(m) declared, a list its first argument by one of its specs: `xs.m(...)` may run it
                bool isListMethod(const std::string& m) const;

                // It calls its argument `argument` during the call only, with entries of another of its arguments,
                // and keeps nothing of it (sort's comparator): the call runs that function there. By every spec
                bool callsArgument(const std::string& name, size_t argument) const;

                // What the called argument is given, by its parameter: the index of an argument of the native's own
                // call, and what of it (an entry of argument 0 for sort of a list, a key of it for sort of a table).
                // Empty when callsArgument is false
                std::vector<std::pair<size_t, Given>> callArgumentsOf(const std::string& name, size_t argument) const;

                // The parameter count of its first shape, nullopt when it has none
                std::optional<size_t> arity(const std::string& name) const;

            private:
                const VM* vm;
                mutable std::map<std::string, std::vector<NativeShape>> cache;
                mutable std::optional<std::set<std::string>> writers;
            };
        }
    }
}
