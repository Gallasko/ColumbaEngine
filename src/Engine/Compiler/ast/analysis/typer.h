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
#include <optional>
#include <queue>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace pg
{
    class Expression;
    class Statement;
    struct CallExpression;
    struct FunctionStatement;
    struct VM;

    namespace ast
    {
        struct ProgramView;

        namespace analysis
        {
            // What a call of the function runs, as far as the typer can tell
            struct FunctionTypes;
            struct NativeShape;
            class NativeFacts;

            struct CallFact
            {
                enum class Target { Script, Native, ListNative, Value, Unknown };

                const CallExpression* call = nullptr;
                Target target = Target::Unknown;
                std::string name;  // the function called, or the method's name
                // Unknown: "is not a function it can compile", "is a class: ...", "has no signature"; Native: "does not take (int, string)"
                std::string reason;
                const FunctionTypes* callee = nullptr;  // Script: the specialization the last round called
            };

            // A write into a list or table whose element type a specifier fixed: what it holds, what is written
            struct TypedWrite
            {
                const Expression* at = nullptr;
                Type element;
                Type written;
            };

            struct FunctionTypes
            {
                const FunctionStatement* function = nullptr;
                std::vector<Type> parameters;                             // as typed for this specialization
                // Join of every return (none for falling off); its specifier when it has one
                Type returns;
                std::unordered_map<const Expression*, Type> expressions;  // every expression, joined over loop rounds
                std::map<std::string, Type> locals;                       // each local name: join of every value it held
                std::vector<Type> sites;                                  // element type of each list/table literal, by site id
                bool recursive = false;                                   // it reached itself with no return type
                std::vector<CallFact> calls;                              // each call once, in the order first met
                std::vector<TypedWrite> typedWrites;                      // each write once, `written` joined over rounds
                // Those that may hold a list or table not only of this function's own sites, at some level (a
                // specifier's, a parameter's): its type is a word given, its writes not all followed
                std::set<const Expression*> foreign;
                // It reads entries of such a list or table (an escaped one aside: those read as unknown), or calls a
                // function that does and has no return type: a value read may be anything something else wrote
                // there, wherever it is put
                bool readsForeign = false;
                // How many levels of what it returns, outermost first, are its own sites that never escaped (none
                // with a return type, or when it reads foreign entries)
                int ownReturnLevels = 0;
                std::map<std::string, int> localLines;                    // each local's line ("name#2": a second declaration of name)
                std::set<const Expression*> globalReads;                  // the names read that are not locals
                // Each declaration (its statement, a parameter's Var) and each use of a local (Var, Assign) by its key in `locals`
                std::unordered_map<const void*, std::string> localKeys;
            };

            class ProgramTypes
            {
            public:
                // `statements`: the file's top-level ones, for its consts (none: no const is known)
                ProgramTypes(VM* vm, const ProgramView& program, const std::queue<std::shared_ptr<Statement>>* statements = nullptr);
                ~ProgramTypes();

                // `f` typed with these parameter types (a parameter with a specifier always takes its
                // specifier's, a missing one is unknown); memoized by (f, the parameters' texts)
                const FunctionTypes& typeOf(const FunctionStatement& f, const std::vector<Type>& parameters);

                // Every specialization typed, in the order typed
                std::vector<const FunctionTypes*> all() const;

                VM* vm() const { return vmPtr; }
                const ProgramView& program() const { return *view; }

                // A specialization being typed right now (a call reaching it is recursion), and its facts
                FunctionTypes* typing(const FunctionStatement& f, const std::vector<Type>& parameters);

                // A top-level `const NAME = <literal>` of the file: the literal's type (nullptr: none)
                const Type* constType(const std::string& name) const;

                // The natives' specs, read from the VM (none: the base table), each parsed once
                const NativeFacts& natives() const { return *facts; }

                // A native's result for these arguments by one of its shapes; nullopt when the shape does not
                // take them (a count it does not take, an argument of kinds its parameter refuses, as a
                // `native fun` checks them). Each variable binds to the join of the argument parts of known
                // kinds (`T?` given an int? binds the int), to nothing yet when its only parts are nothing yet
                // (a loop's first round), else it is unknown. Trailing `?` parameters may be left out
                static std::optional<Type> instantiate(const NativeShape& shape, const std::vector<Type>& given);

                // The argument proved to be of the parameter's type, for choosing an overload: no unknown, its
                // kinds among the parameter's (none too, no int for a float), its elements so at each level,
                // and nothing yet does not fit. `any` and a variable take anything. Only for an overload's spec
                // with no variables: whether two parameters bind a variable alike, and a function parameter's
                // shape, are not checked
                static bool writeFitsElement(const Type& parameter, const Type& argument);

            private:
                VM* vmPtr;
                std::unique_ptr<ProgramView> view;

                std::map<std::pair<const FunctionStatement*, std::string>, std::unique_ptr<FunctionTypes>> typed;
                std::vector<const FunctionTypes*> order;
                std::set<std::pair<const FunctionStatement*, std::string>> inProgress;

                std::map<std::string, Type> consts;
                std::unique_ptr<NativeFacts> facts;
            };

            // The list a list's method call acts on: the object of `xs.push(v)`, the first argument of
            // `push(xs, v)`; nullptr when the call has none
            std::shared_ptr<Expression> listOperand(const CallExpression& call);

            // The specializations a call of `entry` runs: itself, then each script call's callee, depth first,
            // each once (the calls of the last round)
            std::vector<const FunctionTypes*> reachedFrom(const FunctionTypes& entry);

            // The kinds a parameter takes: its own, and an int where it takes a float
            uint16_t widenedKinds(const Type& parameter);
        }
    }
}
