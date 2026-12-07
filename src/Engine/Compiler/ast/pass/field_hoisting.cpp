#include "stdafx.h"

#include "field_hoisting.h"

#include "ast_analysis.h"
#include "loop_ownership.h"
#include "program_view.h"

#include "Compiler/vm.h"
#include "logger.h"

#include <algorithm>
#include <functional>
#include <map>
#include <memory>

namespace pg
{
    namespace
    {
        using namespace ast;

        const char* DOM = "FieldHoisting";

        // Whether one of the classes written ("*": any) is one of these (nullptr: any class)
        bool meets(const std::set<std::string>& written, const std::set<std::string>* classes)
        {
            return std::any_of(written.begin(), written.end(), [&](const std::string& c) { return c == "*" or not classes or classes->count(c) > 0; });
        }

        // The name a `x = ...`, `x++` or `--x` gives a value, "" for any other expression
        std::string assignedName(const ExprPtr& e)
        {
            switch (e->kind())
            {
                case AstKind::Assign: return std::static_pointer_cast<Assign>(e)->name.text;
                case AstKind::PreFixExpression: return std::static_pointer_cast<PreFixExpression>(e)->name.text;
                case AstKind::PostFixExpression: return std::static_pointer_cast<PostFixExpression>(e)->name.text;
                default: return "";
            }
        }

        // The number after a prefix of a hidden name (`@row12`), -1 for another name
        int numberAfter(const std::string& name, const std::string& prefix)
        {
            if (name.size() <= prefix.size() or name.compare(0, prefix.size(), prefix) != 0)
                return -1;

            const std::string digits = name.substr(prefix.size());

            if (not std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' and c <= '9'; }) or digits.size() > 9)
                return -1;

            return std::stoi(digits);
        }
    }

    namespace ast
    {
        bool constantKey(const ExprPtr& e, std::string& out)
        {
            const ExprPtr& key = unwrapParens(e);

            if (not key or key->kind() != AstKind::Atom)
                return false;

            const auto& value = std::static_pointer_cast<Atom>(key)->value;

            if (value.type != UnionType::STRING)
                return false;

            out = value.toString();
            return true;
        }

        std::set<std::string> assignedByFunctions(const StatementPtr& body)
        {
            std::set<std::string> out;

            auto assignedIn = [&out](const StatementPtr& s) {
                eachExpr(s, [&out](const ExprPtr& e) {
                    const std::string name = assignedName(e);

                    if (not name.empty())
                        out.insert(name);
                }, true);
            };

            eachStatement(body, [&](const StatementPtr& s) {
                if (s->kind() == AstKind::FunctionStatement)
                    assignedIn(std::static_pointer_cast<FunctionStatement>(s)->body);
                else if (s->kind() == AstKind::ClassStatement)
                {
                    for (const auto& m : listOf(std::static_pointer_cast<ClassStatement>(s)->methods))
                        assignedIn(m->body);
                }
            });

            eachExpr(body, [&](const ExprPtr& e) {
                if (e->kind() == AstKind::AnonymousFunction)
                    assignedIn(std::static_pointer_cast<AnonymousFunction>(e)->body);
            });

            return out;
        }

        bool RegionWrites::reachField(const std::set<std::string>* classes, const std::string& f) const
        {
            if (anything)
                return true;

            for (const auto& s : fields)
            {
                if (not s->targetClasses or (s->name.text == f and meets(*s->targetClasses, classes)))
                    return true;
            }

            for (const auto& s : indexes)
            {
                std::string key;

                if (not s->targetClasses or (meets(*s->targetClasses, classes) and (not constantKey(s->index, key) or key == f)))
                    return true;
            }

            for (const auto& c : calls)
            {
                if (not c->fieldWrites)
                    return true;

                for (const auto& w : *c->fieldWrites)
                {
                    if ((w.className == "*" or not classes or classes->count(w.className)) and (w.field == "*" or w.field == f))
                        return true;
                }
            }

            return false;
        }

