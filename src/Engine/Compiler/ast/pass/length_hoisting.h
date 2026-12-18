#pragma once

/**
 * @file length_hoisting.h
 * @brief AST pass: hoists `len(x)` out of a loop condition so it is evaluated once, before the loop.
 *
 *     for (var i = 0; i < len(rows); i++) { ... }
 *
 * becomes
 *
 *     {
 *         var @len0 = len(rows)
 *         for (var i = 0; i < @len0; i++) { ... }
 *     }
 *
 * (Calls to `len(rows)` in the body use the hidden local too.)
 *
 * x may also be a row such as `len(table[i])`: a chain of index reads whose keys are names or numbers.
 *
 * Safety rules: nothing in the loop (initializer, condition, increment, or body, but not the bodies
 * of functions it merely defines) can change the length of x.
 * - No name in x is assigned or declared in the loop.
 * - The condition always evaluates `len(x)` on its first evaluation, i.e. not only on the right side
 *   of an `and` / `or`, where it may not run at all (`x != none and i < len(x)`).
 * - Every call in the loop is to a native known not to modify any table nor call back into script
 *   (len, lookup, toFloat, the string and math functions, ...): no script functions, no methods,
 *   nothing else. The callee name must not be defined as a function, variable or class anywhere in
 *   the program (read whole, as in FunctionInlining) and must not be shadowed by a local at the call
 *   site.
 * - push / insert / pop / removeAt and index or field writes only target a local list other than
 *   x's, created from a literal in this function and never escaping it (only pushed to, indexed,
 *   measured, iterated, compared or returned; never passed elsewhere, stored or captured), so it
 *   cannot alias x. A write into a row of that list is also allowed when the list exclusively owns
 *   its contents: it is only given fresh tables and non-table values, and none of its rows is read
 *   anywhere it could escape (Ownership::ownedDeep). A local that is only ever assigned rows of such a
 *   list counts as that list (Ownership::rowOfOwned).
 * - Alternatively, x is out of reach of all writes, so any list other than x may be written: x is
 *   itself such an owned list, which nothing else can reference, or a local that only ever holds
 *   non-table values (such as a string, which no write can change).
 * - A local only ever assigned list literals `[...]` is not a table, so field writes cannot affect
 *   its length: adding a field only lengthens a table, and writing a field on a list is a runtime
 *   error (FunctionScope::isList). A row, however, may be a table whatever list it comes from.
 *
 * Known (accepted) limits, as for LoopInvariantHoisting: field reads and writes on class instances
 * run __get / __set metamethods, which could change a list, and an operator metamethod could return
 * a table where a number is assumed. As elsewhere in these passes, a name read before the function
 * declares it is assumed to refer to the local.
 */

#include "../ast_pass.h"

#include <set>

namespace pg
{
    class LengthHoistingPass : public AstPass
    {
    public:
        std::string getName() const override { return "LengthHoisting"; }

        bool runPass(VM* vm, std::queue<StatementPtr>& statements) override;

        std::string factsAbout(const std::set<std::string>& names, std::vector<std::shared_ptr<const void>>& keep) const override;

        // The reads hoisted by the last run
        long hoistedReads() const { return hoisted; }

    private:
        long hoisted = 0;

        // Of the program being compiled: read anew for each outermost script
        std::set<std::string> scriptNames;
        bool programComplete = false;

        // The natives taken for a list's (NativeFacts::listMethodNatives), of the last run
        std::set<std::string> listNatives;
    };
}
