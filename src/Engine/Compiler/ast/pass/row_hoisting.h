#pragma once

/**
 * @file row_hoisting.h
 * @brief AST pass: hoists a repeatedly read row `t[k]` out of a loop so it is read once, before the
 *        loop.
 *
 *     for (var j = 0; j < @len0; j++)
 *     {
 *         res[i][j] = table[i][j] * 2
 *     }
 *
 * becomes
 *
 *     {
 *         var @row0 = res[i]
 *         var @row1 = table[i]
 *         for (var j = 0; j < @len0; j++)
 *         {
 *             @row0[j] = @row1[j] * 2
 *         }
 *     }
 *
 * t is a name and k is a name or a number; deeper indexing is left to read from the hoisted row. A
 * read is hoisted out of the outermost loop for which it is valid. The pass runs after
 * LoopInvariantHoisting, which has already moved a computed key such as `i + x` in `table[i + x]`
 * into a hidden local.
 *
 * Safety rules. Only applied inside a function (a function may reach any global). As in
 * LengthHoisting, the whole program is read to know which natives are safe.
 * - No name in the read is assigned or declared in the loop.
 * - Nothing in the loop can store a different value at `t[k]`: every call is to a native that
 *   modifies no table and calls no script code, and push / insert / pop / removeAt and index or field
 *   writes only target a list that cannot alias t (Ownership). A write into a row of t is allowed
 *   only when t exclusively owns its contents, since only then is a row of t guaranteed not to be t.
 * - The loop might never execute the read, so the hoisted read must not fail: only a read that
 *   cannot run code or raise an error is moved. A program that names a metamethod anywhere is
 *   skipped, since even a plain table runs `t.__get`; a metamethod name built at runtime
 *   (`"__g" + "et"`) is an accepted limit. t must be a list, table or string, where an integer key
 *   past the end or not present reads as none. t is known to be one of these when it is a local
 *   created from a literal, or an unchanging local that a `len` call has already measured (len
 *   raises an error on anything else). k is known to be an integer when it is a local only ever
 *   assigned integers.
 * - Alternatively, the hidden declaration right before the loop already reads it
 *   (`var @len0 = len(t[k])`), so hoisting adds no new failure.
 *
 * A compound assignment such as `t[a][k] += 1` reads `t[a]` only once, inside a loop or not, since
 * both reads use the same names back to back.
 */

#include "../ast_pass.h"

#include "program_view.h"

#include <memory>
#include <set>

namespace pg
{
    class RowHoistingPass : public AstPass
    {
    public:
        // `program`: where it puts what it reads of the whole program, for the passes after it to take
        explicit RowHoistingPass(std::shared_ptr<ast::ProgramFacts> program = std::make_shared<ast::ProgramFacts>()) : program(std::move(program)) {}

        std::string getName() const override { return "RowHoisting"; }

        bool runPass(VM* vm, std::queue<StatementPtr>& statements) override;

        std::string factsAbout(const std::set<std::string>& names, std::vector<std::shared_ptr<const void>>& keep) const override;

        // The reads hoisted by the last run
        long hoistedReads() const { return hoisted; }

    private:
        long hoisted = 0;

        // Of the program being compiled: read anew for each outermost script
        std::shared_ptr<ast::ProgramFacts> program;

        // The natives taken for a list's (NativeFacts::listMethodNatives), of the last run
        std::set<std::string> listNatives;
    };
}
