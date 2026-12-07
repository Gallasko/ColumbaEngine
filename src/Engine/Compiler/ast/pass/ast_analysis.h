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

        // A statement and each statement it holds, each before those it holds: the branches of an if, the
        // bodies of the loops, a for's initializer. Not into the functions and classes it defines
        void eachStatement(const StatementPtr& body, const std::function<void(const StatementPtr&)>& visit);

        // The expression inside its parentheses, as many as there are: `((xs))` is `xs`
        const ExprPtr& unwrapParens(const ExprPtr& e);

        // The operand an expression evaluates before anything else: down the left operands of its operators
        // to the first that is none (a read a condition makes first). With `safeName`, on past a left operand
        // that is a literal or a name it says cannot fail (a local in sight, a global surely defined), to the
        // right one, and into the value an assignment stores: `res += a + p.x` reads p.x before anything that
        // could stop the script or run code
        ExprPtr firstOperand(const ExprPtr& e, const std::function<bool(const std::string&)>& safeName = nullptr);

        // A ++ or -- of either form (PreFixExpression, PostFixExpression), read alike
        struct IncrementParts
        {
            ExprPtr target;       // the field or element stepped (`t.n++`), nullptr for a variable's
            const Token* name;    // the variable stepped, when target is nullptr
            bool increment;       // ++, else --
            bool prefix;          // ++x, else x++
        };

        // `e` a PreFixExpression or a PostFixExpression
        IncrementParts incrementParts(const ExprPtr& e);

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
