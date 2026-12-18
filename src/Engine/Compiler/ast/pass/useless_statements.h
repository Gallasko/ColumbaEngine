#pragma once

/**
 * @file useless_statements.h
 * @brief AST pass: removes statements whose value is discarded and that have no other effect.
 *
 *     a1 == a2;
 *     x;
 *     1;
 *
 * are removed. Kept, such a statement would only evaluate its operands and discard the result; as
 * long as it runs no code, removing it cannot be observed. The language does not preserve errors from
 * a value nobody reads: `a + 1;` may overflow and `-s;` would reject a string, but once optimized
 * they raise no error. Only statements built from these are removed:
 * - literals, including none;
 * - a local in scope (a parameter, or a `var` of an enclosing block or function, read directly or as
 *   an upvalue);
 * - the operators `==`, `!=`, `<` and the other comparisons, `+ - * / %`, negation and `not`;
 * - `and` / `or`, which only test their operands;
 * - parentheses around any of these.
 * A global is kept, alone or as an operand: an undefined global is most likely a misspelled name, an
 * error worth keeping. Calls, field and index reads (which may run metamethods), assignments and
 * increments/decrements are kept.
 *
 * If the body of an `if` or a loop was such a statement, it becomes an empty block. Anonymous
 * functions are left unchanged.
 */

#include "../ast_pass.h"

namespace pg
{
    class UselessStatementsPass : public AstPass
    {
    public:
        std::string getName() const override { return "UselessStatements"; }

        bool runPass(VM* vm, std::queue<StatementPtr>& statements) override;
    };
}
