#include "stdafx.h"

#include "typed_sz.h"

#include "Compiler/ast/analysis/typer.h"
#include "Compiler/ast/pass/ast_analysis.h"
#include "Interpreter/expression.h"
#include "Interpreter/statement.h"
#include "Interpreter/typespec.h"
#include "serialization.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <sstream>

namespace pg
{
    namespace aot
    {
        using namespace ast::analysis;

        namespace
        {
            // ---- Text

            // A string as the body of a C++ string literal: the generator pastes it between quotes
            std::string cxxLiteralBody(const std::string& text)
            {
                std::string out;

                for (unsigned char ch : text)
                {
                    switch (ch)
                    {
                        case '\\': out += "\\\\"; break;
                        case '"':  out += "\\\""; break;
                        case '\n': out += "\\n"; break;
                        case '\t': out += "\\t"; break;
                        case '\r': out += "\\r"; break;

                        default:
                            if (ch < 0x20 or ch >= 0x7f)
                            {
                                char octal[5];
                                std::snprintf(octal, sizeof(octal), "\\%03o", ch);
                                out += octal;
                            }
                            else
                                out += static_cast<char>(ch);
                    }
                }

                return out;
            }

            std::string hexBits(double value)
            {
                uint64_t bits;
                std::memcpy(&bits, &value, sizeof(bits));

                char text[17];
                std::snprintf(text, sizeof(text), "%016" PRIx64, bits);
                return text;
            }

            // ---- Walks

            bool isResizing(const std::string& method)
            {
                return method == "push" or method == "insert" or method == "pop" or method == "removeAt";
            }

            std::string plainName(const std::string& name)
            {
                return name.rfind("__", 0) == 0 ? name.substr(2) : name;
            }

            // A native a for-in body may call without the walked list changing. TODO: read the natives'
            // own specs once they land (/docs/superpowers/specs/2026-12-02-native-specs-design.md)
            bool leavesListsAlone(const std::string& name)
            {
                static const std::set<std::string> harmless = {
                    "sqrt", "sin", "cos", "tan", "asin", "acos", "atan", "atan2", "abs", "toFloat", "toInt",
                    "len", "print", "toString", "typeOf"};

                return harmless.count(plainName(name)) > 0;
            }

            const CallFact* factOf(const FunctionTypes& in, const Expression* call)
            {
                for (const auto& fact : in.calls)
                    if (fact.call == call)
                        return &fact;

                return nullptr;
            }

