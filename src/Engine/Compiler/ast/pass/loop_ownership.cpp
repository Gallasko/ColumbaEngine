#include "stdafx.h"

#include "loop_ownership.h"
#include "ast_analysis.h"

#include <algorithm>

namespace pg
{
    namespace ast
    {
        // The t of `t` or `t[i][j]`, or ""
        std::string rootOf(const ExprPtr& e)
        {
            if (e and e->kind() == AstKind::IndexGet)
                return rootOf(std::static_pointer_cast<IndexGet>(e)->object);

            return varName(e);
        }

        // A name or a chain of indexing by names and numbers, as text; "" for anything else
        std::string indexOf(const ExprPtr& e)
        {
            if (e and e->kind() == AstKind::Atom)
            {
                const auto& value = std::static_pointer_cast<Atom>(e)->value;

                return value.isNumber() ? value.toString() : "";
            }

            return varName(e);
        }

        std::string pathOf(const ExprPtr& e)
        {
            if (not e or e->kind() != AstKind::IndexGet)
                return varName(e);

            auto g = std::static_pointer_cast<IndexGet>(e);
            const std::string object = pathOf(g->object);

            if (object.empty())
                return "";

            const std::string index = indexOf(g->index);

            return index.empty() ? "" : object + "[" + index + "]";
        }

        // The names of a path
        void namesOf(const ExprPtr& e, std::set<std::string>& out)
        {
            if (e and e->kind() == AstKind::IndexGet)
            {
                auto g = std::static_pointer_cast<IndexGet>(e);
                namesOf(g->object, out);
                namesOf(g->index, out);
            }
            else if (e and e->kind() == AstKind::Var)
                out.insert(varName(e));
        }

        // Whether nothing but what the expression makes can reach its value: no table, or a new one
        // holding only such values. An operator makes a number or a string: lists do not add
        bool fresh(const ExprPtr& e)
        {
            if (not e)
                return false;

            const AstKind type = e->kind();

            if (type == AstKind::Atom or type == AstKind::NoneAtom or type == AstKind::UnaryExpression or type == AstKind::BinaryExpression)
                return true;

            if (type == AstKind::CompoundAtom)
                return fresh(std::static_pointer_cast<CompoundAtom>(e)->expr);

            if (type != AstKind::List)
                return false;

            for (const auto& entry : listOf(std::static_pointer_cast<List>(e)->entries))
            {
                if (not fresh(entry.value))
                    return false;
            }

            return true;
        }

        // The names a function body declares
        void declsOf(const StatementPtr& s, std::set<std::string>& out)
        {
            if (not s)
                return;

            const AstKind type = s->kind();

            if (type == AstKind::VariableStatement)
                out.insert(std::static_pointer_cast<VariableStatement>(s)->name.text);
            else if (type == AstKind::FunctionStatement)
                out.insert(std::static_pointer_cast<FunctionStatement>(s)->name.text);
            else if (type == AstKind::ClassStatement)
                out.insert(std::static_pointer_cast<ClassStatement>(s)->name.text);
            else if (type == AstKind::BlockStatement)
            {
                for (const auto& b : listOf(std::static_pointer_cast<BlockStatement>(s)->statements))
                    declsOf(b, out);
            }
            else if (type == AstKind::IfStatement)
            {
                auto i = std::static_pointer_cast<IfStatement>(s);
                declsOf(i->thenBranch, out);
                declsOf(i->elseBranch, out);
            }
            else if (type == AstKind::WhileStatement)
                declsOf(std::static_pointer_cast<WhileStatement>(s)->body, out);
            else if (type == AstKind::ForStatement)
            {
                auto f = std::static_pointer_cast<ForStatement>(s);
                declsOf(f->initializer, out);
                declsOf(f->body, out);
            }
            else if (type == AstKind::ForInStatement)
            {
                auto f = std::static_pointer_cast<ForInStatement>(s);
                out.insert(f->varName.text);
                declsOf(f->body, out);
            }
        }

        std::string listNativeFacts(const std::set<std::string>& listNatives, const std::set<std::string>& names, const std::set<std::string>& scriptNames, bool programComplete)
        {
            std::string facts = programComplete ? "complete;" : "incomplete;";

            for (const auto& native : listNatives)
            {
                if (scriptNames.count(native))
                    facts += native + ";";
            }

            for (const auto& name : names)
            {
                if (scriptNames.count(name))
                    facts += name + ";";
            }

            return facts;
        }

