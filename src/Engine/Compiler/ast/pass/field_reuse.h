#pragma once

/**
 * @file field_reuse.h
 * @brief AST pass (O3): when a block reads the same field of a local more than once and nothing in
 *        between can change it, the field is read once into a hidden local.
 *
 *     const dx = p2.x - @field0
 *     const dy = p2.y - @field1
 *     const x3 = p2.x - dy
 *     const y3 = p2.y + dx
 *
 * becomes
 *
 *     var @field2 = p2.x
 *     const dx = @field2 - @field0
 *     var @field3 = p2.y
 *     const dy = @field3 - @field1
 *     const x3 = @field2 - dy
 *     const y3 = @field3 + dx
 *
 * Blocks are processed one at a time, statement by statement, tracking which cached reads are still
 * valid. A candidate is `x.f` where x is a local of the function (at top level, a block-local; never a
 * global, since any function could change a global) and no nested function assigns x. Only fields of
 * a plain name are candidates: `p.x.y` deliberately never starts one.
 *
 * - The whole-program analysis has marked the first read as definitely on an instance (of a class, or
 *   a table created by a literal). A component proxy may create a new table on every read or run code
 *   on a write, and only the analysis can tell it apart. Below O3 nothing is marked and the pass does
 *   nothing.
 * - The first read is the first thing its statement evaluates, or is preceded only by literals and
 *   names that cannot fail (a visible local, or at top level a global defined by an earlier top-level
 *   statement; inside a function, no globals: ast::firstOperand). The hidden declaration goes right
 *   before that statement, so a read that raises an error still raises it at the same point. A read
 *   on the right side of `and` / `or` cannot be a first read, because it may not run.
 * - Later reads use the hidden local, including reads inside a branch or loop of a later statement
 *   (the first read has already run), as long as no statement from the first one onward (the first
 *   included) could change the field. These invalidate it: an assignment or redeclaration of x; code
 *   the analysis does not follow (a dprint, a class, an import, `this` outside a method); a write that
 *   may reach field f of x, judged by class from the marks as in FieldHoisting. An unmarked write or
 *   call may write anything: a write into an object the analysis knows nothing about (such as a
 *   component proxy) runs a setter that may send an event handled immediately, and its listeners may
 *   write anything they can reach.
 * - Only fields read at least twice are rewritten; a single read is left as is.
 * - A program that names a metamethod anywhere is skipped, as in RowHoisting, since a field read
 *   could then run code.
 */

#include "../ast_pass.h"

#include "program_view.h"

#include <memory>
#include <set>

namespace pg
{
    class FieldReusePass : public AstPass
    {
    public:
        // `readBefore`: the whole program as a pass before it read it for the same compile (RowHoisting, given the
        // same facts: it must run first, this pass does not read them again), nullptr to read it
        explicit FieldReusePass(std::shared_ptr<const ast::ProgramFacts> readBefore = nullptr);

        std::string getName() const override { return "FieldReuse"; }

        bool runPass(VM* vm, std::queue<StatementPtr>& statements) override;

        std::string factsAbout(const std::set<std::string>& names, std::vector<std::shared_ptr<const void>>& keep) const override;

        // The fields read once by the last run, each for two reads or more
        long reusedReads() const { return reused; }

    private:
        long reused = 0;

        // Of the program being compiled: read anew for each outermost script, by this pass when `own` is set
        std::shared_ptr<ast::ProgramFacts> own;
        std::shared_ptr<const ast::ProgramFacts> program;
    };
}
