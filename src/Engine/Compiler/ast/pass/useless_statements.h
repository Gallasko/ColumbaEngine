#pragma once

/**
 * @file useless_statements.h
 * @brief AST pass: a statement whose value is dropped and that can do nothing else is removed.
 *
 *     a1 == a2;
 *     x;
 *     1;
 *
 * are gone. A statement kept would read its operands and drop what it made: removed, it cannot be
 * told apart, provided it runs no code. The language does not keep the error of a value nobody
 * reads: `a + 1;` may overflow, `-s;` refuse a string, and optimized they do not stop the script.
 * Only these are taken:
 * - literals, none included;
 * - a local in scope (a parameter, a `var` of an enclosing block or function, read before or as an
 *   upvalue);
 * - the operators: `==`, `!=`, `<` and the like, `+ - * / %`, negation and `not`;
 * - `and` / `or`, which only test what their operands are;
 * - parentheses around any of these.
 * A global stays, alone or as an operand: an undefined one is most likely a misspelled name, an
 * error worth keeping. Calls, field and index reads (metamethods), assignments and steps stay.
 *
 * A body of an `if` or a loop that was such a statement becomes an empty block. Anonymous
 * functions are left as they are.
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
