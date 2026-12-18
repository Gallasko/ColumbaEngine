#pragma once

/**
 * @file settled_conditions.h
 * @brief AST pass: removes condition tests already decided by an earlier `if` that exits.
 *
 *     if (table[i] == none)
 *     {
 *         table[i] = value
 *         return
 *     }
 *
 *     if (table[i] != none and table[i].dist > value.dist)
 *
 * The second `if` only runs when the first condition was false, so `table[i] != none` is known to be
 * true there, and the test becomes
 *
 *     if (table[i].dist > value.dist)
 *
 * Facts are learned from an `if` with no else whose body always exits (return, break, continue, or
 * an if/else whose branches both exit): after it, its condition is false, and so is each of its `or`
 * operands. `x == none` being false means x is not none; `x != none` being false means it is none.
 * The facts stay valid as long as the following statements are such `if`s whose conditions run no
 * code; any other statement discards them. In the next `if`'s condition, a leading `and` operand that
 * a fact proves true is removed; an `if` whose whole condition is proven true is replaced by its then
 * branch.
 *
 * x is a name or a (possibly nested) index read `a[b]` of names and literals: nothing runs between
 * the two reads, so they return the same value. A program that names a metamethod, or that cannot be
 * read whole, is skipped, since a read could then run code.
 */

#include "../ast_pass.h"

namespace pg
{
    class SettledConditionsPass : public AstPass
    {
    public:
        std::string getName() const override { return "SettledConditions"; }

        bool runPass(VM* vm, std::queue<StatementPtr>& statements) override;

    private:
        bool programComplete = true;
        bool metamethods = false;
    };
}
