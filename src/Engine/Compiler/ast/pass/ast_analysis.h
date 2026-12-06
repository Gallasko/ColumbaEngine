#pragma once

/**
 * @file ast_analysis.h
 * @brief Shared conservative analysis helpers for AST passes.
 */

#include "Interpreter/expression.h"
#include "Interpreter/statement.h"

#include <functional>
#include <queue>
#include <set>
#include <string>
#include <vector>

namespace pg
{
    namespace ast
    {
        /**
         * What a statement/expression subtree may mutate.
         *
         * - 'mutated' contains every name assigned, declared, or touched by
         *   prefix/postfix operators anywhere in the analyzed region.
         * - 'hasCalls' is set when ANY call appears: a call can mutate
         *   captured locals and globals, so callers must treat everything as
         *   potentially changed.
         *
         * Nested function/class bodies are skipped (they only run when
         * called, and a call sets hasCalls).
         */
        struct LoopFacts
        {
            std::set<std::string> mutated;
            bool hasCalls = false;
        };

        // A parameter or the return of `f` has a type specifier: what enters or leaves it converts, so
        // a pass that copies its body elsewhere would drop the conversion
        bool hasSpecifier(const FunctionStatement& f);

        void analyzeExpr(const ExprPtr& e, LoopFacts& f);
        void analyzeStmt(const StatementPtr& s, LoopFacts& f);

        /**
         * Conservative upper bound of the local slots a function body can create: every
         * declaration counts, sibling blocks are summed even though their slots are reused, for-in
         * adds its three hidden iteration locals plus the key variable. Nested function/class
         * bodies have their own slot space and are excluded.
         */
        int countLocalSlots(const StatementPtr& s);

        using ExprVisit = std::function<void(const ExprPtr&)>;

        // Whether a walk goes into the statements a top-level var keeps with it (VariableStatement::keptFills):
        // they run with its initializer, and only the passes that read what runs look in them
        enum class KeptFills { Skip, Walk };

        // An expression or a statement and every expression below it, each before those it holds; in
        // the bodies of the functions and classes it defines only with `intoFunctions`
        void eachExpr(const ExprPtr& e, const ExprVisit& visit, bool intoFunctions = false, KeptFills fills = KeptFills::Skip);
        void eachExpr(const StatementPtr& s, const ExprVisit& visit, bool intoFunctions = false, KeptFills fills = KeptFills::Skip);

        // The first line written of an expression or a statement, 0 when its tokens say none. What a
        // pass makes in their place takes it: a runtime error and the profile then name the line
        // the code was written on
        int lineOf(const ExprPtr& e);
        int lineOf(const StatementPtr& s);

        // Local slots are addressed with a single byte; passes adding hidden locals stay under this
        constexpr int kMaxLocalSlots = 240;

        // The methods a list has of itself (NativeFacts::isListMethod): `v.push(x)` runs `push(v, x)`,
        // and `len` is a table's and a string's too. The VM gives each as a global of its own name with
        // "__" before it (`__push`), which no import is needed for: what ListMethodsPass turns such a
        // call into
        inline std::string listMethodGlobal(const std::string& method) { return "__" + method; }

        // A queue's items in order (the queue is taken by copy)
        template <typename T>
        std::vector<T> listOf(std::queue<T> q)
        {
            std::vector<T> out;

            while (not q.empty())
            {
                out.push_back(q.front());
                q.pop();
            }

            return out;
        }

        // A vector's items as a queue, in order
        template <typename T>
        std::queue<T> queueOf(const std::vector<T>& v)
        {
            std::queue<T> out;

            for (const auto& e : v)
                out.push(e);

            return out;
        }

        // The name of a variable read, "" for any other expression
        inline std::string varName(const ExprPtr& e)
        {
            if (e and e->kind() == AstKind::Var)
                return std::static_pointer_cast<Var>(e)->name.text;

            return "";
        }
    }
}
