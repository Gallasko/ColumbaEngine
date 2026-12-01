#pragma once

/**
 * @file typer.h
 * @brief The types of a function's values (typed natives design, section 3).
 *
 * A function is walked in order with the type of each local at each point: an if joins its two
 * branches, a loop is walked again until its header's types stop changing, a break or a continue
 * joins where it goes. Every expression's type is kept (joined over the rounds), and every local's.
 *
 * A list or table literal of the function is a site: each variable holding it shares the site's
 * element type, so `grid[k] = cell; cell.push(3)` makes `grid[k]` a list of ints. A site handed to
 * what is not followed (a global, a list or table not made here, a call not typed) escapes: its
 * elements are unknown from then on.
 */

#include "types.h"

#include <map>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace pg
{
    class Expression;
    struct FunctionStatement;
    struct VM;

    namespace ast
    {
        struct ProgramView;

        namespace analysis
        {
            struct FunctionTypes
            {
                const FunctionStatement* function = nullptr;
                std::vector<Type> parameters;                             // as typed for this specialization
                Type returns;                                             // join of every return (none for falling off); its specifier when it has one
                std::unordered_map<const Expression*, Type> expressions;  // every expression, joined over loop rounds
                std::map<std::string, Type> locals;                       // each local name: join of every value it held
                std::vector<Type> sites;                                  // element type of each list/table literal, by site id
                bool recursive = false;                                   // it reached itself with no return type
            };

            class ProgramTypes
            {
            public:
                ProgramTypes(VM* vm, const ProgramView& program);
                ~ProgramTypes();

                // `f` typed with these parameter types (a parameter with a specifier always takes its
                // specifier's, a missing one is unknown); memoized by (f, the parameters' texts)
                const FunctionTypes& typeOf(const FunctionStatement& f, const std::vector<Type>& parameters);

                // Every specialization typed, in the order typed
                std::vector<const FunctionTypes*> all() const;

                VM* vm() const { return vmPtr; }
                const ProgramView& program() const { return *view; }

            private:
                VM* vmPtr;
                std::unique_ptr<ProgramView> view;

                std::map<std::pair<const FunctionStatement*, std::string>, std::unique_ptr<FunctionTypes>> typed;
                std::vector<const FunctionTypes*> order;
            };
        }
    }
}
