#pragma once

/**
 * @file field_hoisting.h
 * @brief AST pass (O3): a field of an instance read over and over by a loop is read once, before it.
 *
 *     for (var j = 0; j < @len1; j++)
 *     {
 *         const p1 = points[i]
 *         res += p1.x * p1.y
 *     }
 *
 * becomes
 *
 *     {
 *         var @row0 = points[i]
 *         var @field0 = @row0.x
 *         var @field1 = @row0.y
 *         for (var j = 0; j < @len1; j++)
 *         {
 *             const p1 = @row0
 *             res += @field0 * @field1
 *         }
 *     }
 *
 * It rests on the marks the whole-program analysis left on the AST (ProgramConstsPass at O3): below
 * O3 there are none and it changes nothing. A loop at a time, the outermost first.
 *
 * - `x.f` moves when its Get is marked surely an instance of some classes (instanceClasses): a field
 *   read on an instance cannot fail, a field not there reads none, before the loop as in it.
 * - x holds the same value all through the loop: a local the loop never assigns, nor a function
 *   the function defines (a closure called in the loop could). Or a local the loop declares once and
 *   never assigns, from `t[k]` (t and k such locals) or from such a local. `t[k]` then moves too: it
 *   is an entry the list holds (IndexGet::inRange) or an integer read of a list (RowHoisting's rule),
 *   which cannot fail either, and nothing in the loop writes an entry (an index write into a table
 *   or a list whose key may be an integer, a call that may write a table's entries).
 * - Nothing in the loop writes field f of those classes: a field or index write marked with a class
 *   of them (an index write with a key not a constant string writes every field), a call whose
 *   marked writes hold one. A write with no mark may write anything, and so may what the analysis
 *   did not follow (a dprint, a class below the top level, `this` outside a method): a loop holding
 *   one is left alone. A copy FunctionInlining made carries no mark: its reads stay, its writes
 *   count as anything.
 * - A program that names a metamethod anywhere is left alone, as RowHoisting leaves it.
 *
 * The hidden declarations go right before the loop: into the block holding the hidden ones another
 * pass put there, or a block of their own.
 */

#include "../ast_pass.h"

#include <set>

namespace pg
{
    class FieldHoistingPass : public AstPass
    {
    public:
        std::string getName() const override { return "FieldHoisting"; }

        bool runPass(VM* vm, std::queue<StatementPtr>& statements) override;

        std::string factsAbout(const std::set<std::string>& names, std::vector<std::shared_ptr<const void>>& keep) const override;

        // The field reads hoisted by the last run
        long hoistedReads() const { return hoisted; }

    private:
        long hoisted = 0;

        // Of the program being compiled: read anew for each outermost script
        std::set<std::string> scriptNames;
        bool programComplete = false;
        bool metamethods = false;

        // The natives taken for a list's (NativeFacts::listMethodNatives), of the last run
        std::set<std::string> listNatives;
    };
}
