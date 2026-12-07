#include "stdafx.h"

#include "field_reuse.h"

#include "ast_analysis.h"
#include "field_hoisting.h"
#include "loop_ownership.h"

#include "Compiler/vm.h"
#include "logger.h"

#include <algorithm>
#include <map>
#include <memory>

namespace pg
{
    namespace
    {
        using namespace ast;

        const char* DOM = "FieldReuse";

        struct Reuse : FunctionScope
        {
            std::set<std::string> closureAssigned;  // Assigned by a function the function defines
            std::set<std::string> inScope;          // The locals declared where the walk stands
            std::set<const Expression*> taken;      // Reads a pair of a block outside already holds
            std::set<std::string> definedGlobals;   // At top level: the globals a statement before defined, surely
            bool inMethod = false;                  // `this` is followed only in a method

            int fields = 0;                         // The hidden names' numbers, from those the program holds
            const std::queue<StatementPtr>* script = nullptr;
            bool numbered = false;

            // The numbers, found when the first name is given: nothing is replaced before, the program is as it
            // came. The hidden names go on from those the other passes gave: a read of theirs is never one of mine
            void number()
            {
                if (not numbered)
                    fields = nextHidden(*script, {"@field"})[0];

                numbered = true;
            }
            long reused = 0;
        };

        // The reads of a field of a local, from the first: the first evaluated by the statement at `at`
        struct Pair
        {
            std::string x;
            std::string f;
            size_t at = 0;
            std::shared_ptr<Get> first;
            std::vector<const Expression*> reads;
        };

        // Whether a statement may change what a pair reads: x given another value, or field f of what it holds
        // written. A write with no mark may write anything: into a component's proxy, its setter may send an event
        // handled at once, whose listeners write what they reach
        bool changes(const RegionWrites& w, const Pair& p)
        {
            if (w.anything or w.assigned.count(p.x) or w.declared.count(p.x))
                return true;

            return w.reachField(p.first->instanceClasses.get(), p.f);
        }

        // The field reads of a statement of the locals in sight, in the order they are met (each before what
        // it holds: the first evaluated first), not in the functions it defines. Not in what a call calls: a
        // method called is no read, and a hidden local does not go there
        std::vector<std::shared_ptr<Get>> readsOf(const StatementPtr& s, const Reuse& ctx)
        {
            std::vector<std::shared_ptr<Get>> out;
            std::set<const Expression*> callers;

            eachExpr(s, [&](const ExprPtr& e) {
                if (e->kind() == AstKind::CallExpression)
                    eachExpr(std::static_pointer_cast<CallExpression>(e)->caller, [&callers](const ExprPtr& c) { callers.insert(c.get()); });
                else if (e->kind() == AstKind::Get and not callers.count(e.get()) and not ctx.taken.count(e.get()))
                {
                    auto g = std::static_pointer_cast<Get>(e);
                    const std::string x = varName(g->object);

                    if (not x.empty() and ctx.inScope.count(x) and not ctx.closureAssigned.count(x))
                        out.push_back(g);
                }
            });

            return out;
        }

        // What a statement evaluates before anything else, nullptr for a statement that runs something first
        // (a for's initializer, say). Past the names that cannot fail: a local in sight, or a global the
        // script defined before (a function may run before any global is defined: there, none)
        ExprPtr firstOf(const StatementPtr& s, const Reuse& ctx)
        {
            const auto safeName = [&ctx](const std::string& name) { return ctx.inScope.count(name) > 0 or ctx.definedGlobals.count(name) > 0; };

            switch (s->kind())
            {
                case AstKind::VariableStatement: return firstOperand(std::static_pointer_cast<VariableStatement>(s)->expr, safeName);
                case AstKind::ExpressionStatement: return firstOperand(std::static_pointer_cast<ExpressionStatement>(s)->expr, safeName);
                case AstKind::ReturnStatement: return firstOperand(std::static_pointer_cast<ReturnStatement>(s)->value, safeName);
                case AstKind::IfStatement: return firstOperand(std::static_pointer_cast<IfStatement>(s)->condition, safeName);
                case AstKind::WhileStatement: return firstOperand(std::static_pointer_cast<WhileStatement>(s)->condition, safeName);
                default: return nullptr;
            }
        }

