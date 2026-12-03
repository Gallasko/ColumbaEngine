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

            struct CallFact
            {
                enum class What { Script, Native, ListNative, Value, Unknown };

                const CallExpression* call = nullptr;
                What what = What::Unknown;
                std::string name;  // the function called, or the method's name
                std::string why;   // Unknown: "is not a function it can compile", "has no signature"; Native: "does not take (int, string)"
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
                Type returns;                                             // join of every return (none for falling off); its specifier when it has one
                std::unordered_map<const Expression*, Type> expressions;  // every expression, joined over loop rounds
                std::map<std::string, Type> locals;                       // each local name: join of every value it held
                std::vector<Type> sites;                                  // element type of each list/table literal, by site id
                bool recursive = false;                                   // it reached itself with no return type
                std::vector<CallFact> calls;                              // each call once, in the order first met
                std::vector<TypedWrite> typedWrites;                      // each write once, `written` joined over rounds
                std::map<std::string, int> localLines;                    // each local's line ("name#2": a second declaration of name)
                std::set<const Expression*> globalReads;                  // the names read that are not locals
                std::unordered_map<const void*, std::string> localKeys;   // each declaration (its statement, a parameter's Var) and each use of a local (Var, Assign) by its key in `locals`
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

                // A native's shapes from its specs (NativeFacts) as the typer reads them, nullptr when it declares
                // none (read once a name)
                const NativeSignature* signatureOf(const std::string& name);

            private:
                VM* vmPtr;
                std::unique_ptr<ProgramView> view;

                std::map<std::pair<const FunctionStatement*, std::string>, std::unique_ptr<FunctionTypes>> typed;
                std::vector<const FunctionTypes*> order;
                std::set<std::pair<const FunctionStatement*, std::string>> inProgress;

                std::map<std::string, Type> consts;
                std::map<std::string, std::optional<NativeSignature>> signatures;
            };
        }
    }
}