            // A local whose every value is a list literal of its function: it cannot be a list made elsewhere
            bool isFresh(const FunctionTypes& in, const std::string& key)
            {
                const FunctionStatement& f = *in.function;

                for (auto params = f.parameters; not params.empty(); params.pop())
                {
                    const auto it = in.localKeys.find(params.front().get());

                    if (it != in.localKeys.end() and it->second == key)
                        return false;
                }

                bool declared = false;
                bool fresh = true;

                auto isLiteral = [](const ExprPtr& e) { return e and e->kind() == AstKind::List; };

                std::function<void(const StatementPtr&)> walk = [&](const StatementPtr& s) {
                    if (not s)
                        return;

                    switch (s->kind())
                    {
                        case AstKind::VariableStatement:
                        {
                            const auto it = in.localKeys.find(s.get());

                            if (it != in.localKeys.end() and it->second == key)
                            {
                                declared = true;
                                fresh = fresh and isLiteral(std::static_pointer_cast<VariableStatement>(s)->expr);
                            }
                            return;
                        }

                        case AstKind::ForInStatement:
                        {
                            const auto it = in.localKeys.find(s.get());

                            if (it != in.localKeys.end() and it->second == key)
                                fresh = false;

                            walk(std::static_pointer_cast<ForInStatement>(s)->body);
                            return;
                        }

                        case AstKind::BlockStatement:
                            for (auto statements = std::static_pointer_cast<BlockStatement>(s)->statements; not statements.empty(); statements.pop())
                                walk(statements.front());
                            return;

                        case AstKind::IfStatement:
                            walk(std::static_pointer_cast<IfStatement>(s)->thenBranch);
                            walk(std::static_pointer_cast<IfStatement>(s)->elseBranch);
                            return;

                        case AstKind::WhileStatement:
                            walk(std::static_pointer_cast<WhileStatement>(s)->body);
                            return;

                        case AstKind::ForStatement:
                            walk(std::static_pointer_cast<ForStatement>(s)->initializer);
                            walk(std::static_pointer_cast<ForStatement>(s)->body);
                            return;

                        default:
                            return;
                    }
                };

                walk(f.body);

                // Where the local may be read without handing the list on: an element read or write, a
                // list method's list, a walk. Read anywhere else (`var zs = ys`, `t.l = ys`, `g(ys)`), the
                // list has another name, which may be the one walked
                std::set<const Expression*> keptHere;

                auto keep = [&](const ExprPtr& e) {
                    if (e and e->kind() == AstKind::Var)
                        keptHere.insert(e.get());
                };

                ast::eachExpr(f.body, [&](const ExprPtr& e) {
                    switch (e->kind())
                    {
                        case AstKind::IndexGet: keep(std::static_pointer_cast<IndexGet>(e)->object); return;
                        case AstKind::IndexSet: keep(std::static_pointer_cast<IndexSet>(e)->object); return;

                        case AstKind::CallExpression:
                        {
                            auto call = std::static_pointer_cast<CallExpression>(e);
                            const CallFact* fact = factOf(in, call.get());

                            if (not fact or fact->what != CallFact::What::ListNative)
                                return;

                            if (call->caller and call->caller->kind() == AstKind::Get)
                                keep(std::static_pointer_cast<Get>(call->caller)->object);
                            else if (not call->args.empty())
                                keep(call->args.front());
                            return;
                        }

                        default:
                            return;
                    }
                });

                std::function<void(const StatementPtr&)> walks = [&](const StatementPtr& s) {
                    if (not s)
                        return;

                    if (s->kind() == AstKind::ForInStatement)
                    {
                        keep(std::static_pointer_cast<ForInStatement>(s)->iterable);
                        walks(std::static_pointer_cast<ForInStatement>(s)->body);
                    }
                    else if (s->kind() == AstKind::BlockStatement)
                    {
                        for (auto statements = std::static_pointer_cast<BlockStatement>(s)->statements; not statements.empty(); statements.pop())
                            walks(statements.front());
                    }
                    else if (s->kind() == AstKind::IfStatement)
                    {
                        walks(std::static_pointer_cast<IfStatement>(s)->thenBranch);
                        walks(std::static_pointer_cast<IfStatement>(s)->elseBranch);
                    }
                    else if (s->kind() == AstKind::WhileStatement)
                        walks(std::static_pointer_cast<WhileStatement>(s)->body);
                    else if (s->kind() == AstKind::ForStatement)
                        walks(std::static_pointer_cast<ForStatement>(s)->body);
                };

                walks(f.body);

                ast::eachExpr(f.body, [&](const ExprPtr& e) {
                    const auto it = in.localKeys.find(e.get());

                    if (it == in.localKeys.end() or it->second != key)
                        return;

                    if (e->kind() == AstKind::Assign and not isLiteral(std::static_pointer_cast<Assign>(e)->expr))
                        fresh = false;
                    else if (e->kind() == AstKind::Var and not keptHere.count(e.get()))
                        fresh = false;
                });

                return declared and fresh;
            }

            // Whether `list` may be the walked list (`walked`: the walked local's key, empty in a callee)
            bool mayBeWalked(const FunctionTypes& in, const ExprPtr& list, const std::string& walked)
            {
                ExprPtr e = list;

                while (e and e->kind() == AstKind::CompoundAtom)
                    e = std::static_pointer_cast<CompoundAtom>(e)->expr;

                if (not e)
                    return true;

                if (e->kind() == AstKind::List)
                    return false;

                if (e->kind() == AstKind::Var)
                {
                    const auto it = in.localKeys.find(e.get());

                    if (it != in.localKeys.end() and it->second != walked and isFresh(in, it->second))
                        return false;
                }

                return true;
            }