        RegionWrites writesOf(const StatementPtr& region, bool inMethod)
        {
            RegionWrites w;

            eachStatement(region, [&w](const StatementPtr& s) {
                switch (s->kind())
                {
                    case AstKind::VariableStatement: ++w.declared[std::static_pointer_cast<VariableStatement>(s)->name.text]; break;
                    case AstKind::ForInStatement: ++w.declared[std::static_pointer_cast<ForInStatement>(s)->varName.text]; break;
                    case AstKind::FunctionStatement: ++w.declared[std::static_pointer_cast<FunctionStatement>(s)->name.text]; break;

                    // Code the analysis does not follow (a dprint may run a method), or a module
                    case AstKind::DPrintStatement:
                    case AstKind::ClassStatement:
                    case AstKind::ImportStatement:
                        w.anything = true;
                        break;

                    default: break;
                }
            });

            eachExpr(region, [&](const ExprPtr& e) {
                switch (e->kind())
                {
                    case AstKind::Set: w.fields.push_back(std::static_pointer_cast<Set>(e)); break;
                    case AstKind::IndexSet: w.indexes.push_back(std::static_pointer_cast<IndexSet>(e)); break;
                    case AstKind::CallExpression: w.calls.push_back(std::static_pointer_cast<CallExpression>(e)); break;
                    case AstKind::This: w.anything = w.anything or not inMethod; break;
                    default:
                    {
                        const std::string name = assignedName(e);

                        if (not name.empty())
                            w.assigned.insert(name);
                    }
                }
            });

            return w;
        }

        bool readsMarkedField(const StatementPtr& s, bool intoFunctions)
        {
            bool found = false;

            eachExpr(s, [&found](const ExprPtr& e) {
                found = found or (e->kind() == AstKind::Get and static_cast<const Get*>(e.get())->instanceClasses);
            }, intoFunctions, KeptFills::Walk);

            return found;
        }

        std::vector<int> nextHidden(const std::queue<StatementPtr>& statements, const std::vector<std::string>& prefixes)
        {
            std::vector<int> next(prefixes.size(), 0);

            for (const auto& s : listOf(statements))
            {
                eachExpr(s, [&](const ExprPtr& e) {
                    if (e->kind() != AstKind::Var)
                        return;

                    const std::string& name = static_cast<const Var*>(e.get())->name.text;

                    if (name.empty() or name[0] != '@')
                        return;

                    for (size_t p = 0; p < prefixes.size(); ++p)
                        next[p] = std::max(next[p], numberAfter(name, prefixes[p]) + 1);
                }, true);
            }

            return next;
        }
    }

    namespace
    {
        using namespace ast;

        // A field read the analysis marked: of an instance surely
        bool markedRead(const ExprPtr& e)
        {
            return e->kind() == AstKind::Get and std::static_pointer_cast<Get>(e)->instanceClasses;
        }

        // Whether a statement reads a field marked (not in the functions it defines)
        bool readsMarked(const StatementPtr& s)
        {
            bool found = false;

            eachExpr(s, [&found](const ExprPtr& e) { found = found or markedRead(e); });

            return found;
        }

        struct Fields : FunctionScope
        {
            std::set<std::string> closureAssigned;  // Assigned by a function the function defines
            std::set<std::string> globals;          // At top level: the script's own names, a function may change them
            bool inMethod = false;                  // `this` is followed only in a method
            bool marked = false;                    // A loop of the function reads a field marked: else nothing moves

            long dropped = 0;                       // Declarations no read was left of

            int rows = 0;                           // The hidden names' numbers, from those the program holds
            int fields = 0;
            const std::queue<StatementPtr>* script = nullptr;
            bool numbered = false;

            // The numbers, found when the first name is given: nothing is replaced before, the program is as it
            // came. The hidden names go on from those the other passes gave: a read of theirs is never one of mine
            void number()
            {
                if (numbered)
                    return;

                numbered = true;

                const std::vector<int> next = nextHidden(*script, {"@row", "@field"});
                rows = next[0];
                fields = next[1];
            }

            // Holds the same value all through a loop that leaves `mutated` alone
            bool steady(const std::string& name, const LoopFacts& facts) const
            {
                return not name.empty() and locals.count(name) and not globals.count(name) and not facts.mutated.count(name)
                    and not closureAssigned.count(name) and not ownership.readUnbound.count(name);
            }

