#pragma once

/**
 * @file field_hoisting.h
 * @brief AST pass (O3): hoists repeated field reads on an instance out of a loop, so each field is
 *        read once before the loop.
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
 * It relies on the marks the whole-program analysis attaches to the AST (ProgramConstsPass at O3);
 * below O3 there are no marks and the pass does nothing. Loops are processed one at a time, outermost
 * first. A field read `x.f` is hoisted when all of the following hold:
 *
 * - Its Get is marked as definitely reading from an instance of known classes (instanceClasses). A
 *   field read on an instance cannot fail (a missing field reads as none), so reading it before the
 *   loop behaves the same as reading it inside.
 * - x holds the same value throughout the loop: it is a local that neither the loop nor any nested
 *   function of the enclosing function assigns (a closure called in the loop could). Alternatively,
 *   x is a local declared once in the loop and never assigned, initialized from `t[k]` (with t and k
 *   locals of the first kind) or from another such local. `t[k]` is then hoisted too. That requires
 *   the read to be safe: it is marked in range (IndexGet::inRange) or it is an integer-keyed read of a
 *   list (RowHoisting's rule), neither of which can fail. It also requires that nothing in the loop
 *   writes an element: no index write into a table or list with a possibly-integer key, and no call
 *   that may write a table's elements.
 * - Nothing in the loop writes field f on those classes. A blocking write is a field or index write
 *   marked with one of those classes (an index write whose key is not a constant string counts as
 *   writing every field), or a call whose marked writes include one. An unmarked write may write
 *   anything, as may code the analysis does not follow (a dprint, a class defined below the top
 *   level, `this` outside a method), so a loop containing either is skipped. Code copied in by
 *   FunctionInlining carries no marks: its reads are not hoisted and its writes count as writing
 *   anything.
 * - The program does not name a metamethod anywhere (same rule as RowHoisting).
 *
 * Once its row has been hoisted, the original declaration (now `const p1 = @row0`) is removed if
 * nothing after it in its block reads or assigns the name, nested functions included, and it has no
 * type annotation requiring a conversion. Removing it is safe because reading a local cannot fail.
 *
 * The hidden declarations are placed right before the loop: in the block another pass already
 * created for its own hidden locals, or otherwise in a new block.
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