        namespace
        {
            // No table, whatever the program defines: a value and what operators make of values
            bool plainValue(const ExprPtr& e)
            {
                if (not e)
                    return false;

                const AstKind type = e->kind();

                if (type == AstKind::CompoundAtom)
                    return plainValue(std::static_pointer_cast<CompoundAtom>(e)->expr);

                return type == AstKind::Atom or type == AstKind::NoneAtom or type == AstKind::UnaryExpression or type == AstKind::BinaryExpression;
            }
        }

        void Ownership::gave(const std::string& list, const ExprPtr& value)
        {
            if (value and value->kind() == AstKind::Var)
                givenNames[list].insert(varName(value));
            else if (not fresh(value))
                given.insert(list);
        }

        bool Ownership::givenOnlyPlain(const std::string& name) const
        {
            auto it = givenNames.find(name);

            if (it == givenNames.end())
                return true;

            return std::all_of(it->second.begin(), it->second.end(), [&](const std::string& local) {
                return declared.count(local) and written.count(local) and not notPlain.count(local);
            });
        }

        void Ownership::wrote(const std::string& name, const std::string& key, const ExprPtr& value)
        {
            if (value and value->kind() == AstKind::List)
            {
                auto l = std::static_pointer_cast<List>(value);

                if (l->braceForm or l->hasExplicitKeys)
                    tableLiterals.insert(name);
            }

            if (value and not noTable(value))
                maybeTables.insert(name);
            else
                noTables.insert(name);

            if (not plainValue(value))
                notPlain.insert(name);

            if (value)
            {
                written.insert(name);
                intWrites[key].push_back(value);
            }
            else
                notInts.insert(key);
        }

        std::string Ownership::newKey(const std::string& name)
        {
            const std::string key = name + "#" + std::to_string(++keyCount[name]);
            keysOfName[name].insert(key);
            return key;
        }

        std::string Ownership::bound(const std::string& name) const
        {
            for (auto scope = scopes.rbegin(); scope != scopes.rend(); ++scope)
            {
                auto it = scope->find(name);

                if (it != scope->end())
                    return it->second;
            }

            return name;
        }

        void Ownership::read(const ExprPtr& var)
        {
            const std::string name = varName(var);
            const std::string key = bound(name);

            if (key == name)
                readUnbound.insert(name);

            auto [it, first] = keyOf.emplace(var, key);

            if (not first and it->second != key)
                keyMixed.insert(var);
        }

        bool Ownership::noTable(const ExprPtr& e)
        {
            const AstKind type = e->kind();

            if (type == AstKind::Atom or type == AstKind::NoneAtom or type == AstKind::UnaryExpression or type == AstKind::BinaryExpression)
                return true;

            if (type == AstKind::CompoundAtom)
                return noTable(std::static_pointer_cast<CompoundAtom>(e)->expr);

            if (type != AstKind::CallExpression)
                return false;

            const std::string callee = varName(std::static_pointer_cast<CallExpression>(e)->caller);

            if (not natives->noTable(callee))
                return false;

            nativesTrusted.insert(callee);

            return true;
        }

        bool Ownership::isInt(const ExprPtr& e) const
        {
            if (not e)
                return false;

            const AstKind type = e->kind();

            if (type == AstKind::Atom)
                return std::static_pointer_cast<Atom>(e)->value.type == UnionType::INT;

            if (type == AstKind::Var)
            {
                // By the declaration it reads; a node not read here, or read at two places, by them all
                auto it = keyOf.find(e);

                if (it != keyOf.end() and not keyMixed.count(e))
                    return ints.count(it->second) > 0;

                const std::string name = varName(e);
                auto keys = keysOfName.find(name);

                return not readUnbound.count(name) and keys != keysOfName.end() and
                    std::all_of(keys->second.begin(), keys->second.end(), [&](const std::string& key) { return ints.count(key) > 0; });
            }

            if (type == AstKind::CompoundAtom)
                return isInt(std::static_pointer_cast<CompoundAtom>(e)->expr);

            if (type == AstKind::UnaryExpression)
            {
                auto u = std::static_pointer_cast<UnaryExpression>(e);
                return u->op.text == "-" and isInt(u->expr);
            }

            if (type == AstKind::BinaryExpression)
            {
                auto b = std::static_pointer_cast<BinaryExpression>(e);
                const std::string& op = b->op.text;

                // A division may have no answer, and `+` of what this does not know may be a string
                return (op == "+" or op == "-" or op == "*") and isInt(b->leftExpr) and isInt(b->rightExpr);
            }

            return false;
        }