            // A key that is never an integer: a constant string, or a local only ever given those
            bool neverAnInt(const ExprPtr& e) const
            {
                std::string text;

                if (constantKey(e, text))
                    return true;

                const std::string name = varName(unwrapParens(e));

                if (name.empty() or not locals.count(name) or globals.count(name) or ownership.readUnbound.count(name)
                    or ownership.rebound.count(name) or closureAssigned.count(name))
                    return false;

                auto keys = ownership.keysOfName.find(name);

                if (keys == ownership.keysOfName.end() or keys->second.empty())
                    return false;

                for (const auto& key : keys->second)
                {
                    auto writes = ownership.intWrites.find(key);

                    if (ownership.notInts.count(key) or key.find('#') == std::string::npos or writes == ownership.intWrites.end() or writes->second.empty())
                        return false;

                    for (const auto& value : writes->second)
                    {
                        if (not constantKey(value, text))
                            return false;
                    }
                }

                return true;
            }
        };

        // Whether a loop may write an entry of a list (an integer key of a table): a field write names a
        // string, an index write may be any key unless it is never an integer
        bool reachEntries(const RegionWrites& w, const Fields& ctx)
        {
            if (w.anything)
                return true;

            const std::set<std::string> tables{"{}"};

            for (const auto& s : w.indexes)
            {
                if (not ctx.neverAnInt(s->index) and (not s->targetClasses or meets(*s->targetClasses, &tables)))
                    return true;
            }

            for (const auto& c : w.calls)
            {
                if (not c->fieldWrites)
                    return true;

                for (const auto& f : *c->fieldWrites)
                {
                    if (f.className == "*" or f.className == "{}")
                        return true;
                }
            }

            return false;
        }

        using DeclarationFound = std::function<void(const std::shared_ptr<VariableStatement>&, const std::vector<StatementPtr>&, const std::shared_ptr<BlockStatement>&)>;

        // Each declaration of a body that runs with it (in its blocks and branches, not in the loops nor the
        // functions it holds), with the statements after it in its block (where its name is read) and the block
        void eachDeclaration(const StatementPtr& s, const DeclarationFound& found)
        {
            if (not s)
                return;

            if (s->kind() == AstKind::BlockStatement)
            {
                const auto block = std::static_pointer_cast<BlockStatement>(s);
                const std::vector<StatementPtr> statements = listOf(block->statements);

                for (size_t d = 0; d < statements.size(); ++d)
                {
                    if (statements[d] and statements[d]->kind() == AstKind::VariableStatement)
                        found(std::static_pointer_cast<VariableStatement>(statements[d]), std::vector<StatementPtr>(statements.begin() + d + 1, statements.end()), block);
                    else
                        eachDeclaration(statements[d], found);
                }
            }
            else if (s->kind() == AstKind::IfStatement)
            {
                auto i = std::static_pointer_cast<IfStatement>(s);
                eachDeclaration(i->thenBranch, found);
                eachDeclaration(i->elseBranch, found);
            }
        }

        const StatementPtr& bodyOf(const StatementPtr& loop)
        {
            switch (loop->kind())
            {
                case AstKind::WhileStatement: return std::static_pointer_cast<WhileStatement>(loop)->body;
                case AstKind::ForStatement: return std::static_pointer_cast<ForStatement>(loop)->body;
                default: return std::static_pointer_cast<ForInStatement>(loop)->body;
            }
        }

        bool isLoop(const StatementPtr& s)
        {
            return s and (s->kind() == AstKind::WhileStatement or s->kind() == AstKind::ForStatement or s->kind() == AstKind::ForInStatement);
        }

        // Whether a loop of a statement (not in the functions it defines) reads a field marked: else no loop
        // there moves anything
        bool loopReadsMarked(const StatementPtr& s)
        {
            bool found = false;

            eachStatement(s, [&found](const StatementPtr& st) { found = found or (isLoop(st) and readsMarked(st)); });

            return found;
        }

