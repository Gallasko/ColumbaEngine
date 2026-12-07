#pragma once

/**
 * @file program_consts.h
 * @brief AST pass: what the whole program shows to be made once, read before any pass rewrites it.
 *
 * Runs first, at O3 only (VmOptimizationLevel), so that the analysis and what it decides see the
 * same statements. For the script compiled and every module it imports (ast::ProgramEffects):
 *
 * - A top-level `var` the program defines once, never rebinds and never writes into, made of what
 *   is the same on every run, is a const (VariableStatement::inferredConst).
 * - A statement in a run of consts (ast::walkConsts) that sets a constant entry of one, or reads
 *   only what is the same on every run and writes only into them, joins it
 *   (VariableStatement::keptFills): it is part of making it. The passes after this one do not see
 *   it: it runs once.
 *
 * - At O3, what the analysis found of an expression is marked on it (ProgramEffects::Marks): a field
 *   read of what is surely an instance, an element read of a counted loop in range, the classes a field
 *   write may write into, the fields a call may write. The passes after read them; a mark not set means
 *   nothing is known.
 *
 * A module is compiled from a parse of its own, of the same source as the one analyzed: what was
 * decided is applied by index, the marks by the order of a walk of the expressions. A file that does
 * not line up has nothing applied, nor marked.
 *
 * A `constexpr` is a promise the compiler checks, and what a program means rests on what joins it. So
 * the pass runs at every level: below O3 (`everything` off) it reads the program for a constexpr, and
 * only a program that has one is analyzed, then gets what O3 gets. One not proved does not compile
 * (ast::ConstexprProblem).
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