        void Ownership::settleInts()
        {
            ints.clear();

            for (const auto& [key, writes] : intWrites)
            {
                // (a bare name is a global: anything may give it anything)
                if (not notInts.count(key) and key.find('#') != std::string::npos)
                    ints.insert(key);
            }

            // Each only falls once: what is left is what is an integer whatever the order
            for (bool lost = true; lost; )
            {
                lost = false;

                for (auto it = ints.begin(); it != ints.end(); )
                {
                    const auto& writes = intWrites.at(*it);

                    if (std::all_of(writes.begin(), writes.end(), [&](const ExprPtr& e) { return isInt(e); }))
                        ++it;
                    else
                    {
                        it = ints.erase(it);
                        lost = true;
                    }
                }
            }
        }

        bool Ownership::rowsStay(const std::string& name, std::set<std::string>& seen) const
        {
            if (not seen.insert(name).second)
                return true;

            for (const auto& [holder, lists] : rowOf)
            {
                if (not lists.count(name))
                    continue;

                if (escaped.count(holder) or given.count(holder) or rowsRead.count(holder) or not rowsStay(holder, seen))
                    return false;
            }

            return true;
        }

        std::set<std::string> Ownership::listsBehind(const std::string& name) const
        {
            std::set<std::string> out = {name};
            std::vector<std::string> left = {name};

            while (not left.empty())
            {
                const std::string at = left.back();
                left.pop_back();

                auto it = rowOf.find(at);

                if (it == rowOf.end())
                    continue;

                for (const auto& list : it->second)
                {
                    if (out.insert(list).second)
                        left.push_back(list);
                }
            }

            return out;
        }

        bool Ownership::rowOfOwned(const std::string& name) const
        {
            const std::set<std::string> lists = listsBehind(name);

            for (const auto& list : lists)
            {
                if (list == name and not rowOf.count(name))
                    return false;

                // Every holder on the way is a row, and every list at the end owned down to the last row
                if (rowOf.count(list) ? notRows.count(list) > 0 : not ownedDeep(list))
                    return false;
            }

            return true;
        }

        Ownership Ownership::ofFunction(const std::queue<ExprPtr>& parameters, const StatementPtr& body, const analysis::NativeFacts& natives)
        {
            Ownership o;
            o.natives = &natives;
            o.scopes.emplace_back();

            for (const auto& p : listOf(parameters))
            {
                o.otherWrites.insert(p->getName());
                o.maybeTables.insert(p->getName());
                o.notRows.insert(p->getName());
                o.notPlain.insert(p->getName());
                ++o.declared[p->getName()];

                const std::string key = o.newKey(p->getName());
                o.notInts.insert(key);
                o.bind(p->getName(), key);
            }

            ownStmt(body, o, false);
            o.scopes.clear();
            o.natives = nullptr;

            o.settleInts();

            return o;
        }

        Ownership Ownership::ofScript(const std::queue<StatementPtr>& statements, const std::set<std::string>& locals, const analysis::NativeFacts& natives)
        {
            Ownership o;
            o.natives = &natives;
            o.scopes.emplace_back();

            for (const auto& s : listOf(statements))
                ownStmt(s, o, false);

            o.scopes.clear();
            o.natives = nullptr;

            // A global is any function's, an imported module's too: none of its lists is the script's
            for (const auto& [name, count] : o.listDecls)
            {
                if (not locals.count(name))
                    o.escaped.insert(name);
            }

            o.settleInts();

            // ...and any function may give it a value of another kind
            for (auto it = o.ints.begin(); it != o.ints.end(); )
                it = locals.count(it->substr(0, it->find('#'))) ? std::next(it) : o.ints.erase(it);

            return o;
        }

        void ownExpr(const ExprPtr& e, Ownership& o, bool nested);
        void ownFunctionBody(const std::queue<ExprPtr>& parameters, const StatementPtr& body, Ownership& o);

        // Read where a list stays: the object of an index, a field, a measure or a list native
        void ownObject(const ExprPtr& x, Ownership& o, bool nested)
        {
            if (nested)
                ownExpr(x, o, nested);
            else if (x->kind() == AstKind::IndexGet)
            {
                auto g = std::static_pointer_cast<IndexGet>(x);
                ownObject(g->object, o, nested);
                ownExpr(g->index, o, nested);
            }
            else if (x->kind() != AstKind::Var)
                ownExpr(x, o, nested);
        }

        void ownCall(const std::shared_ptr<CallExpression>& c, Ownership& o, bool nested, bool kept);

