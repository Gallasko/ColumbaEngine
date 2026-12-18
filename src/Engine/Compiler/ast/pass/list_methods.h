#pragma once

/**
 * @file list_methods.h
 * @brief AST pass: rewrites a list method call into a direct call of the underlying function, when
 *        nothing else could be called.
 *
 *     rows.push(x)      becomes   __push(rows, x)
 *     rows.insert(i, x)           __insert(rows, i, x)
 *     rows.pop()                  __pop(rows)
 *     rows.removeAt(i)            __removeAt(rows, i)
 *     rows.len()                  __len(rows)
 *
 * Lists have these methods built in (`len` also works on tables and strings; see the VM's invoke),
 * and the VM also exposes the same functions as globals under these names, with no import needed.
 * Later passes recognize these globals the same way they recognize `push` and `len`, so
 * `rows.push(x)` gets the same hoisting and ownership treatment as `push(rows, x)`. Left as a method
 * call, it would be an indirect call of an unknown value to them.
 *
 * Safety rules: the call must be unable to reach anything other than the list method.
 * - No class in the program (in any file, at any nesting depth) has a method of that name, since an
 *   instance's own method takes precedence.
 * - No field in the program may have that name: no `.push = ...`, no `{push: ...}` key, and no
 *   string "push" anywhere (it could be used as a key, `t["push"]`), since a table's field takes
 *   precedence.
 * - The whole program is read (ProgramFiles), because a module available only as bytecode could
 *   contain either.
 * - The call passes the expected number of arguments (`push` one, `pop` none, ...). A call with the
 *   wrong count raises an error either way, so it is left unchanged.
 *
 * Known (accepted) limits, the same as for the classes the effects analysis follows: a key built at
 * runtime (`"pu" + "sh"`) or a table created by a native is not detected. The `__` names are
 * reserved for the engine: a script that defines its own `__push` is not checked for.
 */

#include "../ast_pass.h"

#include <set>
#include <string>

namespace pg
{
    class ListMethodsPass : public AstPass
    {
    public:
        std::string getName() const override { return "ListMethods"; }

        bool runPass(VM* vm, std::queue<StatementPtr>& statements) override;

        std::string factsAbout(const std::set<std::string>& names, std::vector<std::shared_ptr<const void>>& keep) const override;

        // The calls rewritten by the last run
        long rewrittenCalls() const { return rewritten; }

        // The methods a call can run nothing but, in the program being compiled
        const std::set<std::string>& onlyListMethods() const { return callable; }

    private:
        long rewritten = 0;

        // Of the program being compiled: read anew for each outermost script
        std::set<std::string> callable;
    };
}
