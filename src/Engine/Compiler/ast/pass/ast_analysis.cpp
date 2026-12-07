#include "stdafx.h"

#include "ast_analysis.h"

namespace pg
{
    namespace ast
    {
        bool hasSpecifier(const FunctionStatement& f)
        {
            if (f.returnType)
                return true;

            for (const auto& type : f.parameterTypes)
                if (type)
                    return true;

            return false;
        }

        void analyzeExpr(const ExprPtr& e, LoopFacts& f)
        {
            if (not e)
                return;

            const AstKind type = e->kind();

            if (type == AstKind::BinaryExpression)
            {
                auto b = std::static_pointer_cast<BinaryExpression>(e);

                analyzeExpr(b->leftExpr, f);
                analyzeExpr(b->rightExpr, f);
            }
            else if (type == AstKind::LogicExpression)
            {
                auto l = std::static_pointer_cast<LogicExpression>(e);

                analyzeExpr(l->leftExpr, f);
                analyzeExpr(l->rightExpr, f);
            }
            else if (type == AstKind::UnaryExpression)
            {
                analyzeExpr(std::static_pointer_cast<UnaryExpression>(e)->expr, f);
            }
            else if (type == AstKind::CompoundAtom)
            {
                analyzeExpr(std::static_pointer_cast<CompoundAtom>(e)->expr, f);
            }
            else if (type == AstKind::PreFixExpression)
            {
                f.mutated.insert(std::static_pointer_cast<PreFixExpression>(e)->name.text);
            }
            else if (type == AstKind::PostFixExpression)
            {
                f.mutated.insert(std::static_pointer_cast<PostFixExpression>(e)->name.text);
            }
            else if (type == AstKind::Assign)
            {
                auto a = std::static_pointer_cast<Assign>(e);

                f.mutated.insert(a->name.text);

                analyzeExpr(a->expr, f);
            }
            else if (type == AstKind::CallExpression)
            {
                auto c = std::static_pointer_cast<CallExpression>(e);

                f.hasCalls = true;

                analyzeExpr(c->caller, f);

                auto args = c->args;

                while (not args.empty())
                {
                    analyzeExpr(args.front(), f);
                    args.pop();
                }
            }
            else if (type == AstKind::Get)
            {
                analyzeExpr(std::static_pointer_cast<Get>(e)->object, f);
            }
            else if (type == AstKind::Set)
            {
                auto s = std::static_pointer_cast<Set>(e);

                analyzeExpr(s->object, f);
                analyzeExpr(s->value, f);
            }
            else if (type == AstKind::IndexGet)
            {
                auto i = std::static_pointer_cast<IndexGet>(e);

                analyzeExpr(i->object, f);
                analyzeExpr(i->index, f);
            }
            else if (type == AstKind::IndexSet)
            {
                auto i = std::static_pointer_cast<IndexSet>(e);

                analyzeExpr(i->object, f);
                analyzeExpr(i->index, f);
                analyzeExpr(i->value, f);
            }
            else if (type == AstKind::List)
            {
                auto entries = std::static_pointer_cast<List>(e)->entries;

                while (not entries.empty())
                {
                    analyzeExpr(entries.front().key, f);
                    analyzeExpr(entries.front().value, f);

                    entries.pop();
                }
            }
            // AnonymousFunction bodies are skipped: creating the closure runs
            // no body code; calling it sets hasCalls at the call site.
            // Atom / Var / This: nothing to record.
        }

