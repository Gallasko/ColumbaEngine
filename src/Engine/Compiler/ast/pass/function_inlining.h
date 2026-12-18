#pragma once

/**
 * @file function_inlining.h
 * @brief AST pass: inlines calls to functions whose body is a single `return <expression>`,
 *        substituting the arguments for the parameters.
 *
 *     fun statOf(character, stat) { return lookup(character, stat, 0) }
 *     ... statOf(character, req.stat) ...      ->      ... lookup(character, req.stat, 0) ...
 *
 * This saves the call frame. Inlined code is itself inlined again (up to a few levels deep), so
 * chains of wrapper functions collapse.
 *
 * Safety rules:
 * - The whole program is read once per outermost script compiled: the script plus every module it
 *   imports, resolved as the compiler resolves them (modules compiled during that time share the
 *   result). The function must be a top-level `fun` defined exactly once in the whole program, never
 *   assigned, and not shadowed by a variable or class of the same name anywhere. If any module is
 *   not available as source (only a .pgc), the pass is disabled for the whole program.
 * - Its expression contains only operators, constants, variables, field and index reads, table
 *   literals and calls: no assignments or other writes, no prefix/postfix operators, no `this`, no
 *   nested functions. It is not recursive.
 * - Every argument is a constant or none. When the expression calls only natives (so no script code
 *   could write what it reads), an argument may also be a variable, or a chain of field reads on a
 *   variable if the matching parameter appears exactly once in the expression. Nothing else is
 *   allowed, so the number and order of the arguments' evaluations cannot change.
 * - Neither the function's name nor any free variable of its expression is shadowed by a local or
 *   parameter at the call site (it would bind to that instead of the global).
 * - The call passes exactly as many arguments as there are parameters.
 *
 * Runs right after entity-loop lowering (which needs the loops as written) and before the other AST
 * passes: every call it removes is one fewer call blocking their optimizations.
 */

#include "../ast_pass.h"

#include <map>
#include <set>
#include <vector>

namespace pg
{
    class FunctionInliningPass : public AstPass
    {
    public:
        std::string getName() const override { return "FunctionInlining"; }

        bool runPass(VM* vm, std::queue<StatementPtr>& statements) override;

        struct Inlinable
        {
            std::vector<std::string> params;
            ExprPtr body;
            std::set<std::string> freeNames;      // Names the expression reads that are no parameter
            std::map<std::string, int> uses;      // How often it reads each parameter
            bool callsScript = false;             // It may run script code that writes, not only natives
            std::shared_ptr<FunctionStatement> from;  // The function it is: the rest follows from it, but callsScript
        };

        void namesBrought(std::set<std::string>& names) const override;

        std::string factsAbout(const std::set<std::string>& names, std::vector<std::shared_ptr<const void>>& keep) const override;

    private:
        // Of the program being compiled: read anew for each outermost script
        std::map<std::string, Inlinable> inlinable;
    };
}
