#pragma once

/**
 * @file program_view.h
 * @brief Every definition in the whole program, for AST passes that need to know all definitions of
 *        a name.
 *
 * The program is the script being compiled plus every module it imports, resolved as the compiler
 * resolves them (relative to the script: VM::currentFileName). A module available only as a .pgc
 * cannot be read; `complete` is then false, and a pass relying on the view should change nothing.
 */

#include "Interpreter/statement.h"

#include <map>
#include <memory>
#include <queue>
#include <set>
#include <string>
#include <vector>

namespace pg
{
    struct VM;

    namespace ast
    {
        struct ProgramView
        {
            std::map<std::string, int> defined;                                // Top-level `fun` definitions by name
            std::map<std::string, std::shared_ptr<FunctionStatement>> functions;
            std::set<std::string> poisoned;                                    // Assigned, declared or a class somewhere
            std::set<std::string> classes;                                     // Top-level classes by name (poisoned too)
            std::set<std::string> visited;                                     // Files read
            bool complete = true;
            bool namesMetamethod = false;                                      // namesMetamethod below, of any statement

            // Every name that may hold script code: a `fun`, or anything written
            std::set<std::string> scriptNames() const
            {
                std::set<std::string> out = poisoned;

                for (const auto& [name, count] : defined)
                    out.insert(name);

                return out;
            }
        };

        ProgramView readProgram(VM* vm, const std::queue<StatementPtr>& statements);

        // What the passes that read a row or a field once rest on of the whole program: the names that may
        // hold script code, whether every file could be read, whether one names a metamethod. One pass reads
        // it for a compile and the passes after it take it as read (RowHoisting, then the field passes)
        struct ProgramFacts
        {
            std::set<std::string> scriptNames;
            bool complete = false;
            bool metamethods = false;

            // Read anew for the outermost script: a module compiled while it is (deeper) belongs to that program
            void readFor(VM* vm, const std::queue<StatementPtr>& statements);
        };

        // __get, __set, __iter, __next: code that runs behind a field read or a loop, which no body
        // shows as a call. A table takes them too: `t.__get = f`
        bool isMetamethod(const std::string& name);

        // Whether a statement names one, in the bodies it defines too: a function, a method, a field, a
        // key or a string. A name built while the script runs is not seen
        bool namesMetamethod(const StatementPtr& s);

        // By file: the statements (their index, the parser's empty ones left aside) that import a file
        // first, and which
        using FileImports = std::vector<std::vector<std::pair<size_t, size_t>>>;

        // The program's files whole: the script's statements first, then those of each module it
        // imports (once, as parsed from its source: shared, never to be changed). Not complete when
        // what runs is not what is read: a module compiled to a .pgc (the compiler takes that, source
        // or not), an import below a file's top level (it runs, and is not read)
        struct ProgramFiles
        {
            std::vector<std::vector<StatementPtr>> files;
            std::vector<std::string> origins;  // By file: its path and a digest of its source, "" with no file
            FileImports imports;
            bool complete = true;
        };

        ProgramFiles readProgramFiles(VM* vm, const std::queue<StatementPtr>& statements);

        // A file's origin, as ProgramFiles::origins holds it: its path and a digest of its source, "path#size.hash"
        std::string originOf(const std::string& path, const std::string& source);

        // The path an origin names: all before its last `#`, the whole text when it holds none
        std::string pathOfOrigin(const std::string& origin);

        // Where holdsStatement looks: the statements of blocks and loops only, or the bodies of functions and classes too
        enum class Reach { Statements, IntoFunctions };

        // A statement of that kind in `s` or anywhere in the statements below it; in the bodies of
        // functions and classes only with Reach::IntoFunctions
        bool holdsStatement(const StatementPtr& s, AstKind kind, Reach reach);
    }
}
