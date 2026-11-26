#include "stdafx.h"

#include "settled_conditions.h"

#include "ast_analysis.h"
#include "program_view.h"

#include "Compiler/vm.h"
#include "Interpreter/expression.h"
#include "Interpreter/statement.h"

#include <vector>

namespace pg
{
    using namespace ast;

    namespace
    {
        ExprPtr unwrap(ExprPtr e)
        {
            while (e and e->kind() == AstKind::CompoundAtom)
                e = std::static_pointer_cast<CompoundAtom>(e)->expr;

            return e;
        }

        // Read twice with nothing run between, it reads the same: a name, a literal, `a[b]` of those
        bool steadyRead(const ExprPtr& raw)
        {
            const ExprPtr e = unwrap(raw);

            if (not e)
                return false;

            switch (e->kind())
            {
                case AstKind::Var:
                case AstKind::Atom:
                    return true;

                case AstKind::IndexGet:
                {
                    auto i = std::static_pointer_cast<IndexGet>(e);
                    return steadyRead(i->object) and steadyRead(i->index);
                }

                default: return false;
            }
        }

        bool sameRead(const ExprPtr& rawA, const ExprPtr& rawB)
        {
            const ExprPtr a = unwrap(rawA);
            const ExprPtr b = unwrap(rawB);

            if (not a or not b or a->kind() != b->kind())
                return false;

            switch (a->kind())
            {
                case AstKind::Var:
                    return std::static_pointer_cast<Var>(a)->name.text == std::static_pointer_cast<Var>(b)->name.text;

                case AstKind::Atom:
                {
                    const auto& x = std::static_pointer_cast<Atom>(a)->value;
                    const auto& y = std::static_pointer_cast<Atom>(b)->value;
                    return x.type == y.type and x.toString() == y.toString();
                }

                case AstKind::IndexGet:
                {
                    auto x = std::static_pointer_cast<IndexGet>(a);
                    auto y = std::static_pointer_cast<IndexGet>(b);
                    return sameRead(x->object, y->object) and sameRead(x->index, y->index);
                }

                default: return false;
            }
        }

        // `x == none` (isNone true) or `x != none` (false), either way round, x a steady read
        bool noneTest(const ExprPtr& raw, ExprPtr& read, bool& isNone)
        {
            const ExprPtr e = unwrap(raw);

            if (not e or e->kind() != AstKind::BinaryExpression)
                return false;

            auto b = std::static_pointer_cast<BinaryExpression>(e);

            if (b->op.type != TokenType::EQUALEQUAL and b->op.type != TokenType::NOTEQUAL)
                return false;

            const ExprPtr left = unwrap(b->leftExpr);
            const ExprPtr right = unwrap(b->rightExpr);

            if (right and right->kind() == AstKind::NoneAtom)
                read = left;
            else if (left and left->kind() == AstKind::NoneAtom)
                read = right;
            else
                return false;

            isNone = b->op.type == TokenType::EQUALEQUAL;
            return steadyRead(read);
        }

        bool isLogic(const ExprPtr& e, TokenType type)
        {
            return e and e->kind() == AstKind::LogicExpression
                and std::static_pointer_cast<LogicExpression>(e)->op.type == type;
        }

        void disjunctsOf(const ExprPtr& raw, std::vector<ExprPtr>& out)
        {
            const ExprPtr e = unwrap(raw);

            if (isLogic(e, TokenType::LOGICOR))
            {
                auto l = std::static_pointer_cast<LogicExpression>(e);
                disjunctsOf(l->leftExpr, out);
                disjunctsOf(l->rightExpr, out);
            }
            else
                out.push_back(e);
        }

        // Evaluated, it runs no code: steady reads, literals, compares and logic on those. Arithmetic
        // and `not` may stop the script, which only means what follows is never reached
        bool runsNoCode(const ExprPtr& raw)
        {
            const ExprPtr e = unwrap(raw);

            if (not e)
                return false;

            switch (e->kind())
            {
                case AstKind::NoneAtom: return true;

                case AstKind::UnaryExpression:
                    return runsNoCode(std::static_pointer_cast<UnaryExpression>(e)->expr);

                case AstKind::BinaryExpression:
                {
                    auto b = std::static_pointer_cast<BinaryExpression>(e);
                    return runsNoCode(b->leftExpr) and runsNoCode(b->rightExpr);
                }

                case AstKind::LogicExpression:
                {
                    auto l = std::static_pointer_cast<LogicExpression>(e);
                    return runsNoCode(l->leftExpr) and runsNoCode(l->rightExpr);
                }

                default: return steadyRead(e);
            }
        }