        // The field reads of a loop that hold for all of it, a hidden local each, and the rows they are read
        // through: the declarations to put right before it
        std::vector<StatementPtr> hoistLoop(const StatementPtr& loop, Fields& ctx)
        {
            if (not ctx.marked or (not ctx.inFunction and not ctx.scriptRead) or not readsMarked(loop))
                return {};

            const RegionWrites w = writesOf(loop, ctx.inMethod);

            if (w.anything)
                return {};

            LoopFacts facts;
            analyzeStmt(loop, facts);

            // A declaration of the loop the same all through it: its row to read before it, or the name it reads
            struct Base
            {
                ExprPtr row;
                std::string through;
            };

            // The reads of a field of a value
            struct Group
            {
                std::string base;
                std::shared_ptr<Get> first;
                std::vector<const Expression*> reads;
            };

            // Where a declaration of a base is: dropped when no read of it is left
            struct Declaration
            {
                std::shared_ptr<VariableStatement> statement;
                std::shared_ptr<BlockStatement> block;
                std::vector<StatementPtr> after;
            };

            std::map<std::string, Base> declared;
            std::map<std::string, Declaration> declarations;
            std::map<std::string, Group> groups;

            auto take = [&](const ExprPtr& e, const std::string& base) {
                auto g = std::static_pointer_cast<Get>(e);

                if (w.reachField(g->instanceClasses.get(), g->name.text))
                    return;

                Group& group = groups[base + "." + g->name.text];

                if (not group.first)
                {
                    group.base = base;
                    group.first = g;
                }

                group.reads.push_back(e.get());
            };

            // Of a local the loop leaves alone
            eachExpr(loop, [&](const ExprPtr& e) {
                if (not markedRead(e))
                    return;

                const std::string x = varName(std::static_pointer_cast<Get>(e)->object);

                if (ctx.steady(x, facts))
                    take(e, x);
            });

            // Of a declaration the loop makes from what it leaves alone. An entry written anywhere in the loop
            // and no row is the same all through it
            int entriesLeft = -1;

            eachDeclaration(bodyOf(loop), [&](const std::shared_ptr<VariableStatement>& v, const std::vector<StatementPtr>& after, const std::shared_ptr<BlockStatement>& block) {
                const std::string& name = v->name.text;
                auto count = w.declared.find(name);

                if (not v->expr or count == w.declared.end() or count->second != 1 or w.assigned.count(name) or ctx.closureAssigned.count(name))
                    return;

                Base base;
                const ExprPtr& e = unwrapParens(v->expr);

                if (e->kind() == AstKind::IndexGet)
                {
                    auto g = std::static_pointer_cast<IndexGet>(e);
                    const ExprPtr& index = unwrapParens(g->index);

                    const bool key = (index->kind() == AstKind::Atom and std::static_pointer_cast<Atom>(index)->value.type == UnionType::INT)
                        or ctx.steady(varName(index), facts);

                    // It cannot fail: an entry the list holds, or an integer read of a list
                    const bool safe = g->inRange or (ctx.ownershipHolds() and ctx.ownership.isInt(g->index) and ctx.isList(g->object));

                    if (not ctx.steady(varName(g->object), facts) or not key or not safe)
                        return;

                    if (entriesLeft < 0)
                        entriesLeft = reachEntries(w, ctx) ? 0 : 1;

                    if (entriesLeft == 0)
                        return;

                    base.row = e;
                }
                else if (ctx.steady(varName(e), facts))
                    base.through = varName(e);
                else
                    return;

                declared[name] = base;
                declarations[name] = {v, block, after};

                for (const auto& s : after)
                {
                    eachExpr(s, [&](const ExprPtr& r) {
                        if (markedRead(r) and varName(std::static_pointer_cast<Get>(r)->object) == name)
                            take(r, name);
                    });
                }
            });

            if (groups.empty())
                return {};

            ctx.number();

            // A hidden name each, as many as the slots allow (a row read through takes one too)
            std::map<std::string, std::string> hiddenFields;
            std::map<const Expression*, std::string> keyOfRead;
            std::set<std::string> rowsPlanned;
            int slots = ctx.slotsUsed;

            for (const auto& [key, group] : groups)
            {
                auto d = declared.find(group.base);
                const int row = d != declared.end() and d->second.row and not rowsPlanned.count(group.base) ? 1 : 0;

                if (slots + 1 + row > kMaxLocalSlots)
                    continue;

                slots += 1 + row;

                if (row)
                    rowsPlanned.insert(group.base);

                hiddenFields[key] = "@field" + std::to_string(ctx.fields++);

                for (auto r : group.reads)
                    keyOfRead[r] = key;
            }

            // A read Replace does not reach (a callee) stays: only those replaced are declared
            std::set<std::string> used;

            Replace replaceFields{hiddenFields, [&](const ExprPtr& e) -> std::string {
                auto it = keyOfRead.find(e.get());

                if (it == keyOfRead.end())
                    return "";

                used.insert(it->second);
                return it->second;
            }};

            replaceFields.stmt(loop);

            if (used.empty())
                return {};

            // The rows the fields used are read through
            std::map<std::string, std::string> hiddenRows;
            std::map<const Expression*, std::string> keyOfRow;
            std::vector<StatementPtr> before;

            for (const auto& key : used)
            {
                const Group& group = groups.at(key);
                auto d = declared.find(group.base);

                if (d == declared.end() or not d->second.row or hiddenRows.count(group.base))
                    continue;

                const std::string name = "@row" + std::to_string(ctx.rows++);

                hiddenRows[group.base] = name;
                keyOfRow[d->second.row.get()] = group.base;

                before.push_back(std::make_shared<VariableStatement>(Token(TokenType::EXPRESSION, name, lineOf(d->second.row), 0), d->second.row));
                ctx.locals.insert(name);
            }

            Replace replaceRows{hiddenRows, [&](const ExprPtr& e) -> std::string {
                auto it = keyOfRow.find(e.get());
                return it == keyOfRow.end() ? "" : it->second;
            }};

            replaceRows.stmt(loop);

            for (const auto& key : used)
            {
                const Group& group = groups.at(key);
                auto d = declared.find(group.base);

                std::string through = group.base;

                if (d != declared.end())
                    through = d->second.row ? hiddenRows.at(group.base) : d->second.through;

                const int line = lineOf(group.first);
                const std::string& name = hiddenFields.at(key);
                auto object = std::make_shared<Var>(Token(TokenType::EXPRESSION, through, line, 0));

                before.push_back(std::make_shared<VariableStatement>(Token(TokenType::EXPRESSION, name, line, 0), std::make_shared<Get>(object, group.first->name)));
                ctx.locals.insert(name);
            }

            // A declaration whose field reads all went, given a hidden local now (a row read before the loop, by
            // this pass or RowHoisting): dead when nothing after it in its block reads or assigns its name, a
            // function it defines included. It is declared once in the loop and no closure assigns it (else no
            // base), it converts nothing, and reading a local cannot fail: it goes
            std::set<std::string> bases;

            for (const auto& key : used)
                bases.insert(groups.at(key).base);

            for (const auto& name : bases)
            {
                auto d = declarations.find(name);

                if (d == declarations.end())
                    continue;

                const std::shared_ptr<VariableStatement>& v = d->second.statement;
                const std::string given = varName(unwrapParens(v->expr));

                if (v->type or v->isConstexpr or not v->keptFills.empty() or given.empty() or given[0] != '@')
                    continue;

                bool read = false;

                for (const auto& s : d->second.after)
                {
                    eachExpr(s, [&](const ExprPtr& e) {
                        read = read or varName(e) == name or assignedName(e) == name;
                    }, true, KeptFills::Walk);
                }

                if (read)
                    continue;

                std::vector<StatementPtr> statements = listOf(d->second.block->statements);
                statements.erase(std::remove(statements.begin(), statements.end(), StatementPtr(v)), statements.end());
                d->second.block->statements = queueOf(statements);

                ++ctx.dropped;
            }

            ctx.slotsUsed += static_cast<int>(before.size());
            ctx.hoisted += static_cast<long>(used.size());

            return before;
        }