            // Whether anything under `body` of `in` may resize the walked list, following calls into callees
            bool resizes(const FunctionTypes& in, const StatementPtr& body, const std::string& walked, std::set<const FunctionTypes*>& followed)
            {
                bool found = false;

                ast::eachExpr(body, [&](const ExprPtr& e) {
                    if (found)
                        return;

                    if (e->kind() == AstKind::IndexSet)
                    {
                        // xs[len] = v appends
                        found = mayBeWalked(in, std::static_pointer_cast<IndexSet>(e)->object, walked);
                        return;
                    }

                    if (e->kind() != AstKind::CallExpression)
                        return;

                    auto call = std::static_pointer_cast<CallExpression>(e);
                    const CallFact* fact = factOf(in, call.get());

                    if (not fact)
                        return;  // a call the typer never reached never runs

                    switch (fact->what)
                    {
                        case CallFact::What::ListNative:
                        {
                            if (not isResizing(plainName(fact->name)))
                                return;

                            ExprPtr list;

                            if (call->caller and call->caller->kind() == AstKind::Get)
                                list = std::static_pointer_cast<Get>(call->caller)->object;
                            else if (not call->args.empty())
                                list = call->args.front();

                            found = mayBeWalked(in, list, walked);
                            return;
                        }

                        case CallFact::What::Script:
                        {
                            if (fact->callee and followed.insert(fact->callee).second)
                                found = resizes(*fact->callee, fact->callee->function->body, "", followed);
                            return;
                        }

                        case CallFact::What::Native:
                            found = not leavesListsAlone(fact->name);
                            return;

                        default:
                            found = true;
                            return;
                    }
                });

                return found;
            }

            // ---- The typed AST

            class Writer
            {
            public:
                Writer(ProgramTypes& program, const std::vector<const FunctionTypes*>& reached) : reached(reached)
                {
                    // Ids by ProgramTypes::all() order among the reached ones
                    std::vector<const FunctionTypes*> ordered;

                    for (const FunctionTypes* t : program.all())
                        if (std::find(reached.begin(), reached.end(), t) != reached.end())
                            ordered.push_back(t);

                    for (size_t k = 0; k < ordered.size(); ++k)
                        ids[ordered[k]] = ordered[k]->function->name.text + "__" + std::to_string(k);
                }

                std::string idOf(const FunctionTypes* t) const
                {
                    const auto it = ids.find(t);

                    if (it == ids.end())
                        throw Unwritable(t ? static_cast<int>(t->function->name.line) : 0, "a call of a function not reached");

                    return it->second;
                }

                void native(const FunctionStatement& marked, const std::string& hash)
                {
                    archive.startSerialization("Native");

                    if (not hash.empty())
                        text("hash", hash);

                    text("name", marked.name.text);
                    text("entry", idOf(reached.front()));

                    archive.setValueName("functions");
                    archive.startSerialization("Vector");

                    for (const FunctionTypes* t : reached)
                        function(*t);

                    archive.endSerialization();
                    archive.endSerialization();
                }

                std::string result() const { return archive.container.str(); }

            private:
                const std::vector<const FunctionTypes*>& reached;
                std::map<const FunctionTypes*, std::string> ids;
                Archive archive;
                const FunctionTypes* in = nullptr;

                // ---- Attributes

                void text(const std::string& name, const std::string& value)
                {
                    archive.setValueName(name);
                    archive.setAttribute(value, "string");
                }

                void integer(const std::string& name, long long value)
                {
                    archive.setValueName(name);
                    archive.setAttribute(std::to_string(value), "int");
                }

                void boolean(const std::string& name, bool value)
                {
                    archive.setValueName(name);
                    archive.setAttribute(value ? "true" : "false", "bool");
                }

                void open(const std::string& name, const std::string& className)
                {
                    if (not name.empty())
                        archive.setValueName(name);

                    archive.startSerialization(className);
                }

                void close() { archive.endSerialization(); }

