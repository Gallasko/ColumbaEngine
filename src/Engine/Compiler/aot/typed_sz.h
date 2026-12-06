#pragma once

/**
 * @file typed_sz.h
 * @brief A native fun's typed AST in the engine's .sz format, its hash, and how each of its for-ins walks.
 *
 * TypeInferencePass writes, for every native fun that checks clean, the typed AST of it and of every
 * function it reaches (the typer's FunctionTypes). tools/gen_natives.pg reads it (through the sz module)
 * and writes the C++. The node names and attributes are the table "The .sz typed AST" of
 * /docs/superpowers/plans/2026-12-01-typed-natives-phase3-cpp.md.
 *
 * The hash covers the whole text, lines included: a script edited after its natives were built no
 * longer matches them, and runs as bytecode.
 */

#include <stdexcept>
#include <string>
#include <vector>

namespace pg
{
    struct FunctionStatement;
    struct ForInStatement;

    namespace ast
    {
        namespace analysis
        {
            class NativeFacts;
            class ProgramTypes;
            struct FunctionTypes;
        }
    }

    namespace aot
    {
        // Written into the file: a change of what the typed AST means makes every native built before it stale.
        // tools/gen_natives.pg's AOT_VERSION is the same number: the generator refuses a file of another
        constexpr int AotVersion = 2;

        // What the body of a for-in over a list may do to the list it walks, by what `natives` say of
        // the natives it calls. Only a stable walk may keep where the elements are across passes
        enum class Walk { Stable, Resized };

        Walk walkOf(const ast::analysis::FunctionTypes& in, const ForInStatement& loop, const ast::analysis::NativeFacts& natives);

        // A node the typed AST has no form for (a bug of the writer or a construct the pass let through):
        // the native fun stays interpreted, with a warning (TypeInferencePass)
        struct Unwritable : std::runtime_error
        {
            int line;
            Unwritable(int line, const std::string& what) : std::runtime_error(what), line(line) {}
        };

        // The Native object of one native fun, alone in a fresh Archive (its first line `Native {`). With
        // an empty hash, the text the hash is taken over; with one, the same text with `hash` first. No file
        // name: the same script reached by another path (the build's, the game's) must give the same hash
        std::string typedNative(ast::analysis::ProgramTypes& types, const FunctionStatement& marked, const std::string& hash = "");

        // A string as the body of a C++ string literal, for what pastes it between quotes (the typed AST's
        // strings, an export's payload): a backslash and a quote escaped, a newline, a tab and a carriage
        // return as \n, \t, \r, any other byte outside printable ASCII as three octal digits (a digit after
        // it cannot extend it)
        std::string cxxLiteralBody(const std::string& text);

        // FNV-1a 64-bit of the bytes, as 16 lowercase hex digits
        std::string hashOf(const std::string& text);

        // The whole file: "1.0.0", then typednatives: TypedNatives { version, natives: Vector { ... } },
        // each Native once (the same text twice is one native)
        std::string typedNativesFile(const std::vector<std::string>& natives);
    }
}
