#pragma once

/**
 * @file native_overloads.h
 * @brief AST pass: redirects a native call to one of its specialized overloads when the compiler can
 *        prove the arguments match.
 *
 *     fun f() { var xs = [3, 1, 2]; xs.push(4); return sort(xs) }
 *
 * becomes
 *
 *     fun f() { var xs = [3, 1, 2]; xs.push(4); return sort@0(xs) }
 *
 * An overload (NativeModule::addOverload) is a specialized function for a name. It is defined as a
 * global under a hidden name (overloadName: "sort@0") wherever the general function's module is
 * loaded, including imports replayed from a .pgc. Calling the plain name never reaches the overload;
 * only this rewrite does. A script can still call the hidden name directly (the lexer accepts `@`),
 * so the overload checks the shape of its arguments, but not the contents of lists.
 *
 * Safety rules: the call can only reach the general native, and its arguments are proven to fit.
 * - The callee is a name that is not a local at the call site, not a `fun` in the program, and never
 *   assigned anywhere in it (ProgramView's `defined` and `poisoned`; the whole program must be read,
 *   since a module available only as bytecode could define it).
 * - None of its overloads' hidden names is defined or assigned by the program (ProgramView again).
 * - Either the name is, when the pass runs, a VM global still holding the native installed by the
 *   declaration that defines the overload, and each hidden name still holds its own overload (a
 *   script, this one or an earlier one on the same VM, may have overwritten either:
 *   VM::holdsInstalledNative). Or the name is not a global yet and is exported by a native module
 *   the file imports at top level, with no script file of that name next to it (the import would
 *   pick that file first). A script calling `sort` without the import still fails on `sort`, not on
 *   the hidden name.
 * - The arguments are typed by inferring the enclosing function on its own, with no parameter types
 *   known (ProgramTypes::typeOf(f, {})), and one of the overload's signatures accepts them as proven
 *   (ProgramTypes::argumentFits): no unknown types, nothing still unresolved, and every element of
 *   every list proven at every nesting level. A list that escaped the function (passed to a call,
 *   stored, or captured by a lambda) is not proven. Neither is a list that is not, at every level,
 *   allocated in the function (by a literal or by a call that creates one): a list coming from a
 *   type annotation or a parameter has a declared type, not one derived by following its writes
 *   (FunctionTypes::foreign). A list created from such a list (a script function's return value or
 *   parameter, a copy) stays foreign, and a function that reads elements of one is skipped
 *   (FunctionTypes::readsForeign), since what it reads could be anything.
 *
 * A module compiled as part of the script is typed using only its own files' functions; every other
 * name the program defines or assigns is treated as unknown. Its results therefore depend only on its
 * sources and on which names the program owns, which is what a module cache entry is keyed by
 * (factsAboutIdentifiers).
 *
 * Cost: nothing is typed unless a top-level `fun` contains a call to a native that has overloads,
 * and only those functions are typed. The program is read once per script, as in the other
 * whole-program passes, and only when the script calls such a native inside a `fun` or imports a
 * file that may.
 *
 * Known (accepted) limits: only top-level `fun`s are typed. Top-level code, class methods and lambda
 * bodies are not, so their calls keep using the general function.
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