        // A call of a list native that gives back its first argument (push, insert), or null
        std::shared_ptr<CallExpression> givesFirst(const ExprPtr& value, const Ownership& o)
        {
            if (not value or value->kind() != AstKind::CallExpression)
                return nullptr;

            auto c = std::static_pointer_cast<CallExpression>(value);
            const std::string callee = varName(c->caller);

            if (c->args.empty() or not o.natives->listMethodNatives().count(callee) or not o.natives->returnsFirst(callee))
                return nullptr;

            return c;
        }

        // The t of a local given `t[i]`, or `push(t[i], v)` which gives the row back: the row stays t's
        // as long as the local keeps it; "" for anything else, and in a function defined here, which is
        // called who knows when
        std::string rowRoot(const ExprPtr& value, bool nested, const Ownership& o)
        {
            if (nested or not value)
                return "";

            if (value->kind() == AstKind::IndexGet)
                return rootOf(value);

            auto c = givesFirst(value, o);
            return c and c->args.front()->kind() == AstKind::IndexGet ? rootOf(c->args.front()) : "";
        }

        // A local is given a value: it holds a row, or what `ownExpr` says of it
        void ownGiven(const std::string& name, const std::string& key, const ExprPtr& value, Ownership& o, bool nested)
        {
            const std::string row = rowRoot(value, nested, o);

            if (row.empty())
            {
                if (not fresh(value))
                    o.given.insert(name);

                o.notRows.insert(name);
            }
            else
                o.rowOf[name].insert(row);

            if (nested)
                o.notInts.insert(key);

            o.wrote(name, key, value);

            if (row.empty())
                ownExpr(value, o, nested);
            else if (auto c = givesFirst(value, o))
                ownCall(c, o, nested, false);   // The local holds the row it gave back, as `var row = t[i]`
            else
                ownObject(value, o, nested);
        }

        // `nested`: inside a function the function defines, where every name read is captured
        void ownExpr(const ExprPtr& e, Ownership& o, bool nested)
        {
            if (not e)
                return;

            const AstKind type = e->kind();

            if (type == AstKind::Var)
            {
                o.escaped.insert(varName(e));
                o.read(e);
                return;
            }

            // A row an operator reads stays, as a number or a string comes out
            auto operand = [&](const ExprPtr& x) {
                if (x->kind() == AstKind::IndexGet)
                    ownObject(x, o, nested);
                else
                    ownExpr(x, o, nested);
            };

            if (type == AstKind::CallExpression)
                ownCall(std::static_pointer_cast<CallExpression>(e), o, nested, true);
            else if (type == AstKind::IndexGet)
            {
                auto g = std::static_pointer_cast<IndexGet>(e);
                o.rowsRead.insert(rootOf(e));
                ownObject(g->object, o, nested);
                ownExpr(g->index, o, nested);
            }
            else if (type == AstKind::IndexSet)
            {
                auto g = std::static_pointer_cast<IndexSet>(e);
                ownObject(g->object, o, nested);
                ownExpr(g->index, o, nested);
                ownExpr(g->value, o, nested);

                o.gave(rootOf(g->object), g->value);
            }
            else if (type == AstKind::Get)
            {
                auto g = std::static_pointer_cast<Get>(e);
                o.rowsRead.insert(rootOf(g->object));
                ownObject(g->object, o, nested);
            }
            else if (type == AstKind::Set)
            {
                auto g = std::static_pointer_cast<Set>(e);
                ownObject(g->object, o, nested);
                ownExpr(g->value, o, nested);

                o.gave(rootOf(g->object), g->value);
            }
            else if (type == AstKind::BinaryExpression)
            {
                auto b = std::static_pointer_cast<BinaryExpression>(e);

                // Compared, not kept
                if (b->op.text == "==" or b->op.text == "!=")
                {
                    ownObject(b->leftExpr, o, nested);
                    ownObject(b->rightExpr, o, nested);
                }
                else
                {
                    operand(b->leftExpr);
                    operand(b->rightExpr);
                }
            }
            else if (type == AstKind::LogicExpression)
            {
                auto l = std::static_pointer_cast<LogicExpression>(e);
                ownExpr(l->leftExpr, o, nested);
                ownExpr(l->rightExpr, o, nested);
            }
            else if (type == AstKind::UnaryExpression)
                ownExpr(std::static_pointer_cast<UnaryExpression>(e)->expr, o, nested);
            else if (type == AstKind::CompoundAtom)
                ownExpr(std::static_pointer_cast<CompoundAtom>(e)->expr, o, nested);
            else if (type == AstKind::Assign)
            {
                auto a = std::static_pointer_cast<Assign>(e);

                if (nested or not a->expr or a->expr->kind() != AstKind::List)
                    o.otherWrites.insert(a->name.text);

                o.rebound.insert(a->name.text);

                ownGiven(a->name.text, o.bound(a->name.text), a->expr, o, nested);
            }
            else if (type == AstKind::PreFixExpression or type == AstKind::PostFixExpression)
            {
                const std::string name = type == AstKind::PreFixExpression ? std::static_pointer_cast<PreFixExpression>(e)->name.text
                                                                           : std::static_pointer_cast<PostFixExpression>(e)->name.text;

                o.otherWrites.insert(name);
                o.rebound.insert(name);

                if (nested)
                    o.notInts.insert(o.bound(name));
            }
            else if (type == AstKind::List)
            {
                auto l = std::static_pointer_cast<List>(e);

                ownExpr(l->self, o, nested);

                for (const auto& entry : listOf(l->entries))
                {
                    if (not entry.explicitKey)
                        ownExpr(entry.key, o, nested);

                    ownExpr(entry.value, o, nested);
                }
            }
            else if (type == AstKind::AnonymousFunction)
            {
                auto f = std::static_pointer_cast<AnonymousFunction>(e);
                ownFunctionBody(f->parameters, f->body, o);
            }
        }

