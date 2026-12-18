#pragma once

/**
 * @file ast_survey.h
 * @brief AST "pass" that reports optimization opportunities for other passes without changing the
 *        program.
 *
 * Enabled by setting the environment variable PG_AST_SURVEY=<file>; EntitySystem::setupVm then adds
 * the pass. Every script compiled by the AST front-end appends a report to that file listing:
 *
 *   - functions whose body is a single `return <expression>`, with how often the file calls each
 *     of them (inlining candidates: `fun has(t, k) { return contain(t, k) }`);
 *   - the most-called functions, by name;
 *   - loops whose condition calls `len(x)` while the body never modifies x (no assignment to x, and
 *     no push / insert / removeAt / pop on it): the length could be read once before the loop;
 *   - field reads repeated in a single loop body on a variable the body never assigns (e.g.
 *     `a.requires` read four times): candidates for caching in a hidden local;
 *   - how many loops contain a call (the loop-invariant hoisting pass skips those).
 *
 * Read-only: it never transforms the statements and always returns false.
 */

#include "../ast_pass.h"

namespace pg
{
    class AstSurveyPass : public AstPass
    {
    public:
        explicit AstSurveyPass(const std::string& outPath) : outPath(outPath) {}

        std::string getName() const override { return "AstSurvey"; }

        bool runPass(VM* vm, std::queue<StatementPtr>& statements) override;

    private:
        std::string outPath;
    };
}