        void transform(const StatementPtr& s, Reuse& ctx);

        // A block statement by statement: the pairs it holds read once, then the blocks inside it
        void reuseBlock(const std::shared_ptr<BlockStatement>& b, Reuse& ctx)
        {
            std::vector<StatementPtr> out = listOf(b->statements);
            const std::set<std::string> savedScope = ctx.inScope;
            const std::set<const Expression*> savedTaken = ctx.taken;

            std::map<std::string, Pair> open;
            std::vector<Pair> done;

            auto close = [&](std::map<std::string, Pair>::iterator it) {
                if (it->second.reads.size() >= 2)
                    done.push_back(it->second);

                return open.erase(it);
            };

            // The blocks inside, then a local from here on: at top level a `var` is a global, and the walk takes
            // no top-level block
            auto pass = [&ctx](const StatementPtr& s) {
                transform(s, ctx);

                if (s->kind() == AstKind::VariableStatement)
                    ctx.inScope.insert(std::static_pointer_cast<VariableStatement>(s)->name.text);
                else if (s->kind() == AstKind::FunctionStatement)
                    ctx.inScope.insert(std::static_pointer_cast<FunctionStatement>(s)->name.text);
            };

            // Only a marked read opens a pair: with none in the block, only the functions it defines are seen to
            const bool marked = readsMarkedField(b, false);

            for (size_t k = 0; k < out.size(); ++k)
            {
                const StatementPtr& s = out[k];

                if (not s)
                    continue;

                if (not marked)
                {
                    pass(s);
                    continue;
                }

                const RegionWrites w = writesOf(s, ctx.inMethod);

                // What the statement may change is closed before it: its own reads may come after the write
                std::set<std::string> closed;

                for (auto it = open.begin(); it != open.end(); )
                {
                    if (changes(w, it->second))
                    {
                        closed.insert(it->first);
                        it = close(it);
                    }
                    else
                        ++it;
                }

                const ExprPtr first = firstOf(s, ctx);

                for (const auto& g : readsOf(s, ctx))
                {
                    const std::string x = varName(g->object);
                    const std::string key = x + "." + g->name.text;

                    if (closed.count(key))
                        continue;

                    auto it = open.find(key);

                    if (it == open.end())
                    {
                        Pair p{x, g->name.text, k, g, {}};

                        // Only of what the analysis proved an instance (of a class or a literal table): a
                        // component's proxy may give a new table each read, or run code on a write
                        if (g != first or not g->instanceClasses or changes(w, p))
                        {
                            closed.insert(key);
                            continue;
                        }

                        it = open.emplace(key, p).first;
                    }

                    it->second.reads.push_back(g.get());
                    ctx.taken.insert(g.get());
                }

                pass(s);
            }

            for (auto it = open.begin(); it != open.end(); )
                it = close(it);

            ctx.inScope = savedScope;
            ctx.taken = savedTaken;

            if (done.empty())
                return;

            ctx.number();

            // A hidden name each, as many as the slots allow, declared right before the statement of the first read
            std::map<std::string, std::string> hidden;
            std::map<const Expression*, std::string> nameOfRead;
            std::map<size_t, std::vector<StatementPtr>> before;

            for (const auto& p : done)
            {
                if (ctx.slotsUsed + 1 > kMaxLocalSlots)
                    break;

                ++ctx.slotsUsed;

                const std::string name = "@field" + std::to_string(ctx.fields++);
                hidden[name] = name;

                for (auto r : p.reads)
                    nameOfRead[r] = name;

                // The read itself: what stops the script says the same, on the same line
                before[p.at].push_back(std::make_shared<VariableStatement>(Token(TokenType::EXPRESSION, name, lineOf(p.first), 0), p.first));

                ++ctx.reused;
            }

            Replace replace{hidden, [&](const ExprPtr& e) -> std::string {
                auto it = nameOfRead.find(e.get());
                return it == nameOfRead.end() ? "" : it->second;
            }};

            for (const auto& s : out)
                replace.stmt(s);

            std::vector<StatementPtr> rewritten;

            for (size_t k = 0; k < out.size(); ++k)
            {
                auto it = before.find(k);

                if (it != before.end())
                    rewritten.insert(rewritten.end(), it->second.begin(), it->second.end());

                rewritten.push_back(out[k]);
            }

            b->statements = queueOf(rewritten);
        }