        // `kept`: the call's value is used. A list native that gives back its first argument (push,
        // insert) then hands that list on, as naming it would
        void ownCall(const std::shared_ptr<CallExpression>& c, Ownership& o, bool nested, bool kept)
        {
            const std::string callee = varName(c->caller);
            auto args = listOf(c->args);

            if (callee.empty())
                ownExpr(c->caller, o, nested);

            const bool listNative = o.natives->listMethodNatives().count(callee) > 0;
            const bool handsOn = kept and listNative and o.natives->returnsFirst(callee);

            for (size_t i = 0; i < args.size(); ++i)
            {
                if (i == 0 and listNative and not handsOn)
                    ownObject(args[i], o, nested);
                else
                    ownExpr(args[i], o, nested);
            }

            if (listNative and o.natives->listWriter(callee) and not args.empty())
            {
                // What comes off a list is a row read, what goes in is given
                const std::optional<size_t> stored = o.natives->storedFrom(callee);

                if (o.natives->returnsEntry(callee))
                    o.rowsRead.insert(rootOf(args[0]));
                else if (not stored or *stored >= args.size())
                    o.given.insert(rootOf(args[0]));
                else
                    o.gave(rootOf(args[0]), args[*stored]);
            }
        }

        // An expression whose value is dropped: `push(xs, v)` as a statement leaves xs where it is
        void ownDropped(const ExprPtr& e, Ownership& o, bool nested)
        {
            if (e and e->kind() == AstKind::CallExpression)
                ownCall(std::static_pointer_cast<CallExpression>(e), o, nested, false);
            else
                ownExpr(e, o, nested);
        }

        // A function or a class named where it stands: no integer
        void ownDefined(const std::string& name, Ownership& o)
        {
            const std::string key = o.newKey(name);
            o.notInts.insert(key);
            o.bind(name, key);
        }

        // A function defined here: its parameters are its own, every name it reads from here is captured
        void ownFunctionBody(const std::queue<ExprPtr>& parameters, const StatementPtr& body, Ownership& o)
        {
            o.scopes.emplace_back();

            for (const auto& p : listOf(parameters))
                ownDefined(p->getName(), o);

            ownStmt(body, o, true);
            o.scopes.pop_back();
        }