        void analyzeStmt(const StatementPtr& s, LoopFacts& f)
        {
            if (not s)
                return;

            const AstKind type = s->kind();

            if (type == AstKind::ExpressionStatement)
            {
                analyzeExpr(std::static_pointer_cast<ExpressionStatement>(s)->expr, f);
            }
            else if (type == AstKind::VariableStatement)
            {
                auto v = std::static_pointer_cast<VariableStatement>(s);

                f.mutated.insert(v->name.text);

                analyzeExpr(v->expr, f);
            }
            else if (type == AstKind::FunctionStatement)
            {
                // Declaration shadows the name; body only runs when called
                f.mutated.insert(std::static_pointer_cast<FunctionStatement>(s)->name.text);
            }
            else if (type == AstKind::ClassStatement)
            {
                f.mutated.insert(std::static_pointer_cast<ClassStatement>(s)->name.text);
            }
            else if (type == AstKind::BlockStatement)
            {
                auto statements = std::static_pointer_cast<BlockStatement>(s)->statements;

                while (not statements.empty())
                {
                    analyzeStmt(statements.front(), f);

                    statements.pop();
                }
            }
            else if (type == AstKind::IfStatement)
            {
                auto i = std::static_pointer_cast<IfStatement>(s);

                analyzeExpr(i->condition, f);
                analyzeStmt(i->thenBranch, f);
                analyzeStmt(i->elseBranch, f);
            }
            else if (type == AstKind::WhileStatement)
            {
                auto w = std::static_pointer_cast<WhileStatement>(s);

                analyzeExpr(w->condition, f);
                analyzeStmt(w->body, f);
            }
            else if (type == AstKind::ForStatement)
            {
                auto fs = std::static_pointer_cast<ForStatement>(s);

                analyzeStmt(fs->initializer, f);
                analyzeExpr(fs->condition, f);
                analyzeExpr(fs->increment, f);
                analyzeStmt(fs->body, f);
            }
            else if (type == AstKind::ForInStatement)
            {
                auto fi = std::static_pointer_cast<ForInStatement>(s);

                f.mutated.insert(fi->varName.text);

                analyzeExpr(fi->iterable, f);
                analyzeStmt(fi->body, f);
            }
            else if (type == AstKind::ReturnStatement)
            {
                analyzeExpr(std::static_pointer_cast<ReturnStatement>(s)->value, f);
            }
            else if (type == AstKind::DPrintStatement)
            {
                analyzeExpr(std::static_pointer_cast<DPrintStatement>(s)->expr, f);
            }
            // Break / Continue / Import: nothing to record
        }

        void eachExpr(const ExprPtr& e, const ExprVisit& visit, bool intoFunctions, KeptFills fills)
        {
            if (not e)
                return;

            visit(e);

            const AstKind type = e->kind();

            if (type == AstKind::CallExpression)
            {
                auto c = std::static_pointer_cast<CallExpression>(e);
                eachExpr(c->caller, visit, intoFunctions, fills);

                auto args = c->args;

                while (not args.empty())
                {
                    eachExpr(args.front(), visit, intoFunctions, fills);
                    args.pop();
                }
            }
            else if (type == AstKind::IndexSet)
            {
                auto g = std::static_pointer_cast<IndexSet>(e);
                eachExpr(g->object, visit, intoFunctions, fills);
                eachExpr(g->index, visit, intoFunctions, fills);
                eachExpr(g->value, visit, intoFunctions, fills);
            }
            else if (type == AstKind::IndexGet)
            {
                auto g = std::static_pointer_cast<IndexGet>(e);
                eachExpr(g->object, visit, intoFunctions, fills);
                eachExpr(g->index, visit, intoFunctions, fills);
            }
            else if (type == AstKind::Get)
                eachExpr(std::static_pointer_cast<Get>(e)->object, visit, intoFunctions, fills);
            else if (type == AstKind::Set)
            {
                auto g = std::static_pointer_cast<Set>(e);
                eachExpr(g->object, visit, intoFunctions, fills);
                eachExpr(g->value, visit, intoFunctions, fills);
            }
            else if (type == AstKind::BinaryExpression)
            {
                auto b = std::static_pointer_cast<BinaryExpression>(e);
                eachExpr(b->leftExpr, visit, intoFunctions, fills);
                eachExpr(b->rightExpr, visit, intoFunctions, fills);
            }
            else if (type == AstKind::LogicExpression)
            {
                auto l = std::static_pointer_cast<LogicExpression>(e);
                eachExpr(l->leftExpr, visit, intoFunctions, fills);
                eachExpr(l->rightExpr, visit, intoFunctions, fills);
            }
            else if (type == AstKind::UnaryExpression)
                eachExpr(std::static_pointer_cast<UnaryExpression>(e)->expr, visit, intoFunctions, fills);
            else if (type == AstKind::CompoundAtom)
                eachExpr(std::static_pointer_cast<CompoundAtom>(e)->expr, visit, intoFunctions, fills);
            else if (type == AstKind::Assign)
                eachExpr(std::static_pointer_cast<Assign>(e)->expr, visit, intoFunctions, fills);
            else if (type == AstKind::List)
            {
                auto entries = std::static_pointer_cast<List>(e)->entries;

                while (not entries.empty())
                {
                    if (not entries.front().explicitKey)
                        eachExpr(entries.front().key, visit, intoFunctions, fills);

                    eachExpr(entries.front().value, visit, intoFunctions, fills);
                    entries.pop();
                }
            }
            else if (type == AstKind::AnonymousFunction and intoFunctions)
                eachExpr(std::static_pointer_cast<AnonymousFunction>(e)->body, visit, intoFunctions, fills);
        }

