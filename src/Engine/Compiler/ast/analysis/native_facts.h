#pragma once

/**
 * @file native_facts.h
 * @brief What the analyses know of a native: its declared specs (native_spec.h) read as the typer's types.
 */

#include "types.h"

#include "Compiler/native_spec.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace pg
{
    class VM;

    namespace ast
    {
        namespace analysis
        {
            // What the effects analysis models of a native call, derived from its specs (NativeFacts::kindOf)
            enum class NativeKind : uint8_t
            {
                None,     // Not a native known
                Fresh,    // Returns a value of its own (a number, a string, a new list of strings)
                Lookup,   // Returns the field of its first named by its second, or its third (lookup, pick)
                Entry,    // Returns an entry of its first (findBy)
                IndexBy,  // Returns a new table of the entries of its first
                Copy,     // Returns a new table or list holding what its first holds
                Push,     // Writes its first, puts its second in it
                Insert,   // Writes its first, puts its third in it
                Take,     // Writes its first, returns an entry of it (pop, removeAt)
                Merge,    // Writes its first, puts what its second holds in it, returns the first
            };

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

            class NativeFacts
            {
            public:
                // vm == nullptr: baseNativeSpecs()
                explicit NativeFacts(const VM* vm);

                const NativeDeclaration* declaration(const std::string& name) const;

                // Parsed once and cached; a name one of whose specs fails to parse has none, silently
                const std::vector<NativeShape>& shapes(const std::string& name) const;

                // What each analysis reads of a native, from its specs. A name with none answers as an
                // unknown call does: None, false, -1. Where a name's specs disagree, so does the answer

                // The old kinds: an effect they have no word for (RunsScripts, Outside, Keeps, Reorders,
                // a CallContract, a function parameter) is None, an unknown call. IndexBy is never given:
                // a new table holding the entries of the first is Copy, which every switch handles alike
                NativeKind kindOf(const std::string& name) const;

                // Fresh, and the result may be a list or a table: one of its own that a body may write
                bool makesTable(const std::string& name) const;

                // Each argument read only, no function called, no script run (Outside allowed)
                bool readOnly(const std::string& name) const;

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

                // The argument it puts into its first, -1 when none
                int storedFrom(const std::string& name) const;

                // Every name declared that is a listWriter, or measures a list: a list's methods. Made once
                const std::set<std::string>& listWriters() const;

                // `"__" + m` declared, a list its first argument by one of its specs: `xs.m(...)` may run it
                bool isListMethod(const std::string& m) const;

                // The parameter count of its first shape, -1 when it has none
                int arity(const std::string& name) const;

            private:
                const VM* vm;
                mutable std::map<std::string, std::vector<NativeShape>> cache;
                mutable std::optional<std::set<std::string>> writers;
            };
        }
    }
}