        void ownStmt(const StatementPtr& s, Ownership& o, bool nested)
        {
            if (not s)
                return;

            const AstKind type = s->kind();

            if (type == AstKind::ExpressionStatement)
                ownDropped(std::static_pointer_cast<ExpressionStatement>(s)->expr, o, nested);
            else if (type == AstKind::VariableStatement)
            {
                auto v = std::static_pointer_cast<VariableStatement>(s);

                if (not nested and v->expr and v->expr->kind() == AstKind::List)
                    ++o.listDecls[v->name.text];
                else
                    o.otherWrites.insert(v->name.text);

                ++o.declared[v->name.text];

                // Its value reads what stands before it
                const std::string key = o.newKey(v->name.text);
                ownGiven(v->name.text, key, v->expr, o, nested);
                o.bind(v->name.text, key);
            }
            else if (type == AstKind::ReturnStatement)
            {
                auto r = std::static_pointer_cast<ReturnStatement>(s);

                // Returned: it leaves, but the function ends with it
                if (nested or not r->value or (r->value->kind() != AstKind::Var and r->value->kind() != AstKind::IndexGet))
                    ownExpr(r->value, o, nested);
                else if (r->value->kind() == AstKind::IndexGet)
                    ownObject(r->value, o, nested);
            }
            else if (type == AstKind::DPrintStatement)
                ownExpr(std::static_pointer_cast<DPrintStatement>(s)->expr, o, nested);
            else if (type == AstKind::BlockStatement)
            {
                o.scopes.emplace_back();

                for (const auto& b : listOf(std::static_pointer_cast<BlockStatement>(s)->statements))
                    ownStmt(b, o, nested);

                o.scopes.pop_back();
            }
            else if (type == AstKind::IfStatement)
            {
                auto i = std::static_pointer_cast<IfStatement>(s);
                ownExpr(i->condition, o, nested);
                ownStmt(i->thenBranch, o, nested);
                ownStmt(i->elseBranch, o, nested);
            }
            else if (type == AstKind::WhileStatement)
            {
                auto w = std::static_pointer_cast<WhileStatement>(s);
                ownExpr(w->condition, o, nested);
                ownStmt(w->body, o, nested);
            }
            else if (type == AstKind::ForStatement)
            {
                auto f = std::static_pointer_cast<ForStatement>(s);
                o.scopes.emplace_back();
                ownStmt(f->initializer, o, nested);
                ownExpr(f->condition, o, nested);
                ownDropped(f->increment, o, nested);
                ownStmt(f->body, o, nested);
                o.scopes.pop_back();
            }
            else if (type == AstKind::ForInStatement)
            {
                auto f = std::static_pointer_cast<ForInStatement>(s);
                o.otherWrites.insert(f->varName.text);
                o.maybeTables.insert(f->varName.text);
                o.rebound.insert(f->varName.text);
                o.notPlain.insert(f->varName.text);

                // Iterated, not kept: only its rows are, and the loop's variable holds them
                if (nested or f->iterable->kind() != AstKind::Var)
                {
                    ownExpr(f->iterable, o, nested);
                    o.notRows.insert(f->varName.text);
                }
                else
                    o.rowOf[f->varName.text].insert(varName(f->iterable));

                o.scopes.emplace_back();
                const std::string key = o.newKey(f->varName.text);
                o.notInts.insert(key);
                o.bind(f->varName.text, key);
                ownStmt(f->body, o, nested);
                o.scopes.pop_back();
            }
            else if (type == AstKind::FunctionStatement)
            {
                auto f = std::static_pointer_cast<FunctionStatement>(s);
                o.otherWrites.insert(f->name.text);
                o.maybeTables.insert(f->name.text);
                ownDefined(f->name.text, o);
                ownFunctionBody(f->parameters, f->body, o);
            }
            else if (type == AstKind::ClassStatement)
            {
                auto c = std::static_pointer_cast<ClassStatement>(s);
                o.otherWrites.insert(c->name.text);
                o.maybeTables.insert(c->name.text);
                ownDefined(c->name.text, o);

                for (const auto& m : listOf(c->methods))
                    ownFunctionBody(m->parameters, m->body, o);
            }
        }

        bool RegionCheck::mayWrite(const ExprPtr& list) const
        {
            const std::string root = rootOf(list);

            if (root.empty())
                return false;

            const bool whole = list->kind() == AstKind::Var;
            const Ownership& own = ctx.ownership;

            // Either may be a row of the other, or of the same list
            const std::set<std::string> written = own.listsBehind(root);
            const std::set<std::string> read = own.listsBehind(x);

            if (std::any_of(written.begin(), written.end(), [&](const std::string& name) { return read.count(name) > 0; }))
            {
                // A row of a list that holds all it holds alone is not the list
                return slotOnly and not (whole and root == x) and ctx.ownershipHolds() and own.ownedDeep(x);
            }

            if (beyondWrites)
                return true;

            if (not ctx.ownershipHolds())
                return false;

            return (whole ? own.owned(root) : own.ownedDeep(root)) or own.rowOfOwned(root);
        }