                // ---- Functions

                std::string keyOf(const void* node, int line) const
                {
                    const auto it = in->localKeys.find(node);

                    if (it == in->localKeys.end())
                        throw Unwritable(line, "a local the typer gave no key");

                    return it->second;
                }

                void function(const FunctionTypes& t)
                {
                    in = &t;
                    const FunctionStatement& f = *t.function;

                    open("", "Function");
                    text("id", idOf(&t));
                    text("name", f.name.text);
                    integer("line", static_cast<long long>(f.name.line));

                    open("params", "Vector");
                    size_t index = 0;

                    for (auto params = f.parameters; not params.empty(); params.pop(), ++index)
                    {
                        open("", "Param");
                        text("key", keyOf(params.front().get(), static_cast<int>(f.name.line)));
                        text("type", index < t.parameters.size() ? t.parameters[index].text() : "unknown");

                        if (index < f.parameterTypes.size() and f.parameterTypes[index])
                            text("spec", f.parameterTypes[index]->text());

                        close();
                    }

                    close();

                    text("returns", t.returns.text());

                    if (f.returnType)
                        text("returnSpec", f.returnType->text());

                    open("locals", "Vector");

                    for (const auto& [key, type] : t.locals)
                    {
                        open("", "Local");
                        text("key", key);
                        text("type", type.text());
                        close();
                    }

                    close();

                    statement("body", f.body);
                    close();
                }

                // ---- Statements

                // A statement the typer never walked (past a return, say) never runs: it is not written
                bool walked(const StatementPtr& s) const
                {
                    if (s->kind() == AstKind::VariableStatement or s->kind() == AstKind::ForInStatement)
                        return in->localKeys.count(s.get()) > 0;

                    bool any = false;
                    bool typed = false;

                    ast::eachExpr(s, [&](const ExprPtr& e) {
                        any = true;
                        typed = typed or in->expressions.count(e.get()) > 0;
                    });

                    return typed or not any;
                }

                void statement(const std::string& slot, const StatementPtr& s)
                {
                    const int line = ast::lineOf(s);

                    switch (s->kind())
                    {
                        case AstKind::BlockStatement:
                        {
                            open(slot, "Block");
                            integer("line", line);
                            open("body", "Vector");

                            for (auto statements = std::static_pointer_cast<BlockStatement>(s)->statements; not statements.empty(); statements.pop())
                            {
                                const auto& child = statements.front();

                                if (child and walked(child))
                                    statement("", child);
                            }

                            close();
                            close();
                            return;
                        }

                        case AstKind::ExpressionStatement:
                            open(slot, "Expr");
                            integer("line", line);
                            expression("e", std::static_pointer_cast<ExpressionStatement>(s)->expr);
                            close();
                            return;

                        case AstKind::VariableStatement:
                        {
                            auto v = std::static_pointer_cast<VariableStatement>(s);
                            const std::string key = keyOf(s.get(), line);

                            open(slot, "Var");
                            integer("line", line);
                            text("key", key);
                            text("type", typeOfLocal(key, line));

                            if (v->type)
                                text("spec", v->type->text());

                            if (v->expr)
                                expression("value", v->expr);

                            close();
                            return;
                        }

                        case AstKind::IfStatement:
                        {
                            auto i = std::static_pointer_cast<IfStatement>(s);
                            open(slot, "If");
                            integer("line", line);
                            expression("cond", i->condition);
                            statement("then", i->thenBranch);

                            if (i->elseBranch)
                                statement("else", i->elseBranch);

                            close();
                            return;
                        }

                        case AstKind::WhileStatement:
                        {
                            auto w = std::static_pointer_cast<WhileStatement>(s);
                            open(slot, "While");
                            integer("line", line);
                            expression("cond", w->condition);
                            statement("body", w->body);
                            close();
                            return;
                        }

                        case AstKind::ForStatement:
                        {
                            auto f = std::static_pointer_cast<ForStatement>(s);
                            open(slot, "For");
                            integer("line", line);

                            if (f->initializer)
                                statement("init", f->initializer);

                            if (f->condition)
                                expression("cond", f->condition);

                            if (f->increment)
                                expression("step", f->increment);

                            statement("body", f->body);
                            close();
                            return;
                        }

                        case AstKind::ForInStatement:
                        {
                            auto f = std::static_pointer_cast<ForInStatement>(s);
                            const std::string key = keyOf(s.get(), line);
                            const auto iterable = in->expressions.find(f->iterable.get());

                            open(slot, "ForIn");
                            integer("line", line);
                            text("key", key);
                            text("type", typeOfLocal(key, line));

                            if (iterable != in->expressions.end() and (iterable->second.kinds & Type::List))
                                text("walk", walkOf(*in, *f) == Walk::Stable ? "stable" : "resized");

                            expression("iter", f->iterable);
                            statement("body", f->body);
                            close();
                            return;
                        }

                        case AstKind::ReturnStatement:
                        {
                            auto r = std::static_pointer_cast<ReturnStatement>(s);
                            open(slot, "Return");
                            integer("line", line);

                            if (r->value)
                                expression("value", r->value);

                            close();
                            return;
                        }

                        case AstKind::BreakStatement:
                        case AstKind::ContinueStatement:
                            open(slot, s->kind() == AstKind::BreakStatement ? "Break" : "Continue");
                            integer("line", line);
                            close();
                            return;

                        default:
                            throw Unwritable(line, "a " + s->getType() + " has no typed AST form");
                    }
                }