        void transformFunction(const std::queue<ExprPtr>& parameters, StatementPtr& body, Reuse& ctx, int extraSlots, bool method)
        {
            // Only a marked read is reused: none here, in the functions it defines either
            if (not readsMarkedField(body, true))
                return;

            const std::set<std::string> savedLocals = ctx.locals;
            const std::set<std::string> savedAssigned = ctx.closureAssigned;
            const std::set<std::string> savedScope = ctx.inScope;
            const std::set<const Expression*> savedTaken = ctx.taken;
            const std::set<std::string> savedGlobals = ctx.definedGlobals;
            const bool savedIn = ctx.inFunction;
            const bool savedMethod = ctx.inMethod;
            const int savedSlots = ctx.slotsUsed;

            ctx.locals.clear();
            ctx.inScope.clear();
            ctx.taken.clear();
            ctx.definedGlobals.clear();

            for (const auto& p : listOf(parameters))
            {
                ctx.locals.insert(p->getName());
                ctx.inScope.insert(p->getName());
            }

            declsOf(body, ctx.locals);

            ctx.closureAssigned = assignedByFunctions(body);
            ctx.inFunction = true;
            ctx.inMethod = method;
            ctx.slotsUsed = extraSlots + static_cast<int>(parameters.size()) + countLocalSlots(body);

            transform(body, ctx);

            ctx.locals = savedLocals;
            ctx.closureAssigned = savedAssigned;
            ctx.inScope = savedScope;
            ctx.taken = savedTaken;
            ctx.definedGlobals = savedGlobals;
            ctx.inFunction = savedIn;
            ctx.inMethod = savedMethod;
            ctx.slotsUsed = savedSlots;
        }

        // Functions defined inside expressions have blocks of their own
        template <typename Where>
        void transformFunctionsIn(const Where& where, Reuse& ctx)
        {
            eachExpr(where, [&](const ExprPtr& e) {
                if (e->kind() == AstKind::AnonymousFunction)
                {
                    auto f = std::static_pointer_cast<AnonymousFunction>(e);
                    transformFunction(f->parameters, f->body, ctx, 0, false);
                }
            });
        }

        // The blocks a statement holds, and the functions it defines
        void transform(const StatementPtr& s, Reuse& ctx)
        {
            if (not s)
                return;

            switch (s->kind())
            {
                case AstKind::BlockStatement:
                    reuseBlock(std::static_pointer_cast<BlockStatement>(s), ctx);
                    break;

                case AstKind::IfStatement:
                {
                    auto i = std::static_pointer_cast<IfStatement>(s);
                    transformFunctionsIn(i->condition, ctx);
                    transform(i->thenBranch, ctx);
                    transform(i->elseBranch, ctx);
                    break;
                }

                case AstKind::WhileStatement:
                {
                    auto w = std::static_pointer_cast<WhileStatement>(s);
                    transformFunctionsIn(w->condition, ctx);
                    transform(w->body, ctx);
                    break;
                }

                case AstKind::ForStatement:
                {
                    // Its variable is a local of the loop alone
                    const std::set<std::string> savedScope = ctx.inScope;

                    auto f = std::static_pointer_cast<ForStatement>(s);
                    transform(f->initializer, ctx);

                    if (f->initializer and f->initializer->kind() == AstKind::VariableStatement)
                        ctx.inScope.insert(std::static_pointer_cast<VariableStatement>(f->initializer)->name.text);

                    transformFunctionsIn(f->condition, ctx);
                    transformFunctionsIn(f->increment, ctx);
                    transform(f->body, ctx);

                    ctx.inScope = savedScope;
                    break;
                }

                case AstKind::ForInStatement:
                {
                    const std::set<std::string> savedScope = ctx.inScope;

                    auto f = std::static_pointer_cast<ForInStatement>(s);
                    transformFunctionsIn(f->iterable, ctx);
                    ctx.inScope.insert(f->varName.text);
                    transform(f->body, ctx);

                    ctx.inScope = savedScope;
                    break;
                }

                case AstKind::FunctionStatement:
                {
                    auto f = std::static_pointer_cast<FunctionStatement>(s);
                    transformFunction(f->parameters, f->body, ctx, 0, false);
                    break;
                }

                case AstKind::ClassStatement:
                {
                    // (+1 for 'this')
                    for (const auto& m : listOf(std::static_pointer_cast<ClassStatement>(s)->methods))
                        transformFunction(m->parameters, m->body, ctx, 1, true);

                    break;
                }

                default:
                    transformFunctionsIn(s, ctx);
            }
        }
    }