        void RegionCheck::expr(const ExprPtr& e)
        {
            if (not ok or not e)
                return;

            const AstKind type = e->kind();

            if (type == AstKind::CallExpression)
            {
                auto c = std::static_pointer_cast<CallExpression>(e);
                const std::string callee = varName(c->caller);
                auto args = listOf(c->args);

                if (callee.empty() or ctx.scriptNames.count(callee) or ctx.locals.count(callee))
                {
                    ok = false;
                    return;
                }

                if (ctx.natives->listWriter(callee))
                {
                    if (args.empty() or not mayWrite(args[0]))
                    {
                        ok = false;
                        return;
                    }
                }
                else if (not ctx.natives->readOnly(callee))
                {
                    ok = false;
                    return;
                }

                for (const auto& a : args)
                    expr(a);
            }
            else if (type == AstKind::IndexSet)
            {
                auto g = std::static_pointer_cast<IndexSet>(e);

                if (not mayWrite(g->object))
                {
                    ok = false;
                    return;
                }

                expr(g->object);
                expr(g->index);
                expr(g->value);
            }
            else if (type == AstKind::IndexGet)
            {
                auto g = std::static_pointer_cast<IndexGet>(e);
                expr(g->object);
                expr(g->index);
            }
            else if (type == AstKind::Get)
                expr(std::static_pointer_cast<Get>(e)->object);
            else if (type == AstKind::Set)
            {
                auto g = std::static_pointer_cast<Set>(e);

                // A new field makes a table longer, and any field is a slot
                if (not noFields and not mayWrite(g->object))
                {
                    ok = false;
                    return;
                }

                expr(g->object);
                expr(g->value);
            }
            else if (type == AstKind::BinaryExpression)
            {
                auto b = std::static_pointer_cast<BinaryExpression>(e);
                expr(b->leftExpr);
                expr(b->rightExpr);
            }
            else if (type == AstKind::LogicExpression)
            {
                auto l = std::static_pointer_cast<LogicExpression>(e);
                expr(l->leftExpr);
                expr(l->rightExpr);
            }
            else if (type == AstKind::UnaryExpression)
                expr(std::static_pointer_cast<UnaryExpression>(e)->expr);
            else if (type == AstKind::CompoundAtom)
                expr(std::static_pointer_cast<CompoundAtom>(e)->expr);
            else if (type == AstKind::Assign)
                expr(std::static_pointer_cast<Assign>(e)->expr);
            else if (type == AstKind::List)
            {
                auto l = std::static_pointer_cast<List>(e);

                for (const auto& entry : listOf(l->entries))
                {
                    if (not entry.explicitKey)
                        expr(entry.key);

                    expr(entry.value);
                }
            }
            // Var, Atom, NoneAtom, This, prefix / postfix (names only), AnonymousFunction (only defined)
        }

        void RegionCheck::stmt(const StatementPtr& s)
        {
            if (not ok or not s)
                return;

            const AstKind type = s->kind();

            if (type == AstKind::ExpressionStatement)
                expr(std::static_pointer_cast<ExpressionStatement>(s)->expr);
            else if (type == AstKind::VariableStatement)
                expr(std::static_pointer_cast<VariableStatement>(s)->expr);
            else if (type == AstKind::ReturnStatement)
                expr(std::static_pointer_cast<ReturnStatement>(s)->value);
            else if (type == AstKind::DPrintStatement)
                expr(std::static_pointer_cast<DPrintStatement>(s)->expr);
            else if (type == AstKind::BlockStatement)
            {
                for (const auto& b : listOf(std::static_pointer_cast<BlockStatement>(s)->statements))
                    stmt(b);
            }
            else if (type == AstKind::IfStatement)
            {
                auto i = std::static_pointer_cast<IfStatement>(s);
                expr(i->condition);
                stmt(i->thenBranch);
                stmt(i->elseBranch);
            }
            else if (type == AstKind::WhileStatement)
            {
                auto w = std::static_pointer_cast<WhileStatement>(s);
                expr(w->condition);
                stmt(w->body);
            }
            else if (type == AstKind::ForStatement)
            {
                auto f = std::static_pointer_cast<ForStatement>(s);
                stmt(f->initializer);
                expr(f->condition);
                expr(f->increment);
                stmt(f->body);
            }
            else if (type == AstKind::ForInStatement)
            {
                auto f = std::static_pointer_cast<ForInStatement>(s);
                expr(f->iterable);
                stmt(f->body);
            }
            // Function and class statements: only defined here
        }