                std::string typeOfLocal(const std::string& key, int line) const
                {
                    const auto it = in->locals.find(key);

                    if (it == in->locals.end())
                        throw Unwritable(line, "the local '" + key + "' has no type");

                    return it->second.text();
                }

                // ---- Expressions

                void expression(const std::string& slot, ExprPtr e)
                {
                    while (e and e->kind() == AstKind::CompoundAtom)
                        e = std::static_pointer_cast<CompoundAtom>(e)->expr;

                    if (not e)
                        throw Unwritable(0, "an expression missing");

                    const int line = ast::lineOf(e);
                    const auto typed = in->expressions.find(e.get());

                    if (typed == in->expressions.end())
                        throw Unwritable(line, "'" + e->getType() + "' has no type");

                    const std::string t = typed->second.text();

                    auto head = [&](const char* className) {
                        open(slot, className);
                        integer("line", line);
                        text("t", t);
                    };

                    switch (e->kind())
                    {
                        case AstKind::Atom:
                        {
                            const ElementType& value = std::static_pointer_cast<Atom>(e)->value;

                            switch (value.type)
                            {
                                case UnionType::BOOL:
                                    head("Bool");
                                    boolean("v", value.get<bool>());
                                    break;

                                case UnionType::INT:
                                    head("Int");
                                    integer("v", value.get<int>());
                                    break;

                                // What VM::elementToValue makes of each: a float widened, a double as it is
                                case UnionType::FLOAT:
                                    head("Float");
                                    text("bits", hexBits(static_cast<double>(value.get<float>())));
                                    break;

                                case UnionType::DOUBLE:
                                    head("Float");
                                    text("bits", hexBits(value.get<double>()));
                                    break;

                                default:
                                    head("String");
                                    text("c", cxxLiteralBody(value.get<std::string>()));
                                    break;
                            }

                            close();
                            return;
                        }

                        case AstKind::NoneAtom:
                            head("None");
                            close();
                            return;

                        case AstKind::Var:
                        {
                            const auto local = in->localKeys.find(e.get());

                            if (local != in->localKeys.end())
                            {
                                head("Local");
                                text("key", local->second);
                            }
                            else
                            {
                                head("Global");
                                text("name", std::static_pointer_cast<Var>(e)->name.text);
                            }

                            close();
                            return;
                        }

                        case AstKind::Assign:
                        {
                            auto a = std::static_pointer_cast<Assign>(e);
                            const auto local = in->localKeys.find(e.get());

                            if (local != in->localKeys.end())
                            {
                                head("Assign");
                                text("key", local->second);
                            }
                            else
                            {
                                head("AssignGlobal");
                                text("name", a->name.text);
                            }

                            expression("value", a->expr);
                            close();
                            return;
                        }

                        case AstKind::BinaryExpression:
                        {
                            auto b = std::static_pointer_cast<BinaryExpression>(e);
                            head("Binary");
                            text("op", b->op.text);
                            expression("l", b->leftExpr);
                            expression("r", b->rightExpr);
                            close();
                            return;
                        }

                        case AstKind::LogicExpression:
                        {
                            auto l = std::static_pointer_cast<LogicExpression>(e);
                            head("Logic");
                            text("op", l->op.type == TokenType::LOGICAND ? "and" : "or");
                            expression("l", l->leftExpr);
                            expression("r", l->rightExpr);
                            close();
                            return;
                        }

                        case AstKind::UnaryExpression:
                        {
                            auto u = std::static_pointer_cast<UnaryExpression>(e);
                            head("Unary");
                            text("op", u->op.type == TokenType::NOT ? "!" : "-");
                            expression("e", u->expr);
                            close();
                            return;
                        }

                        case AstKind::PreFixExpression:
                        case AstKind::PostFixExpression:
                        {
                            const bool post = e->kind() == AstKind::PostFixExpression;
                            const Token& op = post ? std::static_pointer_cast<PostFixExpression>(e)->op : std::static_pointer_cast<PreFixExpression>(e)->op;
                            const ExprPtr target = post ? std::static_pointer_cast<PostFixExpression>(e)->expr : std::static_pointer_cast<PreFixExpression>(e)->expr;
                            const Token& name = post ? std::static_pointer_cast<PostFixExpression>(e)->name : std::static_pointer_cast<PreFixExpression>(e)->name;

                            head("Incr");
                            text("op", op.type == TokenType::INCREMENT ? "++" : "--");
                            boolean("post", post);

                            const auto local = target ? in->localKeys.find(target.get()) : in->localKeys.end();

                            if (local != in->localKeys.end())
                                text("key", local->second);
                            else
                                text("name", name.text);

                            close();
                            return;
                        }

                        case AstKind::List:
                        {
                            auto list = std::static_pointer_cast<List>(e);
                            const bool table = list->braceForm or list->hasExplicitKeys;

                            head("List");
                            boolean("table", table);
                            open("items", "Vector");

                            for (auto entries = list->entries; not entries.empty(); entries.pop())
                            {
                                const auto& entry = entries.front();
                                open("", "Item");

                                if (entry.key and (table or entry.explicitKey))
                                    expression("key", entry.key);

                                expression("value", entry.value);
                                close();
                            }

                            close();
                            close();
                            return;
                        }

                        case AstKind::IndexGet:
                        {
                            auto g = std::static_pointer_cast<IndexGet>(e);
                            head("Index");
                            expression("obj", g->object);
                            expression("idx", g->index);
                            close();
                            return;
                        }

                        case AstKind::IndexSet:
                        {
                            auto s = std::static_pointer_cast<IndexSet>(e);
                            head("SetIndex");

                            if (s->compound)
                                boolean("compound", true);

                            if (s->postfix)
                                boolean("postfix", true);

                            expression("obj", s->object);
                            expression("idx", s->index);
                            expression("value", s->value);
                            close();
                            return;
                        }

                        case AstKind::Get:
                        {
                            auto g = std::static_pointer_cast<Get>(e);
                            head("Field");
                            text("name", g->name.text);
                            expression("obj", g->object);
                            close();
                            return;
                        }

                        case AstKind::Set:
                        {
                            auto s = std::static_pointer_cast<Set>(e);
                            head("SetField");
                            text("name", s->name.text);

                            if (s->compound)
                                boolean("compound", true);

                            if (s->postfix)
                                boolean("postfix", true);

                            expression("obj", s->object);
                            expression("value", s->value);
                            close();
                            return;
                        }

                        case AstKind::CallExpression:
                            call(std::static_pointer_cast<CallExpression>(e), head, line);
                            return;

                        default:
                            throw Unwritable(line, "a " + e->getType() + " has no typed AST form");
                    }
                }