        void eachExpr(const StatementPtr& s, const ExprVisit& visit, bool intoFunctions, KeptFills fills)
        {
            if (not s)
                return;

            const AstKind type = s->kind();

            if (type == AstKind::ExpressionStatement)
                eachExpr(std::static_pointer_cast<ExpressionStatement>(s)->expr, visit, intoFunctions, fills);
            else if (type == AstKind::VariableStatement)
            {
                auto v = std::static_pointer_cast<VariableStatement>(s);
                eachExpr(v->expr, visit, intoFunctions, fills);

                if (fills == KeptFills::Walk)
                {
                    for (const auto& fill : v->keptFills)
                        eachExpr(fill, visit, intoFunctions, fills);
                }
            }
            else if (type == AstKind::ReturnStatement)
                eachExpr(std::static_pointer_cast<ReturnStatement>(s)->value, visit, intoFunctions, fills);
            else if (type == AstKind::DPrintStatement)
                eachExpr(std::static_pointer_cast<DPrintStatement>(s)->expr, visit, intoFunctions, fills);
            else if (type == AstKind::BlockStatement)
            {
                auto statements = std::static_pointer_cast<BlockStatement>(s)->statements;

                while (not statements.empty())
                {
                    eachExpr(statements.front(), visit, intoFunctions, fills);
                    statements.pop();
                }
            }
            else if (type == AstKind::IfStatement)
            {
                auto i = std::static_pointer_cast<IfStatement>(s);
                eachExpr(i->condition, visit, intoFunctions, fills);
                eachExpr(i->thenBranch, visit, intoFunctions, fills);
                eachExpr(i->elseBranch, visit, intoFunctions, fills);
            }
            else if (type == AstKind::WhileStatement)
            {
                auto w = std::static_pointer_cast<WhileStatement>(s);
                eachExpr(w->condition, visit, intoFunctions, fills);
                eachExpr(w->body, visit, intoFunctions, fills);
            }
            else if (type == AstKind::ForStatement)
            {
                auto f = std::static_pointer_cast<ForStatement>(s);
                eachExpr(f->initializer, visit, intoFunctions, fills);
                eachExpr(f->condition, visit, intoFunctions, fills);
                eachExpr(f->increment, visit, intoFunctions, fills);
                eachExpr(f->body, visit, intoFunctions, fills);
            }
            else if (type == AstKind::ForInStatement)
            {
                auto f = std::static_pointer_cast<ForInStatement>(s);
                eachExpr(f->iterable, visit, intoFunctions, fills);
                eachExpr(f->body, visit, intoFunctions, fills);
            }
            else if (type == AstKind::FunctionStatement and intoFunctions)
                eachExpr(std::static_pointer_cast<FunctionStatement>(s)->body, visit, intoFunctions, fills);
            else if (type == AstKind::ClassStatement and intoFunctions)
            {
                auto methods = std::static_pointer_cast<ClassStatement>(s)->methods;

                while (not methods.empty())
                {
                    eachExpr(methods.front()->body, visit, intoFunctions, fills);
                    methods.pop();
                }
            }
        }