        ExprPtr Replace::expr(const ExprPtr& e)
        {
            if (not e)
                return e;

            const std::string key = keyOf(e);

            if (not key.empty())
            {
                auto it = hidden.find(key);

                if (it != hidden.end())
                    return std::make_shared<Var>(Token(TokenType::EXPRESSION, it->second, lineOf(e), 0));
            }

            const AstKind type = e->kind();

            if (type == AstKind::CallExpression)
            {
                auto c = std::static_pointer_cast<CallExpression>(e);
                std::vector<ExprPtr> args;

                for (const auto& a : listOf(c->args))
                    args.push_back(expr(a));

                c->args = queueOf(args);
            }
            else if (type == AstKind::IndexSet)
            {
                auto g = std::static_pointer_cast<IndexSet>(e);
                g->object = expr(g->object);
                g->index = expr(g->index);
                g->value = expr(g->value);
            }
            else if (type == AstKind::IndexGet)
            {
                auto g = std::static_pointer_cast<IndexGet>(e);
                g->object = expr(g->object);
                g->index = expr(g->index);
            }
            else if (type == AstKind::Get)
            {
                auto g = std::static_pointer_cast<Get>(e);
                g->object = expr(g->object);
            }
            else if (type == AstKind::Set)
            {
                auto g = std::static_pointer_cast<Set>(e);
                g->object = expr(g->object);
                g->value = expr(g->value);
            }
            else if (type == AstKind::BinaryExpression)
            {
                auto b = std::static_pointer_cast<BinaryExpression>(e);
                b->leftExpr = expr(b->leftExpr);
                b->rightExpr = expr(b->rightExpr);
            }
            else if (type == AstKind::LogicExpression)
            {
                auto l = std::static_pointer_cast<LogicExpression>(e);
                l->leftExpr = expr(l->leftExpr);
                l->rightExpr = expr(l->rightExpr);
            }
            else if (type == AstKind::UnaryExpression)
            {
                auto u = std::static_pointer_cast<UnaryExpression>(e);
                u->expr = expr(u->expr);
            }
            else if (type == AstKind::CompoundAtom)
            {
                auto c = std::static_pointer_cast<CompoundAtom>(e);
                c->expr = expr(c->expr);
            }
            else if (type == AstKind::Assign)
            {
                auto a = std::static_pointer_cast<Assign>(e);
                a->expr = expr(a->expr);
            }
            else if (type == AstKind::List)
            {
                auto l = std::static_pointer_cast<List>(e);
                std::vector<ListElement> entries;

                for (auto entry : listOf(l->entries))
                {
                    if (not entry.explicitKey)
                        entry.key = expr(entry.key);

                    entry.value = expr(entry.value);
                    entries.push_back(entry);
                }

                l->entries = queueOf(entries);
            }

            return e;
        }

        void Replace::stmt(const StatementPtr& s)
        {
            if (not s)
                return;

            const AstKind type = s->kind();

            if (type == AstKind::ExpressionStatement)
            {
                auto x = std::static_pointer_cast<ExpressionStatement>(s);
                x->expr = expr(x->expr);
            }
            else if (type == AstKind::VariableStatement)
            {
                auto v = std::static_pointer_cast<VariableStatement>(s);
                v->expr = expr(v->expr);
            }
            else if (type == AstKind::ReturnStatement)
            {
                auto r = std::static_pointer_cast<ReturnStatement>(s);
                r->value = expr(r->value);
            }
            else if (type == AstKind::DPrintStatement)
            {
                auto d = std::static_pointer_cast<DPrintStatement>(s);
                d->expr = expr(d->expr);
            }
            else if (type == AstKind::BlockStatement)
            {
                for (const auto& b : listOf(std::static_pointer_cast<BlockStatement>(s)->statements))
                    stmt(b);
            }
            else if (type == AstKind::IfStatement)
            {
                auto i = std::static_pointer_cast<IfStatement>(s);
                i->condition = expr(i->condition);
                stmt(i->thenBranch);
                stmt(i->elseBranch);
            }
            else if (type == AstKind::WhileStatement)
            {
                auto w = std::static_pointer_cast<WhileStatement>(s);
                w->condition = expr(w->condition);
                stmt(w->body);
            }
            else if (type == AstKind::ForStatement)
            {
                auto f = std::static_pointer_cast<ForStatement>(s);
                stmt(f->initializer);
                f->condition = expr(f->condition);
                f->increment = expr(f->increment);
                stmt(f->body);
            }
            else if (type == AstKind::ForInStatement)
            {
                auto f = std::static_pointer_cast<ForInStatement>(s);
                f->iterable = expr(f->iterable);
                stmt(f->body);
            }
        }
    }
}
