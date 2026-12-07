#pragma once

/**
 * @file field_reuse.h
 * @brief AST pass (O2 and up): a field of a local read again in a block, with nothing between that could
 *        change it, is read once.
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
 * A block at a time, statement by statement, keeping the reads still good: `x.f` with x a local of the
 * function (a block's local at top level, not a global: a function could change it) that no function the
 * function defines assigns.
 *
 * - The first read is the first thing its statement evaluates, or comes after reads of names and literals
 *   only (ast::firstOperand): the hidden declaration goes right before that statement, and a read that
 *   stops the script (x none) stops it at the same place. A read on the right of `and` / `or` is no first
 *   read: it may not run.
 * - A later read takes the hidden local, in a branch or a loop of a later statement too (the first ran
 *   before it), as long as no statement from the first on (that one too) could change the field: x
 *   assigned or declared, code the analysis does not follow (a dprint, a class, an import, `this` outside
 *   a method), a write that may reach field f of x. With the analysis's marks (O3), by class as
 *   FieldHoisting reads them (a read with no mark is of any class); without (O2, or a node a pass made),
 *   a field write named f, an index write whose key may be f, a call of anything but a native that only
 *   reads its arguments.
 * - Only two reads or more: a single one stays.
 * - A program that names a metamethod anywhere is left alone, as RowHoisting leaves it: a field read
 *   could run code.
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
        // `readBefore`: the whole program as a pass before it read it for the same compile, nullptr to read it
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
