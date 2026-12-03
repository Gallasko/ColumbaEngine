#pragma once

/**
 * @file native_facts.h
 * @brief What the analyses know of a native: its declared specs (native_spec.h) read as the typer's types.
 */

#include "types.h"

#include "Compiler/native_spec.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace pg
{
    class VM;

    namespace ast
    {
        namespace analysis
        {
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

                // Parsed once and cached; a spec that fails to parse is dropped, silently
                const std::vector<NativeShape>& shapes(const std::string& name) const;

            private:
                const VM* vm;
                mutable std::map<std::string, std::vector<NativeShape>> cache;
            };
        }
    }
}
