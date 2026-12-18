#pragma once

/**
 * @file run_once.h
 * @brief AST pass: top-level code that would do the same work on every run of a script on a VM
 *        runs only on the first run.
 *
 * A rule script runs in full on every call, and so do the modules it imports. Without this pass,
 * its top-level `fun` definitions created a new closure each time, and the code filling its `const`
 * tables wrote the same entries again. Like a `const` initializer (VariableStatement::isConst), these
 * now run on the script's first run on a VM and are kept for later runs (OP_Global_Missing;
 * reloading the script on the VM runs them again, VM::forgetKeptConsts):
 *
 * - A top-level `fun` that is defined once in the whole program and never assigned (no assignment,
 *   variable or class with its name anywhere: ast::ProgramView) is marked
 *   FunctionStatement::keptOnce.
 * - The statements right after a top-level `const t = ...` that set an entry of it to a constant
 *   (`t["key"] = "value"`, `t.key = 3`) become part of its initializer
 *   (VariableStatement::keptFills): nothing runs between them, so nothing could observe the table
 *   half-filled. Function definitions and other consts built from constant data may appear in
 *   between; any other statement ends the sequence of fills.
 *
 * The whole program is read once per outermost script compiled, and modules compiled during that
 * time share the result (as in FunctionInlining). The consts are walked by ast::walkConsts. Only one
 * walk decides the fills: when the whole-program analysis is on, ProgramConstsPass walks them first
 * with everything it knows, and this pass is constructed with `fills` off so it only marks functions.
 */

#include "../ast_pass.h"

#include <functional>
#include <set>
#include <string>
#include <vector>

namespace pg
{
    namespace ast
    {
        // What the walk of a file's top level found for one statement
        struct Join
        {
            bool joined = false;
            size_t target = 0;           // Joined: the index of the const it joins
            std::set<std::string> open;  // Joined: the consts open then
        };

        // The walk of a file's top level, one Join per statement. The consts declared in a row stay
        // open: a statement setting a constant entry of one joins it when `fills` allows that const,
        // one that `makes` says makes them joins the const of the index it gives (negative: none),
        // anything else closes them. A constant entry the plain walk joins (its const declared one,
        // only declared consts, definitions and such entries between) joins whatever `fills` says: a
        // module imported twice in a run would otherwise set it again at the second import.
        // `isConst`: a declaration that counts as a const.
        // `inOrder`: joined, statements run in the order of their consts, so a statement whose const
        // comes before the last one joined stays where it is and closes them: it would run before
        // what it follows. Constant entries of distinct consts are independent of each other, so one
        // may still go back past them, not past a statement that may read its const
        std::vector<Join> walkConsts(const std::vector<StatementPtr>& statements,
                                     const std::function<bool(const VariableStatement&)>& isConst,
                                     const std::function<bool(size_t target)>& fills,
                                     const std::function<int(size_t statement, const std::vector<size_t>& open)>& makes,
                                     bool inOrder);

        // The plain walk: the declared consts and their constant entries, nothing known of the program.
        // What RunOncePass joins without the analysis, and what a file the analysis decided nothing for gets
        std::vector<Join> plainJoins(const std::vector<StatementPtr>& statements);
    }

    class RunOncePass : public AstPass
    {
    public:
        // `fills`: whether this pass joins the constant fills of the consts (off when ProgramConstsPass
        // decided them)
        explicit RunOncePass(bool fills = true) : fills(fills) {}

        std::string getName() const override { return "RunOnce"; }

        bool runPass(VM* vm, std::queue<StatementPtr>& statements) override;

        std::string factsAbout(const std::set<std::string>& names, std::vector<std::shared_ptr<const void>>& keep) const override;

    private:
        bool fills;

        // The functions of the program defined once and never written: kept from run to run
        std::set<std::string> keptFunctions;
    };
}