        void eachStatement(const StatementPtr& body, const std::function<void(const StatementPtr&)>& visit)
        {
            if (not body)
                return;

            visit(body);

            switch (body->kind())
            {
                case AstKind::BlockStatement:
                    for (auto statements = std::static_pointer_cast<BlockStatement>(body)->statements; not statements.empty(); statements.pop())
                        eachStatement(statements.front(), visit);
                    return;

                case AstKind::IfStatement:
                    eachStatement(std::static_pointer_cast<IfStatement>(body)->thenBranch, visit);
                    eachStatement(std::static_pointer_cast<IfStatement>(body)->elseBranch, visit);
                    return;

                case AstKind::WhileStatement:
                    eachStatement(std::static_pointer_cast<WhileStatement>(body)->body, visit);
                    return;

                case AstKind::ForStatement:
                    eachStatement(std::static_pointer_cast<ForStatement>(body)->initializer, visit);
                    eachStatement(std::static_pointer_cast<ForStatement>(body)->body, visit);
                    return;

                case AstKind::ForInStatement:
                    eachStatement(std::static_pointer_cast<ForInStatement>(body)->body, visit);
                    return;

                default:
                    return;
            }
        }

        const ExprPtr& unwrapParens(const ExprPtr& e)
        {
            const ExprPtr* inner = &e;

            while (*inner and (*inner)->kind() == AstKind::CompoundAtom)
                inner = &static_cast<CompoundAtom*>(inner->get())->expr;

            return *inner;
        }

        ExprPtr firstOperand(const ExprPtr& e, const std::function<bool(const std::string&)>& safeName)
        {
            if (not e)
                return nullptr;

            switch (e->kind())
            {
                case AstKind::BinaryExpression:
                {
                    auto b = std::static_pointer_cast<BinaryExpression>(e);
                    const ExprPtr& left = unwrapParens(b->leftExpr);

                    if (safeName and left and (left->kind() == AstKind::Atom or (left->kind() == AstKind::Var and safeName(varName(left)))))
                        return firstOperand(b->rightExpr, safeName);

                    return firstOperand(b->leftExpr, safeName);
                }

                // The right side may not be evaluated
                case AstKind::LogicExpression: return firstOperand(std::static_pointer_cast<LogicExpression>(e)->leftExpr, safeName);
                case AstKind::UnaryExpression: return firstOperand(std::static_pointer_cast<UnaryExpression>(e)->expr, safeName);
                case AstKind::CompoundAtom: return firstOperand(std::static_pointer_cast<CompoundAtom>(e)->expr, safeName);
                case AstKind::Assign: return safeName ? firstOperand(std::static_pointer_cast<Assign>(e)->expr, safeName) : e;
                default: return e;
            }
        }

        IncrementParts incrementParts(const ExprPtr& e)
        {
            if (e->kind() == AstKind::PreFixExpression)
            {
                auto p = static_cast<PreFixExpression*>(e.get());
                return {p->expr, &p->name, p->op.type == TokenType::INCREMENT, true};
            }

            auto p = static_cast<PostFixExpression*>(e.get());
            return {p->expr, &p->name, p->op.type == TokenType::INCREMENT, false};
        }