        // The loop with what goes before it, in a block of their own
        StatementPtr withBefore(const std::vector<StatementPtr>& before, const StatementPtr& loop)
        {
            if (before.empty())
                return loop;

            std::queue<StatementPtr> block;

            for (const auto& s : before)
                block.push(s);

            block.push(loop);

            return std::make_shared<BlockStatement>(block);
        }

        // Whether all the statements of a block but one are hidden declarations: those a pass put before a loop
        bool onlyHiddenBut(const std::vector<StatementPtr>& statements, size_t but)
        {
            for (size_t k = 0; k < statements.size(); ++k)
            {
                if (k == but)
                    continue;

                if (not statements[k] or statements[k]->kind() != AstKind::VariableStatement)
                    return false;

                // '@' cannot start a source name: this is one of the passes' own
                if (std::static_pointer_cast<VariableStatement>(statements[k])->name.text[0] != '@')
                    return false;
            }

            return true;
        }

        StatementPtr transform(const StatementPtr& s, Fields& ctx);

        void transformFunction(const std::queue<ExprPtr>& parameters, StatementPtr& body, Fields& ctx, int extraSlots, bool method)
        {
            // Nothing moves where no read is marked, in the functions it defines either
            if (not readsMarkedField(body, true))
                return;

            const std::set<std::string> savedLocals = ctx.locals;
            const std::set<std::string> savedAssigned = ctx.closureAssigned;
            const std::set<std::string> savedGlobals = ctx.globals;
            Ownership savedOwnership = std::move(ctx.ownership);
            const bool savedIn = ctx.inFunction;
            const bool savedMethod = ctx.inMethod;
            const bool savedMarked = ctx.marked;
            const int savedSlots = ctx.slotsUsed;

            ctx.locals.clear();

            for (const auto& p : listOf(parameters))
                ctx.locals.insert(p->getName());

            declsOf(body, ctx.locals);

            ctx.globals.clear();
            ctx.inFunction = true;
            ctx.inMethod = method;
            ctx.marked = loopReadsMarked(body);
            ctx.slotsUsed = extraSlots + static_cast<int>(parameters.size()) + countLocalSlots(body);

            // Only what a function that may move something needs
            ctx.ownership = ctx.marked ? Ownership::ofFunction(parameters, body, *ctx.natives) : Ownership();
            ctx.closureAssigned = ctx.marked ? assignedByFunctions(body) : std::set<std::string>();

            body = transform(body, ctx);

            ctx.locals = savedLocals;
            ctx.closureAssigned = savedAssigned;
            ctx.globals = savedGlobals;
            ctx.ownership = std::move(savedOwnership);
            ctx.inFunction = savedIn;
            ctx.inMethod = savedMethod;
            ctx.marked = savedMarked;
            ctx.slotsUsed = savedSlots;
        }