                template <typename Head>
                void call(const std::shared_ptr<CallExpression>& c, Head& head, int line)
                {
                    const CallFact* fact = factOf(*in, c.get());

                    if (not fact)
                        throw Unwritable(line, "a call the typer has no fact of");

                    std::vector<ExprPtr> args;

                    switch (fact->what)
                    {
                        case CallFact::What::ListNative:
                            head("Call");
                            text("to", "list");
                            text("name", plainName(fact->name));

                            // The method form normalized: the list first
                            if (c->caller and c->caller->kind() == AstKind::Get)
                                args.push_back(std::static_pointer_cast<Get>(c->caller)->object);
                            break;

                        case CallFact::What::Script:
                            head("Call");
                            text("to", "script");
                            text("fn", idOf(fact->callee));
                            break;

                        case CallFact::What::Native:
                            head("Call");
                            text("to", "native");
                            text("name", fact->name);
                            break;

                        default:
                            throw Unwritable(line, "a call of '" + fact->name + "' has no typed AST form");
                    }

                    for (auto queue = c->args; not queue.empty(); queue.pop())
                        args.push_back(queue.front());

                    open("args", "Vector");

                    for (const auto& a : args)
                        expression("", a);

                    close();
                    close();
                }
            };

            void reach(const FunctionTypes* from, std::vector<const FunctionTypes*>& out)
            {
                if (not from or std::find(out.begin(), out.end(), from) != out.end())
                    return;

                out.push_back(from);

                for (const auto& call : from->calls)
                    if (call.what == CallFact::What::Script)
                        reach(call.callee, out);
            }
        }