        bool alwaysLeaves(const StatementPtr& s)
        {
            if (not s)
                return false;

            switch (s->kind())
            {
                case AstKind::ReturnStatement:
                case AstKind::BreakStatement:
                case AstKind::ContinueStatement:
                    return true;

                case AstKind::BlockStatement:
                {
                    const auto& statements = std::static_pointer_cast<BlockStatement>(s)->statements;
                    return not statements.empty() and alwaysLeaves(statements.back());
                }

                case AstKind::IfStatement:
                {
                    auto i = std::static_pointer_cast<IfStatement>(s);
                    return i->elseBranch and alwaysLeaves(i->thenBranch) and alwaysLeaves(i->elseBranch);
                }

                default: return false;
            }
        }

        struct Fact
        {
            ExprPtr read;
            bool isNone;
        };

        struct Settler
        {
            bool changed = false;

            // A test the facts answer true
            static bool settledTrue(const ExprPtr& e, const std::vector<Fact>& facts)
            {
                ExprPtr read;
                bool isNone;

                if (not noneTest(e, read, isNone))
                    return false;

                for (const auto& fact : facts)
                {
                    if (fact.isNone == isNone and sameRead(fact.read, read))
                        return true;
                }

                return false;
            }

            // The condition without its first `and` operands the facts answer true; nullptr when all
            // of it is
            static ExprPtr dropSettled(const ExprPtr& raw, const std::vector<Fact>& facts)
            {
                const ExprPtr e = unwrap(raw);

                if (isLogic(e, TokenType::LOGICAND))
                {
                    auto l = std::static_pointer_cast<LogicExpression>(e);
                    const ExprPtr left = dropSettled(l->leftExpr, facts);

                    if (not left)
                        return dropSettled(l->rightExpr, facts);

                    if (left != l->leftExpr)
                        return std::make_shared<LogicExpression>(left, l->op, l->rightExpr);

                    return raw;
                }

                return settledTrue(e, facts) ? nullptr : raw;
            }

            void list(std::queue<StatementPtr>& statements)
            {
                std::vector<StatementPtr> all = listOf(statements);
                std::vector<Fact> facts;

                for (auto& s : all)
                {
                    statement(s);

                    if (not s or s->kind() != AstKind::IfStatement)
                    {
                        facts.clear();
                        continue;
                    }

                    auto i = std::static_pointer_cast<IfStatement>(s);

                    if (not facts.empty())
                    {
                        const ExprPtr condition = dropSettled(i->condition, facts);

                        if (not condition)
                        {
                            // Always true: its then is what runs, its else never does
                            s = i->thenBranch;
                            changed = true;
                            facts.clear();
                            continue;
                        }

                        if (condition != i->condition)
                        {
                            i->condition = condition;
                            changed = true;
                        }
                    }

                    if (i->elseBranch or not alwaysLeaves(i->thenBranch) or not runsNoCode(i->condition))
                    {
                        facts.clear();
                        continue;
                    }

                    // Past it, each of its `or` operands was false
                    std::vector<ExprPtr> disjuncts;
                    disjunctsOf(i->condition, disjuncts);

                    for (const auto& d : disjuncts)
                    {
                        ExprPtr read;
                        bool isNone;

                        if (noneTest(d, read, isNone))
                            facts.push_back({read, not isNone});
                    }
                }

                std::queue<StatementPtr> out;
                for (auto& s : all)
                    out.push(s);

                statements = std::move(out);
            }

            void statement(const StatementPtr& s)
            {
                if (not s)
                    return;

                switch (s->kind())
                {
                    case AstKind::FunctionStatement:
                        statement(std::static_pointer_cast<FunctionStatement>(s)->body);
                        break;

                    case AstKind::ClassStatement:
                    {
                        for (const auto& m : listOf(std::static_pointer_cast<ClassStatement>(s)->methods))
                            statement(m->body);

                        break;
                    }

                    case AstKind::BlockStatement:
                        list(std::static_pointer_cast<BlockStatement>(s)->statements);
                        break;

                    case AstKind::IfStatement:
                    {
                        auto i = std::static_pointer_cast<IfStatement>(s);
                        statement(i->thenBranch);
                        statement(i->elseBranch);
                        break;
                    }

                    case AstKind::WhileStatement:
                        statement(std::static_pointer_cast<WhileStatement>(s)->body);
                        break;

                    case AstKind::ForStatement:
                        statement(std::static_pointer_cast<ForStatement>(s)->body);
                        break;

                    case AstKind::ForInStatement:
                        statement(std::static_pointer_cast<ForInStatement>(s)->body);
                        break;

                    default:
                        break;
                }
            }
        };
    }

    bool SettledConditionsPass::runPass(VM* vm, std::queue<StatementPtr>& statements)
    {
        // The whole program: the script compiled (outermost) and every module it imports
        if (not vm or vm->astCompileDepth <= 1)
        {
            const ProgramView program = readProgram(vm, statements);

            programComplete = program.complete;
            metamethods = program.namesMetamethod;
        }

        // A read may run code
        if (not programComplete or metamethods)
            return false;

        Settler settler;
        settler.list(statements);
        return settler.changed;
    }
}