        int lineOf(const ExprPtr& e)
        {
            if (not e)
                return 0;

            auto first = [](int a, int b) { return a != 0 ? a : b; };

            switch (e->kind())
            {
                case AstKind::BinaryExpression:  { auto x = static_cast<BinaryExpression*>(e.get());  return first(lineOf(x->leftExpr), x->op.line); }
                case AstKind::LogicExpression:   { auto x = static_cast<LogicExpression*>(e.get());   return first(lineOf(x->leftExpr), x->op.line); }
                case AstKind::UnaryExpression:   return static_cast<UnaryExpression*>(e.get())->op.line;
                case AstKind::PreFixExpression:  return static_cast<PreFixExpression*>(e.get())->op.line;
                case AstKind::PostFixExpression: { auto x = static_cast<PostFixExpression*>(e.get()); return first(lineOf(x->expr), x->op.line); }
                case AstKind::CompoundAtom:      return lineOf(static_cast<CompoundAtom*>(e.get())->expr);
                case AstKind::List:              return static_cast<List*>(e.get())->squareBracket.line;
                case AstKind::AnonymousFunction: return static_cast<AnonymousFunction*>(e.get())->token.line;
                case AstKind::IndexGet:          { auto x = static_cast<IndexGet*>(e.get());          return first(lineOf(x->object), x->bracket.line); }
                case AstKind::IndexSet:          { auto x = static_cast<IndexSet*>(e.get());          return first(lineOf(x->object), x->bracket.line); }
                case AstKind::This:              return static_cast<This*>(e.get())->name.line;
                case AstKind::Var:               return static_cast<Var*>(e.get())->name.line;
                case AstKind::Assign:            return static_cast<Assign*>(e.get())->name.line;
                case AstKind::CallExpression:    { auto x = static_cast<CallExpression*>(e.get());    return first(lineOf(x->caller), x->paren.line); }
                case AstKind::Get:               { auto x = static_cast<Get*>(e.get());               return first(lineOf(x->object), x->name.line); }
                case AstKind::Set:               { auto x = static_cast<Set*>(e.get());               return first(lineOf(x->object), x->name.line); }
                default:                         return 0;
            }
        }

        int lineOf(const StatementPtr& s)
        {
            if (not s)
                return 0;

            int line = 0;

            switch (s->kind())
            {
                case AstKind::ExpressionStatement: line = lineOf(static_cast<ExpressionStatement*>(s.get())->expr); break;
                case AstKind::VariableStatement:   line = static_cast<VariableStatement*>(s.get())->name.line; break;
                case AstKind::IfStatement:         line = lineOf(static_cast<IfStatement*>(s.get())->condition); break;
                case AstKind::WhileStatement:      line = lineOf(static_cast<WhileStatement*>(s.get())->condition); break;
                case AstKind::ForInStatement:      line = static_cast<ForInStatement*>(s.get())->varName.line; break;
                case AstKind::ForStatement:
                {
                    auto f = static_cast<ForStatement*>(s.get());
                    line = f->initializer ? lineOf(f->initializer) : lineOf(f->condition);
                    break;
                }
                default: break;
            }

            // The parser's line can be a blank line before the statement, at the top level
            return line != 0 ? line : static_cast<int>(s->line);
        }

        int countLocalSlots(const StatementPtr& s)
        {
            if (not s)
                return 0;

            const AstKind type = s->kind();

            if (type == AstKind::VariableStatement)
                return 1;

            if (type == AstKind::BlockStatement)
            {
                int count = 0;

                auto statements = std::static_pointer_cast<BlockStatement>(s)->statements;
                while (not statements.empty())
                {
                    count += countLocalSlots(statements.front());
                    statements.pop();
                }

                return count;
            }

            if (type == AstKind::IfStatement)
            {
                auto i = std::static_pointer_cast<IfStatement>(s);
                return countLocalSlots(i->thenBranch) + countLocalSlots(i->elseBranch);
            }

            if (type == AstKind::WhileStatement)
                return countLocalSlots(std::static_pointer_cast<WhileStatement>(s)->body);

            if (type == AstKind::ForStatement)
            {
                auto fs = std::static_pointer_cast<ForStatement>(s);
                return countLocalSlots(fs->initializer) + countLocalSlots(fs->body);
            }

            if (type == AstKind::ForInStatement)
            {
                // __table, __size, __i + the key variable
                return 4 + countLocalSlots(std::static_pointer_cast<ForInStatement>(s)->body);
            }

            // Local function/class declarations occupy one slot themselves
            if (type == AstKind::FunctionStatement or type == AstKind::ClassStatement)
                return 1;

            return 0;
        }
    }
}
