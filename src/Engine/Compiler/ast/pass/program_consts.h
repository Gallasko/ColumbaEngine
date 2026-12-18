#pragma once

/**
 * @file program_consts.h
 * @brief AST pass: runs the whole-program analysis before any other pass rewrites the code, and
 *        records which values are built once and what it learned about each expression.
 *
 * Runs first, so that the analysis and the decisions based on it see the same statements. At O3
 * (VmOptimizationLevel) it always analyzes; below O3, see the constexpr paragraph at the end. For the
 * script being compiled and every module it imports (ast::ProgramEffects):
 *
 * - A top-level `var` that the program defines once, never reassigns, never writes into, and
 *   initializes from values that are the same on every run is inferred to be a const
 *   (VariableStatement::inferredConst).
 * - A statement in a sequence of consts (ast::walkConsts) that sets a constant entry of one of them,
 *   or that reads only values that are the same on every run and writes only into those consts,
 *   becomes part of the const's initialization (VariableStatement::keptFills). Later passes do not
 *   see it, since it runs only once.
 *
 * - At O3, what the analysis found about each expression is attached to it as marks
 *   (ProgramEffects::Marks): a field read on something that is definitely an instance, an element
 *   read in a counted loop that is in range, the classes a field write may write into, and the fields
 *   a call may write. Later passes read these marks; a missing mark means nothing is known.
 *
 * A module is compiled from its own parse of the same source that was analyzed. Decisions are applied
 * by statement index, and marks by the order of an expression walk. If a file's statements do not
 * line up, nothing is applied or marked for it.
 *
 * A `constexpr` is a promise the compiler verifies, and the program's meaning depends on which
 * statements become part of its initialization. So the pass runs at every optimization level: below
 * O3 (`everything` off) it scans the program for a constexpr, and only a program containing one is
 * analyzed, in which case it gets the same treatment as at O3. A constexpr that cannot be proven is
 * a compile error (ast::ConstexprProblem).
 */

#include "../ast_pass.h"
#include "effects.h"

#include <set>
#include <string>
#include <vector>

namespace pg
{
    class ProgramConstsPass : public AstPass
    {
    public:
        explicit ProgramConstsPass(bool everything = true) : everything(everything) {}

        std::string getName() const override { return everything ? "ProgramConsts" : "Constexpr"; }

        bool runPass(VM* vm, std::queue<StatementPtr>& statements) override;

        bool required() const override { return true; }

        std::vector<std::string> takeErrors() override;

        std::string factsAboutIdentifiers(const std::set<std::string>& identifiers) const override;

    private:
        // What the program's code reads and writes (when it could be read whole)
        ast::ProgramEffects effects;
        bool analyzed = false;
        bool marking = false;  // At O3: the facts found are marked on the expressions (ProgramEffects::findMarks)
        bool everything;
        bool enabled = true;  // Whether this program is to be changed
        std::vector<std::string> errors;
    };
}