    FieldReusePass::FieldReusePass(std::shared_ptr<const ProgramFacts> readBefore)
        : own(readBefore ? nullptr : std::make_shared<ProgramFacts>()), program(readBefore ? std::move(readBefore) : own)
    {
    }

    bool FieldReusePass::runPass(VM* vm, std::queue<StatementPtr>& statements)
    {
        reused = 0;

        // The whole program: the script compiled (outermost) and every module it imports
        if (own)
            own->readFor(vm, statements);

        // A module read as bytecode only could define a native's name. A read may run code
        if (not program->complete or program->metamethods)
            return false;

        // Only a marked read is reused
        const std::vector<StatementPtr> all = listOf(statements);

        if (std::none_of(all.begin(), all.end(), [](const StatementPtr& s) { return s and readsMarkedField(s, true); }))
        {
            LOG_INFO(DOM, "Reused 0 field reads");
            return false;
        }

        const analysis::NativeFacts natives(vm);

        Reuse ctx{{program->scriptNames, &natives}};

        ctx.script = &statements;

        // The locals of the script's nested blocks are its own, its top-level names globals (a function could
        // change them). A function or a class of the top level sees the globals only
        for (const auto& s : listOf(statements))
        {
            if (not s)
                continue;

            const AstKind type = s->kind();

            if (type != AstKind::VariableStatement and type != AstKind::FunctionStatement and type != AstKind::ClassStatement)
                declsOf(s, ctx.locals);

            if (type != AstKind::FunctionStatement and type != AstKind::ClassStatement)
            {
                const std::set<std::string> assigned = assignedByFunctions(s);
                ctx.closureAssigned.insert(assigned.begin(), assigned.end());
            }

            ctx.slotsUsed += countLocalSlots(s);
        }

        ctx.scriptRead = true;

        for (const auto& s : listOf(statements))
        {
            transform(s, ctx);

            if (not s)
                continue;

            // Defined from here on: the statements after it run after it
            if (s->kind() == AstKind::VariableStatement)
                ctx.definedGlobals.insert(std::static_pointer_cast<VariableStatement>(s)->name.text);
            else if (s->kind() == AstKind::FunctionStatement)
                ctx.definedGlobals.insert(std::static_pointer_cast<FunctionStatement>(s)->name.text);
            else if (s->kind() == AstKind::ClassStatement)
                ctx.definedGlobals.insert(std::static_pointer_cast<ClassStatement>(s)->name.text);
        }

        LOG_INFO(DOM, "Reused " << ctx.reused << " field reads");

        reused = ctx.reused;

        return reused > 0;
    }

    std::string FieldReusePass::factsAbout(const std::set<std::string>& names, std::vector<std::shared_ptr<const void>>&) const
    {
        return (program->metamethods ? "metamethods;" : "") + listNativeFacts({}, names, program->scriptNames, program->complete);
    }
}