        // Functions defined inside expressions have loops of their own
        template <typename Where>
        void transformFunctionsIn(const Where& where, Fields& ctx)
        {
            eachExpr(where, [&](const ExprPtr& e) {
                if (e->kind() == AstKind::AnonymousFunction)
                {
                    auto f = std::static_pointer_cast<AnonymousFunction>(e);
                    transformFunction(f->parameters, f->body, ctx, 0, false);
                }
            });
        }

        // A loop: what it reads once (the declarations for before it), then the loops inside, outermost first
        std::vector<StatementPtr> transformLoop(const StatementPtr& s, Fields& ctx)
        {
            std::vector<StatementPtr> before = hoistLoop(s, ctx);

            const AstKind type = s->kind();

            if (type == AstKind::WhileStatement)
            {
                auto w = std::static_pointer_cast<WhileStatement>(s);
                transformFunctionsIn(w->condition, ctx);
                w->body = transform(w->body, ctx);
            }
            else if (type == AstKind::ForStatement)
            {
                auto f = std::static_pointer_cast<ForStatement>(s);
                f->initializer = transform(f->initializer, ctx);
                transformFunctionsIn(f->condition, ctx);
                transformFunctionsIn(f->increment, ctx);
                f->body = transform(f->body, ctx);
            }
            else
            {
                auto f = std::static_pointer_cast<ForInStatement>(s);
                transformFunctionsIn(f->iterable, ctx);
                f->body = transform(f->body, ctx);
            }

            return before;
        }

