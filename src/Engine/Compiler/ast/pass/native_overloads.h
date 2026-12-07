#pragma once

/**
 * @file native_overloads.h
 * @brief AST pass: a native's call goes to one of its overloads when the compiler proves the arguments fit.
 *
 *     fun f() { var xs = [3, 1, 2]; xs.push(4); return sort(xs) }
 *
 * becomes
 *
 *     fun f() { var xs = [3, 1, 2]; xs.push(4); return sort@0(xs) }
 *
 * An overload (NativeModule::addOverload) is a specific function for a name, defined as a global under
 * its hidden name (overloadName: "sort@0") wherever its general one's module is loaded, a .pgc's
 * replayed import too. Calling the name never reaches it; this rewrite does. A script can still call
 * the hidden name itself (the lexer takes `@`), so the overload checks the shape of what it is given,
 * though not what a list holds.
 *
 * Safety rules: the call can run nothing but the general native, and its arguments are proved.
 * - The callee is a name that is no local where it is called, no `fun` of the program and never
 *   written anywhere in it (ProgramView's `defined` and `poisoned`, the program read whole: a module
 *   read as bytecode only could define it).
 * - No hidden name of its overloads is defined or written by the program (ProgramView again).
 * - The name is a global of the VM when the pass runs that still holds the native defined with the
 *   declaration holding the overload, and each hidden name its own (a script, this one or one run before
 *   on the VM, may have written either: VM::holdsInstalledNative); or no global yet, and exported by a
 *   native module the file imports at its top level
 *   (with no file of that name beside it, which the import would take first). A script calling `sort`
 *   with no import still fails on `sort`, not on its hidden name.
 * - Its arguments are typed by the function holding the call, typed alone (ProgramTypes::typeOf(f, {}),
 *   no parameter known), and one of the overload's shapes takes them as proved (ProgramTypes::argumentFits):
 *   no unknown, nothing not yet known, every element of every list proved at every level. A list that
 *   left the function (given to a call, stored, captured by a lambda) is not proved, nor one that is not,
 *   at every level, a site of the function (a literal, a call making one): a specifier's or a
 *   parameter's list is a type given, not writes followed (FunctionTypes::foreign). A site made from such
 *   a list (a script function's return type or parameter, a copy) stays foreign, and a function that
 *   reads entries of one is left alone (FunctionTypes::readsForeign): what is read may be anything.
 *
 * A module compiled below the script is typed with its own files' functions, every other name the
 * program defines or writes taken as unknown: what it proves rests on its sources and on which names the
 * program owns, which a module cache entry is keyed by (factsAboutIdentifiers).
 *
 * Its cost: nothing is typed unless a top-level `fun` holds a call to a native with overloads, and only
 * those functions are typed. The program is read once a script, as the other whole-program passes read
 * it, and only when the script calls such a native in a `fun` or imports a file that may.
 *
 * Known (accepted) limits: only the top-level `fun`s are typed. Top-level code, a class's methods and
 * the bodies of lambdas are not, and their calls keep the general function.
 */

#include "../ast_pass.h"

#include <memory>
#include <set>
#include <string>

namespace pg
{
    namespace ast
    {
        struct ProgramView;
    }

    class NativeOverloadsPass : public AstPass
    {
    public:
        NativeOverloadsPass();
        ~NativeOverloadsPass() override;

        std::string getName() const override { return "NativeOverloads"; }

        bool runPass(VM* vm, std::queue<StatementPtr>& statements) override;

        std::string factsAboutIdentifiers(const std::set<std::string>& identifiers) const override;

        // The calls rewritten by the last run
        size_t rewrittenCalls() const { return rewritten; }

        // The programs typed by the last run (a ProgramTypes made): none when no function calls an overloaded native
        size_t programsTyped() const { return typed; }

    private:
        size_t rewritten = 0;
        size_t typed = 0;

        // Of the program being compiled: read anew for each outermost script
        std::shared_ptr<const ast::ProgramView> program;

        // Every name a native of the VM is declared with overloads by
        std::set<std::string> overloaded;

        // The VM compiled with last, whose globals a module's facts name
        const VM* lastVm = nullptr;
    };
}
