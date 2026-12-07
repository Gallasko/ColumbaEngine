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
 * - The declaration a row moved out of (`const p1 = @row0`, given a hidden local now) goes when nothing
 *   after it in its block reads or assigns its name, a function it defines included, and it has no type
 *   to convert to: reading a local cannot fail.
 *
 * The hidden declarations go right before the loop: into the block holding the hidden ones another
 * pass put there, or a block of their own.
 */

#include "../ast_pass.h"

#include "program_view.h"

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace pg
{
    // What the field passes (FieldHoisting, FieldReuse) share
    namespace ast
    {
        // The text of a constant string key; false for any other key
        bool constantKey(const ExprPtr& e, std::string& out);

        // The names the functions a body defines assign, theirs or captured alike: a call of one may change
        // a local of the body at any time
        std::set<std::string> assignedByFunctions(const StatementPtr& body);

        // What a region may write, by the marks of its writes (not the functions it defines: a call of one is
        // a call), and the names it declares and assigns
        struct RegionWrites
        {
            bool anything = false;  // What the analysis did not follow is here
            std::vector<std::shared_ptr<Set>> fields;
            std::vector<std::shared_ptr<IndexSet>> indexes;
            std::vector<std::shared_ptr<CallExpression>> calls;
            std::map<std::string, int> declared;
            std::set<std::string> assigned;

            // Whether one may write field f of an instance of these classes (nullptr: of any class). A write with
            // no mark may write anything: into a component's proxy, its setter may send an event handled at once
            bool reachField(const std::set<std::string>* classes, const std::string& f) const;
        };

        // `inMethod`: `this` is followed only in a method, elsewhere it is code the analysis did not follow
        RegionWrites writesOf(const StatementPtr& region, bool inMethod);

        // Whether a statement reads a field the analysis marked surely of an instance (Get::instanceClasses),
        // in the functions it defines too with `intoFunctions`: where none is, the field passes change nothing
        bool readsMarkedField(const StatementPtr& s, bool intoFunctions);

        // By prefix (`@field`), one past the largest number of a hidden name of it the statements read: a pass
        // gives its own from there on, so they never shadow another pass's. A hidden local is always read
        // (it replaced reads)
        std::vector<int> nextHidden(const std::queue<StatementPtr>& statements, const std::vector<std::string>& prefixes);
    }

    class FieldHoistingPass : public AstPass
    {
    public:
        // `readBefore`: the whole program as a pass before it read it for the same compile (RowHoisting, given the
        // same facts: it must run first, this pass does not read them again), nullptr to read it
        explicit FieldHoistingPass(std::shared_ptr<const ast::ProgramFacts> readBefore = nullptr);

        std::string getName() const override { return "FieldHoisting"; }

        bool runPass(VM* vm, std::queue<StatementPtr>& statements) override;

        std::string factsAbout(const std::set<std::string>& names, std::vector<std::shared_ptr<const void>>& keep) const override;

        // The field reads hoisted by the last run
        long hoistedReads() const { return hoisted; }

        // The declarations of the last run no read was left of (`const p1 = @row0`), dropped
        long droppedDeclarations() const { return dropped; }

    private:
        long hoisted = 0;
        long dropped = 0;

        // Of the program being compiled: read anew for each outermost script, by this pass when `own` is set
        std::shared_ptr<ast::ProgramFacts> own;
        std::shared_ptr<const ast::ProgramFacts> program;

        // The natives taken for a list's (NativeFacts::listMethodNatives), of the last run
        std::set<std::string> listNatives;
    };
}
