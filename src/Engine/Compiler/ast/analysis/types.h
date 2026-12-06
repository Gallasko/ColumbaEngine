#pragma once

/**
 * @file types.h
 * @brief The types the inference pass gives values (typed natives design, section 3).
 *
 * A type is a set of kinds: a value may be any of them. A list or a table also says what its
 * elements are, and, when it was made in the function being typed, which literals ("sites") it may
 * be: every variable holding one shares that literal's element type, so a write through any of them
 * is seen by all (typer.h keeps the sites' elements).
 *
 * Lists and tables nest at most MaxNesting levels: deeper elements are unknown.
 */

#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace pg
{
    struct TypeSpec;

    namespace ast
    {
        namespace analysis
        {
            struct FunctionShape;

            // Levels of lists and tables a type keeps: the elements below are unknown
            constexpr int MaxNesting = 2;

            struct Type
            {
                // Variable: a native spec's type variable (`T`), named in `variable`; the typer never makes one
                enum Kind : uint16_t {
                    Int = 1, Float = 2, Bool = 4, String = 8, None = 16, List = 32, Table = 64, Function = 128, Unknown = 256, Variable = 512
                };

                uint16_t kinds = 0;                   // 0: nothing yet (a loop's first round)
                std::shared_ptr<const Type> element;  // List/Table: an element's type (nullptr: nothing yet)
                std::set<uint32_t> sites;             // List/Table literals of the function it may be
                std::string variable;                 // Variable: its name
                std::shared_ptr<const FunctionShape> function;  // Function: its parameters and result, when a spec said them

                static Type of(uint16_t kinds);
                static Type unknown();     // Any value: a type nothing is known about
                static Type nothingYet();  // No kinds: what a loop's first round has not seen yet
                static Type listOf(const Type& element);
                static Type tableOf(const Type& element);

                // int, [float], {int}?; any is unknown
                static Type fromSpec(const TypeSpec& spec);

                // Kinds or-ed, elements joined, sites merged
                Type join(const Type& other) const;
                Type withoutNone() const;

                bool operator==(const Type& other) const;
                bool operator!=(const Type& other) const { return not (*this == other); }

                // Meaningless for a Variable type: it stands for whatever the call binds it to
                // Exactly one kind besides none, not unknown, and its element one type too (or nothing yet)
                bool isOne() const;

                // Exactly one kind besides none, and not unknown: its elements are not looked at
                bool singleKind() const;

                // A list, or none: no other kind
                bool isListOrNone() const;

                // "int", "int|float", "float?", "[float]", "{int}?", "none", "nothing", "T", "(T,T)->any"
                std::string text() const;
            };

            // `(A,B)->R`, written `...` after the last parameter when it repeats
            struct FunctionShape
            {
                std::vector<Type> parameters;
                Type result;
                bool variadic = false;

                bool operator==(const FunctionShape& other) const;
            };
        }
    }
}