        StatementPtr transform(const StatementPtr& s, Fields& ctx)
        {
            if (not s)
                return s;

            const AstKind type = s->kind();

            if (type == AstKind::BlockStatement)
            {
                auto b = std::static_pointer_cast<BlockStatement>(s);
                std::vector<StatementPtr> out = listOf(b->statements);

                for (size_t k = 0; k < out.size(); ++k)
                {
                    const StatementPtr st = out[k];

                    if (not isLoop(st))
                    {
                        out[k] = transform(st, ctx);
                        continue;
                    }

                    const std::vector<StatementPtr> before = transformLoop(st, ctx);

                    if (before.empty())
                        continue;

                    // Beside the hidden declarations another pass put before the loop, or in a block of their own
                    if (onlyHiddenBut(out, k))
                    {
                        out.insert(out.begin() + static_cast<long>(k), before.begin(), before.end());
                        k += before.size();
                    }
                    else
                        out[k] = withBefore(before, st);
                }

                b->statements = queueOf(out);
            }
            else if (type == AstKind::IfStatement)
            {
                auto i = std::static_pointer_cast<IfStatement>(s);
                transformFunctionsIn(i->condition, ctx);
                i->thenBranch = transform(i->thenBranch, ctx);
                i->elseBranch = transform(i->elseBranch, ctx);
            }
            else if (type == AstKind::FunctionStatement)
            {
                auto f = std::static_pointer_cast<FunctionStatement>(s);
                transformFunction(f->parameters, f->body, ctx, 0, false);
            }
            else if (type == AstKind::ClassStatement)
            {
                // (+1 for 'this')
                for (const auto& m : listOf(std::static_pointer_cast<ClassStatement>(s)->methods))
                    transformFunction(m->parameters, m->body, ctx, 1, true);
            }
            else if (isLoop(s))
                return withBefore(transformLoop(s, ctx), s);
            else
                transformFunctionsIn(s, ctx);

            return s;
        }
    }

    FieldHoistingPass::FieldHoistingPass(std::shared_ptr<const ProgramFacts> readBefore)
        : own(readBefore ? nullptr : std::make_shared<ProgramFacts>()), program(readBefore ? std::move(readBefore) : own)
    {
    }

    bool FieldHoistingPass::runPass(VM* vm, std::queue<StatementPtr>& statements)
    {
        hoisted = 0;
        dropped = 0;

        // The whole program: the script compiled (outermost) and every module it imports
        if (own)
            own->readFor(vm, statements);

        const analysis::NativeFacts natives(vm);
        listNatives = natives.listMethodNatives();

        // A module read as bytecode only could define `len` or `push`. A read may run code
        if (not program->complete or program->metamethods)
            return false;

        // Nothing moves where no read is marked
        const std::vector<StatementPtr> all = listOf(statements);

        if (std::none_of(all.begin(), all.end(), [](const StatementPtr& s) { return s and readsMarkedField(s, true); }))
        {
            LOG_INFO(DOM, "Hoisted 0 field reads");
            return false;
        }

        Fields ctx{{program->scriptNames, &natives}};

        ctx.script = &statements;

        // Hidden locals at top level are the script's, and so are the locals of its nested blocks (a
        // global's are not: a function could reach it)
        std::vector<StatementPtr> out;

        for (const auto& s : listOf(statements))
        {
            if (not s)
                continue;

            const AstKind type = s->kind();

            if (type == AstKind::VariableStatement)
                ctx.globals.insert(std::static_pointer_cast<VariableStatement>(s)->name.text);
            else if (type == AstKind::FunctionStatement)
                ctx.globals.insert(std::static_pointer_cast<FunctionStatement>(s)->name.text);
            else if (type == AstKind::ClassStatement)
                ctx.globals.insert(std::static_pointer_cast<ClassStatement>(s)->name.text);
            else
                declsOf(s, ctx.locals);

            ctx.slotsUsed += countLocalSlots(s);
            ctx.marked = ctx.marked or loopReadsMarked(s);
        }

        if (ctx.marked)
        {
            ctx.ownership = Ownership::ofScript(statements, ctx.locals, natives);

            // A function or a class of the top level sees the globals only, not the locals of the script's blocks
            for (const auto& s : listOf(statements))
            {
                if (s and s->kind() != AstKind::FunctionStatement and s->kind() != AstKind::ClassStatement)
                {
                    const std::set<std::string> assigned = assignedByFunctions(s);
                    ctx.closureAssigned.insert(assigned.begin(), assigned.end());
                }
            }
        }

        ctx.scriptRead = true;

        for (const auto& s : listOf(statements))
            out.push_back(transform(s, ctx));

        statements = queueOf(out);

        LOG_INFO(DOM, "Hoisted " << ctx.hoisted << " field reads");
        LOG_INFO(DOM, "Dropped " << ctx.dropped << " declarations no longer read");

        hoisted = ctx.hoisted;
        dropped = ctx.dropped;

        return hoisted > 0;
    }

    std::string FieldHoistingPass::factsAbout(const std::set<std::string>& names, std::vector<std::shared_ptr<const void>>&) const
    {
        return (program->metamethods ? "metamethods;" : "") + listNativeFacts(listNatives, names, program->scriptNames, program->complete);
    }
}
