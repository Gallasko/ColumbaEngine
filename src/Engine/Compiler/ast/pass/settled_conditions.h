#pragma once

/**
 * @file settled_conditions.h
 * @brief AST pass: a test an `if` that leaves has already answered is not made again.
 *
 *     if (table[i] == none)
 *     {
 *         table[i] = value
 *         return
 *     }
 *
 *     if (table[i] != none and table[i].dist > value.dist)
 *
 * The second `if` only runs when the first was false, so `table[i] != none` is true there: it becomes
 *
 *     if (table[i].dist > value.dist)
 *
 * What is learned: an `if` with no else whose body always leaves (return, break, continue, or an
 * if/else whose two branches do) and whose condition is false. Each of its `or` operands is false
 * then: `x == none` says x is not none, `x != none` that it is. Learned facts last while the
 * statements that follow are such `if`s whose conditions run no code; the first other statement ends
 * them. A test on the left of the next `if`'s condition (its first `and` operands) that a fact
 * answers true is taken out; an `if` whose whole condition is answered true becomes its then branch.
 *
 * x is a name or `a[b]` of names and literals, nested: nothing runs between the two reads, so they
 * read the same. A program that names a metamethod (or is not read whole) is left alone, as a read
 * may then run code.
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