        Walk walkOf(const FunctionTypes& in, const ForInStatement& loop)
        {
            std::string walked;
            ExprPtr iterable = loop.iterable;

            while (iterable and iterable->kind() == AstKind::CompoundAtom)
                iterable = std::static_pointer_cast<CompoundAtom>(iterable)->expr;

            if (iterable and iterable->kind() == AstKind::Var)
            {
                const auto it = in.localKeys.find(iterable.get());

                if (it != in.localKeys.end())
                    walked = it->second;
            }

            std::set<const FunctionTypes*> followed;
            return resizes(in, loop.body, walked, followed) ? Walk::Resized : Walk::Stable;
        }

        std::string typedNative(ProgramTypes& types, const FunctionStatement& marked, const std::string& hash)
        {
            std::vector<const FunctionTypes*> reached;
            reach(&types.typeOf(marked, {}), reached);

            Writer writer(types, reached);
            writer.native(marked, hash);
            return writer.result();
        }

        std::string hashOf(const std::string& text)
        {
            uint64_t hash = 0xcbf29ce484222325ull;

            for (unsigned char ch : text)
            {
                hash ^= ch;
                hash *= 0x100000001b3ull;
            }

            char out[17];
            std::snprintf(out, sizeof(out), "%016" PRIx64, hash);
            return out;
        }

        std::string typedNativesFile(const std::vector<std::string>& natives)
        {
            std::string body;
            std::set<std::string> written;

            for (const std::string& native : natives)
            {
                if (not written.insert(native).second)
                    continue;

                if (not body.empty())
                    body += ",\n";

                // Each line two levels deeper: the Native sits in natives: Vector, in TypedNatives
                std::istringstream lines(native);
                std::string line;
                bool first = true;

                while (std::getline(lines, line))
                {
                    if (line.empty())
                        continue;

                    body += (first ? "" : "\n") + std::string("\t\t") + line;
                    first = false;
                }
            }

            std::string file = std::string(ARCHIVEVERSION) + "\n";
            file += "typednatives: TypedNatives {\n";
            file += "\tversion: __PGSA int {" + std::to_string(AotVersion) + "},\n";
            file += "\tnatives: Vector {\n";
            file += body.empty() ? "" : body + "\n";
            file += "\t}\n";
            file += "}\n";
            return file;
        }
    }
}
